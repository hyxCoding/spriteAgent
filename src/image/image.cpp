#include "image/image.hpp"

#include "encoding.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <onnxruntime_cxx_api.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

namespace
{

// 单个文件上限,防止误传一个几个 G 的文件把内存吃光
constexpr std::size_t kMaxFileBytes = 512ull * 1024 * 1024;

// 走 encoding::to_path 打开:窄字符串在 Windows 上按 ANSI 解释,中文路径会打不开
bool read_all_bytes(const std::string& path, std::vector<unsigned char>& out)
{
    std::ifstream f(encoding::to_path(path), std::ios::binary | std::ios::ate);
    if (!f.is_open())
        return false;

    const std::streamoff size = f.tellg();
    if (size <= 0 || static_cast<unsigned long long>(size) > kMaxFileBytes)
        return false;
    f.seekg(0, std::ios::beg);

    out.resize(static_cast<std::size_t>(size));
    return static_cast<bool>(
        f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)));
}

// stb 的写回调:直接往已打开的流里灌
void stream_write(void* context, void* data, int size)
{
    auto* f = static_cast<std::ofstream*>(context);
    if (!f || !data || size <= 0)
        return;
    f->write(static_cast<const char*>(data), size);
}

enum class Format
{
    Png,
    Jpg,
    Bmp,
    Tga,
};

Format format_of(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return Format::Png;

    std::string ext;
    for (std::size_t i = dot + 1; i < path.size(); ++i)
    {
        ext += static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));
    }
    if (ext == "jpg" || ext == "jpeg")
        return Format::Jpg;
    if (ext == "bmp")
        return Format::Bmp;
    if (ext == "tga")
        return Format::Tga;
    return Format::Png;  // 认不出就按 png 写,至少文件能打开
}

bool write_image(int w, int h, int channels, const unsigned char* data, const std::string& path)
{
    if (w <= 0 || h <= 0 || channels <= 0 || channels > 4 || !data)
        return false;

    std::ofstream f(encoding::to_path(path), std::ios::binary | std::ios::trunc);
    if (!f.is_open())
        return false;

    int ok = 0;
    switch (format_of(path))
    {
    case Format::Jpg:
        ok = stbi_write_jpg_to_func(stream_write, &f, w, h, channels, data, 92);
        break;
    case Format::Bmp:
        ok = stbi_write_bmp_to_func(stream_write, &f, w, h, channels, data);
        break;
    case Format::Tga:
        ok = stbi_write_tga_to_func(stream_write, &f, w, h, channels, data);
        break;
    case Format::Png:
    default:
        ok = stbi_write_png_to_func(stream_write, &f, w, h, channels, data, w * channels);
        break;
    }

    f.flush();
    return ok != 0 && f.good();
}

// 去背景模型路径。静态存储:必须和 session 的加载时机对齐
std::string& model_path_storage()
{
    static std::string path = "models/u2netp.onnx";
    return path;
}

// 进程内只保留一份 session。模型缺失/损坏时不抛,统一当作"没有去背景能力"
struct RembgSession
{
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "rembg"};
    Ort::SessionOptions opts;
    std::unique_ptr<Ort::Session> session;
    std::string loaded_path;
    std::string input_name;
    std::string output_name;
    std::string failed_path;  // 上次加载失败的路径:别每次调用都重试一遍

    RembgSession()
    {
        opts.SetIntraOpNumThreads(4);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    }
};

RembgSession& rembg_session()
{
    static RembgSession s;
    return s;
}

bool ensure_session(const std::string& path)
{
    RembgSession& s = rembg_session();
    if (s.session && s.loaded_path == path)
        return true;
    if (s.failed_path == path)
        return false;

    s.session.reset();
    s.loaded_path.clear();
    s.input_name.clear();
    s.output_name.clear();
    s.failed_path.clear();

    try
    {
        std::unique_ptr<Ort::Session> session;
#ifdef _WIN32
        const std::wstring wpath = encoding::utf8_to_wide(path);
        if (wpath.empty())
        {
            s.failed_path = path;
            return false;
        }
        session = std::make_unique<Ort::Session>(s.env, wpath.c_str(), s.opts);
#else
        session = std::make_unique<Ort::Session>(s.env, path.c_str(), s.opts);
#endif
        Ort::AllocatorWithDefaultOptions allocator;
        auto in = session->GetInputNameAllocated(0, allocator);
        auto out = session->GetOutputNameAllocated(0, allocator);

        s.input_name = in.get();
        s.output_name = out.get();
        s.session = std::move(session);
        s.loaded_path = path;
        return true;
    }
    catch (...)
    {
        s.failed_path = path;
        return false;
    }
}

}  // namespace

Image::Image() = default;

Image::Image(const std::string& path) : Image()
{
    static_cast<void>(load(path));
}

Image::Image(const Image& other) : Image()
{
    if (other.empty() || !other.m_data)
        return;

    const std::size_t size = static_cast<std::size_t>(other.m_width)
                             * static_cast<std::size_t>(other.m_height)
                             * static_cast<std::size_t>(other.m_channels);
    if (size == 0)
        return;

    StbiImagePtr copied(static_cast<unsigned char*>(malloc(size)));
    if (!copied)
        return;
    std::memcpy(copied.get(), other.m_data.get(), size);

    m_width = other.m_width;
    m_height = other.m_height;
    m_channels = other.m_channels;
    m_data = std::move(copied);
    m_is_valid = true;
}

Image::Image(Image&& other) noexcept
    : m_width(other.m_width),
      m_height(other.m_height),
      m_channels(other.m_channels),
      m_data(std::move(other.m_data)),
      m_is_valid(other.m_is_valid)
{
    other.m_width = 0;
    other.m_height = 0;
    other.m_channels = 0;
    other.m_is_valid = false;
}

Image& Image::operator=(const Image& other)
{
    if (this == &other)
        return *this;

    Image copied(other);
    // 源图有数据但拷贝失败(内存不够):保留原样,别把目标清空
    if (!other.empty() && copied.empty())
        return *this;

    *this = std::move(copied);
    return *this;
}

Image& Image::operator=(Image&& other) noexcept
{
    if (this == &other)
        return *this;

    m_width = other.m_width;
    m_height = other.m_height;
    m_channels = other.m_channels;
    m_data = std::move(other.m_data);
    m_is_valid = other.m_is_valid;

    other.m_width = 0;
    other.m_height = 0;
    other.m_channels = 0;
    other.m_is_valid = false;
    return *this;
}

bool Image::save(int w, int h, int channels, const unsigned char* data, const std::string& path)
{
    if (w <= 0 || h <= 0 || w > MAX_IMAGE_DIMENSION || h > MAX_IMAGE_DIMENSION || channels <= 0
        || channels > 4 || !data)
    {
        return false;
    }
    return write_image(w, h, channels, data, path);
}

void Image::set_model_path(const std::string& path)
{
    model_path_storage() = path;
}

std::string Image::model_path()
{
    return model_path_storage();
}

bool Image::load(const std::string& path)
{
    std::vector<unsigned char> bytes;
    if (!read_all_bytes(path, bytes))
        return false;

    int w = 0;
    int h = 0;
    int c = 0;
    unsigned char* data =
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 0);
    if (!data)
        return false;

    if (w <= 0 || h <= 0 || w > MAX_IMAGE_DIMENSION || h > MAX_IMAGE_DIMENSION || c <= 0 || c > 4)
    {
        stbi_image_free(data);
        return false;
    }

    m_width = w;
    m_height = h;
    m_channels = c;
    m_data.reset(data);
    m_is_valid = true;
    return true;
}

bool Image::save(const std::string& path) const
{
    if (empty() || !m_data)
        return false;
    return write_image(m_width, m_height, m_channels, m_data.get(), path);
}

bool Image::resize(int w, int h)
{
    if (empty() || !m_data || w <= 0 || h <= 0 || w > MAX_IMAGE_DIMENSION
        || h > MAX_IMAGE_DIMENSION)
    {
        return false;
    }
    if (w == m_width && h == m_height)
        return true;

    const std::size_t width = static_cast<std::size_t>(w);
    const std::size_t height = static_cast<std::size_t>(h);
    const std::size_t ch = static_cast<std::size_t>(m_channels);
    const std::size_t src_w = static_cast<std::size_t>(m_width);
    const std::size_t src_h = static_cast<std::size_t>(m_height);

    StbiImagePtr resized(static_cast<unsigned char*>(malloc(width * height * ch)));
    if (!resized)
        return false;

    const unsigned char* src = m_data.get();
    unsigned char* dst = resized.get();
    for (std::size_t y = 0; y < height; ++y)
    {
        const std::size_t sy = y * src_h / height;
        for (std::size_t x = 0; x < width; ++x)
        {
            const std::size_t sx = x * src_w / width;
            const unsigned char* s = src + (sy * src_w + sx) * ch;
            unsigned char* d = dst + (y * width + x) * ch;
            for (std::size_t c = 0; c < ch; ++c)
                d[c] = s[c];
        }
    }

    m_data = std::move(resized);
    m_width = w;
    m_height = h;
    return true;
}

bool Image::crop(int x, int y, int w, int h)
{
    if (empty() || !m_data || x < 0 || y < 0 || w <= 0 || h <= 0 || x > m_width || y > m_height
        || w > MAX_IMAGE_DIMENSION || h > MAX_IMAGE_DIMENSION || w > m_width - x
        || h > m_height - y)
    {
        return false;
    }

    const std::size_t width = static_cast<std::size_t>(w);
    const std::size_t height = static_cast<std::size_t>(h);
    const std::size_t ch = static_cast<std::size_t>(m_channels);
    const std::size_t src_w = static_cast<std::size_t>(m_width);

    StbiImagePtr cropped(static_cast<unsigned char*>(malloc(width * height * ch)));
    if (!cropped)
        return false;

    for (std::size_t row = 0; row < height; ++row)
    {
        const std::size_t src_index =
            (static_cast<std::size_t>(y) + row) * src_w * ch + static_cast<std::size_t>(x) * ch;
        std::memcpy(cropped.get() + row * width * ch, m_data.get() + src_index, width * ch);
    }

    m_data = std::move(cropped);
    m_width = w;
    m_height = h;
    return true;
}

bool Image::scale(float scale_x, float scale_y)
{
    if (empty() || !m_data || !std::isfinite(scale_x) || !std::isfinite(scale_y) || scale_x <= 0.0f
        || scale_y <= 0.0f)
    {
        return false;
    }

    const double sw = static_cast<double>(m_width) * scale_x;
    const double sh = static_cast<double>(m_height) * scale_y;
    if (sw < 1.0 || sh < 1.0 || sw > static_cast<double>(MAX_IMAGE_DIMENSION)
        || sh > static_cast<double>(MAX_IMAGE_DIMENSION))
    {
        return false;
    }

    return resize(static_cast<int>(std::lround(sw)), static_cast<int>(std::lround(sh)));
}

bool Image::convertToRGBA()
{
    if (empty() || !m_data)
        return false;
    if (m_channels == 4)
        return true;
    if (m_channels != 3)
        return false;

    const std::size_t pixels =
        static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height);
    StbiImagePtr rgba(static_cast<unsigned char*>(malloc(pixels * 4)));
    if (!rgba)
        return false;

    const unsigned char* src = m_data.get();
    unsigned char* dst = rgba.get();
    for (std::size_t i = 0; i < pixels; ++i)
    {
        dst[i * 4 + 0] = src[i * 3 + 0];
        dst[i * 4 + 1] = src[i * 3 + 1];
        dst[i * 4 + 2] = src[i * 3 + 2];
        dst[i * 4 + 3] = 255;
    }

    m_data = std::move(rgba);
    m_channels = 4;
    return true;
}

bool Image::removeBackground()
{
    if (empty() || !m_data)
        return false;
    if (!convertToRGBA())
        return false;  // 3 通道图先补成 4 通道
    return rembg();
}

bool Image::trim()
{
    if (empty() || !m_data)
        return false;
    if (m_channels != 4)
        return false;  // 没有 alpha 就无从判断哪里是空白

    const std::size_t ch = static_cast<std::size_t>(m_channels);
    int x1 = m_width;
    int y1 = m_height;
    int x2 = -1;
    int y2 = -1;

    for (int y = 0; y < m_height; ++y)
    {
        const unsigned char* row =
            m_data.get() + static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) * ch;
        for (int x = 0; x < m_width; ++x)
        {
            if (row[static_cast<std::size_t>(x) * ch + 3] == 0)
                continue;
            if (x < x1)
                x1 = x;
            if (x > x2)
                x2 = x;
            if (y < y1)
                y1 = y;
            if (y > y2)
                y2 = y;
        }
    }

    if (x2 < 0 || y2 < 0 || x1 > x2 || y1 > y2)
        return false;  // 整张图都是透明的

    // 本来就没有空白,不用白拷一遍
    if (x1 == 0 && y1 == 0 && x2 == m_width - 1 && y2 == m_height - 1)
        return true;

    return crop(x1, y1, x2 - x1 + 1, y2 - y1 + 1);
}

Image Image::resize_new(int w, int h) const
{
    if (empty() || w <= 0 || h <= 0 || w > MAX_IMAGE_DIMENSION || h > MAX_IMAGE_DIMENSION)
    {
        return Image();
    }
    Image out = *this;
    if (!out.resize(w, h))
        return Image();
    return out;
}

Image Image::crop_new(int x, int y, int w, int h) const
{
    if (empty() || x < 0 || y < 0 || w <= 0 || h <= 0 || x > m_width || y > m_height
        || w > m_width - x || h > m_height - y)
    {
        return Image();
    }
    Image out = *this;
    if (!out.crop(x, y, w, h))
        return Image();
    return out;
}

Image Image::scale_new(float scale_x, float scale_y) const
{
    if (empty() || !std::isfinite(scale_x) || !std::isfinite(scale_y) || scale_x <= 0.0f
        || scale_y <= 0.0f)
    {
        return Image();
    }
    Image out = *this;
    if (!out.scale(scale_x, scale_y))
        return Image();
    return out;
}

Image Image::removeBackground_new() const
{
    if (empty())
        return Image();
    Image out = *this;
    if (!out.removeBackground())
        return Image();
    return out;
}

Image Image::trim_new() const
{
    if (empty())
        return Image();
    Image out = *this;
    if (!out.trim())
        return Image();
    return out;
}

std::vector<float> Image::preprocess() const
{
    Image resized = resize_new(NET_INPUT_W, NET_INPUT_H);
    if (resized.empty() || !resized.m_data)
        return {};

    const int ch = resized.m_channels;
    if (ch < 3)
        return {};

    // 注意用 resized 的通道数,不是 this 的
    const unsigned char* data = resized.m_data.get();
    const std::size_t pixels = static_cast<std::size_t>(NET_INPUT_W) * NET_INPUT_H;

    static const float kMean[3] = {0.485f, 0.456f, 0.406f};
    static const float kStd[3] = {0.229f, 0.224f, 0.225f};

    std::vector<float> res(3 * pixels);
    for (std::size_t c = 0; c < 3; ++c)
    {
        for (std::size_t i = 0; i < pixels; ++i)
        {
            float v = static_cast<float>(data[i * static_cast<std::size_t>(ch) + c]) / 255.0f;
            v = (v - kMean[c]) / kStd[c];
            res[c * pixels + i] = v;
        }
    }
    return res;
}

bool Image::rembg()
{
    if (empty() || !m_data || m_channels != 4)
        return false;
    if (!ensure_session(model_path()))
        return false;

    std::vector<float> input = preprocess();
    if (input.empty())
        return false;

    RembgSession& s = rembg_session();
    const int pixels = NET_INPUT_H * NET_INPUT_W;

    try
    {
        std::vector<int64_t> shape = {1, 3, NET_INPUT_H, NET_INPUT_W};
        Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value tensor = Ort::Value::CreateTensor<float>(
            mem, input.data(), input.size(), shape.data(), shape.size());

        const char* in_names[] = {s.input_name.c_str()};
        const char* out_names[] = {s.output_name.c_str()};
        auto outputs = s.session->Run(Ort::RunOptions{nullptr}, in_names, &tensor, 1, out_names, 1);
        if (outputs.empty())
            return false;

        const std::size_t elems = outputs[0].GetTensorTypeAndShapeInfo().GetElementCount();
        if (elems < static_cast<std::size_t>(pixels))
            return false;

        const float* mask = outputs[0].GetTensorMutableData<float>();
        if (!mask)
            return false;

        // u2net 输出是 sigmoid 之后的 0-1,直接 clamp 就是对的。
        // min-max 拉伸会把最小值强行拉到 0 —— 前景占满画面时边缘会凭空变透明。
        // 只有换成输出 logits 的模型才需要兜底拉伸
        float lo = mask[0];
        float hi = mask[0];
        for (int i = 1; i < pixels; ++i)
        {
            lo = std::min(lo, mask[i]);
            hi = std::max(hi, mask[i]);
        }
        const bool unit_range = (lo >= 0.0f && hi <= 1.0f);

        std::vector<unsigned char> mask8(static_cast<std::size_t>(pixels));
        for (int i = 0; i < pixels; ++i)
        {
            float v = mask[i];
            if (!unit_range)
                v = (v - lo) / (hi - lo + 1e-8f);
            v = std::min(1.0f, std::max(0.0f, v));
            mask8[static_cast<std::size_t>(i)] = static_cast<unsigned char>(v * 255.0f + 0.5f);
        }

        // mask 是 320x320,按最近邻映射回原图尺寸
        unsigned char* dst = m_data.get();
        for (int y = 0; y < m_height; ++y)
        {
            const int ny = y * NET_INPUT_H / m_height;
            for (int x = 0; x < m_width; ++x)
            {
                const int nx = x * NET_INPUT_W / m_width;
                const std::size_t idx =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width)
                     + static_cast<std::size_t>(x))
                    * 4;
                // 只减不增:原图已有的半透明(阴影、羽化边)不会被模型 mask 放大。
                // 直接赋值会把原来的 alpha 全抹掉
                unsigned char& alpha = dst[idx + 3];
                alpha = std::min(
                    alpha,
                    mask8[static_cast<std::size_t>(ny) * static_cast<std::size_t>(NET_INPUT_W)
                          + static_cast<std::size_t>(nx)]);
            }
        }
        return true;
    }
    catch (...)
    {
        return false;  // 推理失败只当作没抠成,不往上抛
    }
}

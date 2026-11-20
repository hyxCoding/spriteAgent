#include "image/image.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <utility>

#include "common/encoding.hpp"
#include "common/file_io.hpp"
#include "common/str_util.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace
{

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

// 扩展名 -> 编码器。这张表决定"用哪个 stb writer",和 mime 表不是一回事,
// 所以留在 image 域内;扩展名解析走 str::file_ext,不再自己写一遍 tolower 循环
Format format_of(const std::string& path)
{
    const std::string ext = str::file_ext(path);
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

}  // namespace

Image::Image() = default;

Image::Image(const std::string& path) : Image()
{
    static_cast<void>(load(path));
}

// 接管一块现成的像素 buffer,不拷贝。参数不合法时把 data 一并释放,对象保持 empty()
Image::Image(int w, int h, int channels, StbiImagePtr&& data) : m_data(std::move(data))
{
    if (w <= 0 || h <= 0 || w > MAX_IMAGE_DIMENSION || h > MAX_IMAGE_DIMENSION
        || (channels != 3 && channels != 4) || !m_data)
    {
        m_data.reset();
        return;
    }

    m_width = w;
    m_height = h;
    m_channels = channels;
    m_is_valid = true;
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

bool Image::load(const std::string& path)
{
    // 空文件不当作图片:read_all 允许空串(那是文本工具的合法输入),
    // 这里自己判一次
    auto bytes = file_io::read_all(path);
    if (!bytes || bytes.value.empty())
        return false;

    int w = 0;
    int h = 0;
    int c = 0;
    const auto* raw = reinterpret_cast<const unsigned char*>(bytes.value.data());
    unsigned char* data =
        stbi_load_from_memory(raw, static_cast<int>(bytes.value.size()), &w, &h, &c, 0);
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

std::vector<Image> Image::crop_by_rects(const std::vector<Rect>& rects)
{
    std::vector<Image> out;
    out.reserve(rects.size());

    if (empty() || !m_data)
    {
        out.resize(rects.size());  // 源图无效,每个位置都是空 Image
        return out;
    }

    const std::size_t ch = static_cast<std::size_t>(m_channels);
    const std::size_t src_w = static_cast<std::size_t>(m_width);

    for (const Rect& r : rects)
    {
        if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || r.x > m_width || r.y > m_height
            || r.w > MAX_IMAGE_DIMENSION || r.h > MAX_IMAGE_DIMENSION || r.w > m_width - r.x
            || r.h > m_height - r.y)
        {
            out.emplace_back();  // 越界 / 非法矩形,该位置留空
            continue;
        }

        const std::size_t w = static_cast<std::size_t>(r.w);
        const std::size_t h = static_cast<std::size_t>(r.h);
        const std::size_t row_bytes = w * ch;

        StbiImagePtr buf(static_cast<unsigned char*>(malloc(row_bytes * h)));
        if (!buf)
        {
            out.emplace_back();
            continue;
        }

        // 逐行整块拷贝
        const unsigned char* base = m_data.get() + static_cast<std::size_t>(r.y) * src_w * ch
                                    + static_cast<std::size_t>(r.x) * ch;
        for (std::size_t y = 0; y < h; ++y)
        {
            std::memcpy(buf.get() + y * row_bytes, base + y * src_w * ch, row_bytes);
        }

        out.push_back({r.w, r.h, m_channels, std::move(buf)});
    }

    return out;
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

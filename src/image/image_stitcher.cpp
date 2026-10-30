#include "image/image_stitcher.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace
{

// 行列数上限:rows * cols 用 int 存,超过这个量级就没意义了
constexpr int kMaxGridSide = 4096;

int positive_or_zero(int v)
{
    return v > 0 ? v : 0;
}

}  // namespace

ImageStitcher::ImageStitcher(int rows, int cols, int frame_width, int frame_height, int channels)
    : m_rows(positive_or_zero(rows)),
      m_cols(positive_or_zero(cols)),
      m_frame_width(positive_or_zero(frame_width)),
      m_frame_height(positive_or_zero(frame_height)),
      m_image_count(
          (rows > 0 && rows <= kMaxGridSide && cols > 0 && cols <= kMaxGridSide) ? rows * cols : 0),
      m_channels((channels == 3 || channels == 4) ? channels : 0),
      m_fillRatio(0.8f)
{
    if (m_image_count > 0)
    {
        m_images.reserve(static_cast<std::size_t>(m_image_count));
    }
}

ImageStitcher::~ImageStitcher() = default;

bool ImageStitcher::addImage(const Image& image)
{
    if (m_image_count <= 0 || m_channels <= 0)
        return false;
    if (image.empty())
        return false;
    if (static_cast<int>(m_images.size()) >= m_image_count)
        return false;

    if (image.channels() == m_channels)
    {
        m_images.push_back(image);
        return true;
    }

    // 3 通道图放进 4 通道图集:补 alpha,后面去背景/裁剪才有东西可判断
    if (m_channels == 4 && image.channels() == 3)
    {
        Image converted = image;
        if (!converted.convertToRGBA())
            return false;
        m_images.push_back(std::move(converted));
        return true;
    }

    return false;
}

bool ImageStitcher::addImage(const std::string& path)
{
    if (m_image_count <= 0 || m_channels <= 0)
        return false;
    if (static_cast<int>(m_images.size()) >= m_image_count)
        return false;

    Image image;
    if (!image.load(path))
        return false;
    return addImage(image);  // 通道转换走同一个入口
}

bool ImageStitcher::setFillRatio(float ratio)
{
    if (!std::isfinite(ratio) || ratio < 0.0f || ratio > 1.0f)
    {
        return false;
    }
    m_fillRatio = ratio;
    return true;
}

bool ImageStitcher::setImageCount(int count)
{
    if (count <= 0 || count > m_image_count)
        return false;
    if (count < static_cast<int>(m_images.size()))
        return false;  // 已经加进来的不能凭空变少
    m_image_count = count;
    return true;
}

bool ImageStitcher::setPivot(float px, float py)
{
    if (!std::isfinite(px) || !std::isfinite(py) || px < 0.0f || px > 1.0f || py < 0.0f
        || py > 1.0f)
    {
        return false;
    }
    m_pivot_x = px;
    m_pivot_y = py;
    return true;
}

bool ImageStitcher::stitch(const std::string& path)
{
    if (m_images.empty() || m_rows <= 0 || m_cols <= 0 || m_frame_width <= 0 || m_frame_height <= 0
        || m_channels <= 0)
    {
        return false;
    }

    // 一帧最多占格子的多大比例(留白由 fillRatio 决定)
    const int box_w = std::max(
        1, static_cast<int>(std::lround(m_frame_width * static_cast<double>(m_fillRatio))));
    const int box_h = std::max(
        1, static_cast<int>(std::lround(m_frame_height * static_cast<double>(m_fillRatio))));

    const std::size_t merged_w =
        static_cast<std::size_t>(m_cols) * static_cast<std::size_t>(m_frame_width);
    const std::size_t merged_h =
        static_cast<std::size_t>(m_rows) * static_cast<std::size_t>(m_frame_height);
    if (merged_w > static_cast<std::size_t>(Image::MAX_IMAGE_DIMENSION)
        || merged_h > static_cast<std::size_t>(Image::MAX_IMAGE_DIMENSION))
    {
        return false;  // 拼出来超出单图上限,提前拦住,别先分配再失败
    }

    const std::size_t ch = static_cast<std::size_t>(m_channels);
    const std::size_t count = std::min(m_images.size(), static_cast<std::size_t>(m_image_count));

    // ---- 第一遍:拷贝一份帧(不动 m_images),可选裁边 ----
    // 这里不做抠图。抠图是有损的,而且模型缺失时会静默失败,
    // 让同一个函数在不同机器上产出不同的图。需要去背景请在 addImage 之前自己调
    std::vector<Image> frames;
    std::vector<std::size_t> slots;  // 每帧原本落在第几个格子
    frames.reserve(count);
    slots.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        Image frame = m_images[i];
        if (frame.empty())
            continue;

        if (frame.channels() != m_channels)
        {
            if (!(m_channels == 4 && frame.convertToRGBA()))
                continue;
        }

        if (m_auto_trim)
        {
            // 3 通道 / 全透明时返回 false,用原帧继续,不能因此丢掉这一帧
            static_cast<void>(frame.trim());
        }

        frames.push_back(std::move(frame));
        slots.push_back(i);
    }
    if (frames.empty())
        return false;

    // ---- 第二遍:全帧共用一个缩放系数 ----
    // 按最大的那帧算。逐帧各自缩放到框里的话,"限制边"从高切到宽的帧
    // (比如横向冲刺)会被额外缩小,播动画时角色突然变小
    int max_w = 1;
    int max_h = 1;
    for (const auto& f : frames)
    {
        max_w = std::max(max_w, f.width());
        max_h = std::max(max_h, f.height());
    }
    const double scale = std::min(static_cast<double>(box_w) / static_cast<double>(max_w),
                                  static_cast<double>(box_h) / static_cast<double>(max_h));

    std::vector<unsigned char> merged(merged_w * merged_h * ch, 0);

    // ---- 第三遍:缩放 + 按 pivot 对齐 ----
    // pivot 是归一化坐标:内容里的锚点落在格子的同一相对位置。
    // (0.5,1.0) 就是脚底中心,比"包围盒居中"稳 —— 包围盒会随动作伸缩,居中会跟着漂
    for (std::size_t k = 0; k < frames.size(); ++k)
    {
        Image& frame = frames[k];

        int fw = static_cast<int>(std::lround(static_cast<double>(frame.width()) * scale));
        int fh = static_cast<int>(std::lround(static_cast<double>(frame.height()) * scale));
        fw = std::max(1, std::min(fw, box_w));  // 浮点误差兜底
        fh = std::max(1, std::min(fh, box_h));
        if (!frame.resize(fw, fh))
            continue;

        const std::size_t i = slots[k];
        const int cell_x = static_cast<int>(i % static_cast<std::size_t>(m_cols)) * m_frame_width;
        const int cell_y = static_cast<int>(i / static_cast<std::size_t>(m_cols)) * m_frame_height;

        const int begin_x =
            cell_x
            + static_cast<int>(std::lround(static_cast<double>(m_pivot_x)
                                           * static_cast<double>(m_frame_width - fw)));
        const int begin_y =
            cell_y
            + static_cast<int>(std::lround(static_cast<double>(m_pivot_y)
                                           * static_cast<double>(m_frame_height - fh)));

        const unsigned char* src = frame.m_data.get();
        if (!src)
            continue;

        for (int y = 0; y < fh; ++y)
        {
            const std::size_t dst_base =
                (static_cast<std::size_t>(begin_y) + static_cast<std::size_t>(y)) * merged_w
                + static_cast<std::size_t>(begin_x);
            const std::size_t src_base = static_cast<std::size_t>(y) * static_cast<std::size_t>(fw);
            for (int x = 0; x < fw; ++x)
            {
                for (std::size_t c = 0; c < ch; ++c)
                {
                    merged[(dst_base + static_cast<std::size_t>(x)) * ch + c] =
                        src[(src_base + static_cast<std::size_t>(x)) * ch + c];
                }
            }
        }
    }

    return Image::save(static_cast<int>(merged_w),
                       static_cast<int>(merged_h),
                       static_cast<int>(ch),
                       merged.data(),
                       path);
}

#include "image/sprite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace sprite
{

bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out, int rows, int cols)
{
    if (src.empty() || !src.hasAlpha())
        return false;

    const int w = src.width();
    const int h = src.height();
    const int ch = src.channels();
    const unsigned char* data = src.data();
    if (w <= 0 || h <= 0 || ch <= 0 || !data)
        return false;

    const std::size_t stride = static_cast<std::size_t>(w);
    std::vector<bool> visited(stride * static_cast<std::size_t>(h), false);

    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t start =
                static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x);
            if (visited[start])
                continue;

            // 全透明像素本身就是背景,不参与分割
            if (data[start * static_cast<std::size_t>(ch) + 3] == 0)
            {
                visited[start] = true;
                continue;
            }

            int min_x = x;
            int min_y = y;
            int max_x = x;
            int max_y = y;

            std::queue<std::pair<int, int>> q;
            q.push({x, y});
            visited[start] = true;

            while (!q.empty())
            {
                const auto [cx, cy] = q.front();
                q.pop();

                min_x = std::min(min_x, cx);
                min_y = std::min(min_y, cy);
                max_x = std::max(max_x, cx);
                max_y = std::max(max_y, cy);

                const int dx[4] = {-1, 1, 0, 0};
                const int dy[4] = {0, 0, -1, 1};
                for (int i = 0; i < 4; ++i)
                {
                    const int nx = cx + dx[i];
                    const int ny = cy + dy[i];
                    if (nx < 0 || nx >= w || ny < 0 || ny >= h)
                        continue;

                    const std::size_t ni =
                        static_cast<std::size_t>(ny) * stride + static_cast<std::size_t>(nx);
                    if (visited[ni])
                        continue;

                    visited[ni] = true;
                    if (data[ni * static_cast<std::size_t>(ch) + 3] != 0)
                        q.push({nx, ny});
                }
            }

            out.push_back({min_x, min_y, max_x - min_x + 1, max_y - min_y + 1});
        }
    }

    int f_w = src.width() / cols;
    int f_h = src.height() / rows;

    if (f_w * f_h == 0)
    {
        return false;
    }

    std::sort(out.begin(), out.end(), [f_w, f_h](const Rect& a, const Rect& b) { // 保持顺序
            const int ra = a.y / f_h;
            const int rb = b.y / f_h;
            const int ca = a.x / f_w;
            const int cb = b.x / f_w;
            if (ra != rb) return ra < rb;
            return ca < cb;
    });
    return true;
}

bool register_bounds(const std::string& path,
                     int rows,
                     int cols,
                     int frames,
                     float fill_ratio,
                     float pivot_x,
                     float pivot_y)
{
    if (path.empty() || rows <= 0 || cols <= 0 || frames <= 0)
        return false;
    if (!std::isfinite(fill_ratio) || fill_ratio < 0.0f || fill_ratio > 1.0f)
        return false;
    if (!std::isfinite(pivot_x) || pivot_x < 0.0f || pivot_x > 1.0f || !std::isfinite(pivot_y)
        || pivot_y < 0.0f || pivot_y > 1.0f)
    {
        return false;
    }

    Image src;
    bool trim = false;
    if (!src.load(path))
        return false;

    // 只接受 4 通道
    if (!src.hasAlpha())
        return false;

    // ---- 1) 包围盒 ----
    std::vector<Rect> bounds;
    if (!alpha_connected_bounds(src, bounds, rows, cols))
        return false;

    if (static_cast<int>(bounds.size()) != frames)
    {
        // alpha 分割失败,退回固定网格
        trim = true;
        const int cell_w = src.width() / cols;
        const int cell_h = src.height() / rows;
        if (cell_w <= 0 || cell_h <= 0)
            return false;

        bounds.clear();
        for (int r = 0; r < rows; ++r)
        {
            for (int c = 0; c < cols; ++c)
            {
                if (static_cast<int>(bounds.size()) >= frames)
                    break;
                bounds.push_back({c * cell_w, r * cell_h, cell_w, cell_h});
            }
        }
    }
    if (static_cast<int>(bounds.size()) != frames)
        return false;

    // ---- 2) 裁剪 ----
    const std::vector<Image> cropped = src.crop_by_rects(bounds);
    if (static_cast<int>(cropped.size()) != frames)
        return false;

    // ---- 3) 拼接 ----
    // 格子取所有包围盒的最大宽高,所以 scale 恒为 1,不放大也不缩小;
    // 已经按包围盒裁过,不再裁边
    int cell_w = 1;
    int cell_h = 1;
    for (const Rect& r : bounds)
    {
        cell_w = std::max(cell_w, r.w);
        cell_h = std::max(cell_h, r.h);
    }

    return stitch(cropped, path, rows, cols, cell_w, cell_h, fill_ratio, pivot_x, pivot_y, trim);
}

bool stitch(const std::vector<Image>& frames,
            const std::string& path,
            int rows,
            int cols,
            int frame_width,
            int frame_height,
            float fill_ratio,
            float pivot_x,
            float pivot_y,
            bool auto_trim)
{
    if (frames.empty() || rows <= 0 || cols <= 0 || frame_width <= 0 || frame_height <= 0)
    {
        return false;
    }
    if (!std::isfinite(fill_ratio) || fill_ratio < 0.0f || fill_ratio > 1.0f)
        return false;
    if (!std::isfinite(pivot_x) || pivot_x < 0.0f || pivot_x > 1.0f || !std::isfinite(pivot_y)
        || pivot_y < 0.0f || pivot_y > 1.0f)
    {
        return false;
    }

    // 一帧最多占格子的多大比例(留白由 fill_ratio 决定)
    const int box_w =
        std::max(1, static_cast<int>(std::lround(frame_width * static_cast<double>(fill_ratio))));
    const int box_h =
        std::max(1, static_cast<int>(std::lround(frame_height * static_cast<double>(fill_ratio))));

    const std::size_t merged_w =
        static_cast<std::size_t>(cols) * static_cast<std::size_t>(frame_width);
    const std::size_t merged_h =
        static_cast<std::size_t>(rows) * static_cast<std::size_t>(frame_height);
    if (merged_w > static_cast<std::size_t>(Image::MAX_IMAGE_DIMENSION)
        || merged_h > static_cast<std::size_t>(Image::MAX_IMAGE_DIMENSION))
    {
        return false;  // 拼出来超出单图上限,提前拦住,别先分配再失败
    }

    // 图集固定 4 通道,通道数不用再算
    constexpr std::size_t ch = 4;
    const std::size_t grid = static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols);
    const std::size_t count = std::min(frames.size(), grid);

    // ---- 第一遍:拷贝一份帧(不动入参),可选裁边 ----
    std::vector<Image> local;
    std::vector<std::size_t> slots;  // 每帧原本落在第几个格子
    local.reserve(count);
    slots.reserve(count);

    for (std::size_t i = 0; i < count; ++i)
    {
        Image frame = frames[i];
        if (frame.empty())
            continue;

        // 图集固定 4 通道,不做转换
        if (!frame.hasAlpha())
            return false;

        if (auto_trim)
        {
            // 全透明时返回 false,用原帧继续,不能因此丢掉这一帧
            static_cast<void>(frame.trim());
        }

        local.push_back(std::move(frame));
        slots.push_back(i);
    }
    if (local.empty())
        return false;

    // ---- 第二遍:全帧共用一个缩放系数 ----
    // 按最大的那帧算。逐帧各自缩放的话,宽高比不同的帧会被额外缩小,播动画时会忽大忽小
    int max_w = 1;
    int max_h = 1;
    for (const auto& f : local)
    {
        max_w = std::max(max_w, f.width());
        max_h = std::max(max_h, f.height());
    }
    const double scale = std::min(static_cast<double>(box_w) / static_cast<double>(max_w),
                                  static_cast<double>(box_h) / static_cast<double>(max_h));

    std::vector<unsigned char> merged(merged_w * merged_h * ch, 0);

    // ---- 第三遍:缩放 + 按 pivot 对齐 ----
    // pivot 是归一化坐标:(0.5,1.0) 是脚底中心,比包围盒居中稳 —— 包围盒会随动作伸缩
    for (std::size_t k = 0; k < local.size(); ++k)
    {
        Image& frame = local[k];

        int fw = static_cast<int>(std::lround(static_cast<double>(frame.width()) * scale));
        int fh = static_cast<int>(std::lround(static_cast<double>(frame.height()) * scale));
        fw = std::max(1, std::min(fw, box_w));  // 浮点误差兜底
        fh = std::max(1, std::min(fh, box_h));
        if (!frame.resize(fw, fh))
            continue;

        const std::size_t i = slots[k];
        const int cell_x = static_cast<int>(i % static_cast<std::size_t>(cols)) * frame_width;
        const int cell_y = static_cast<int>(i / static_cast<std::size_t>(cols)) * frame_height;

        const int begin_x =
            cell_x
            + static_cast<int>(
                std::lround(static_cast<double>(pivot_x) * static_cast<double>(frame_width - fw)));
        const int begin_y =
            cell_y
            + static_cast<int>(
                std::lround(static_cast<double>(pivot_y) * static_cast<double>(frame_height - fh)));

        const unsigned char* src = frame.data();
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

}  // namespace sprite

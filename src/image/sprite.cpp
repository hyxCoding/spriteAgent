#include "image/sprite.hpp"

#include <algorithm>
#include <cstddef>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace sprite
{

bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out)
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

    return true;
}

int sort_frames(std::vector<Rect>& bounds)  // 返回cols
{
    auto vec = std::move(bounds);
    std::sort(vec.begin(), vec.end(), [](const Rect& a, const Rect& b) { return a.y < b.y; });

    std::vector<Rect> res;
    int r = vec.front().y + vec.front().h;
    int cols = 0;
    for (const auto& rect : vec)
    {
        if (rect.y > r)
        {
            std::sort(
                res.begin(), res.end(), [](const Rect& a, const Rect& b) { return a.x < b.x; });
            cols = std::max(cols, static_cast<int>(res.size()));
            for (const auto& x : res)
            {
                bounds.push_back(x);
            }
            res.clear();
            r = rect.y + rect.h;
        }
        res.push_back(rect);
    }

    if (!res.empty())
    {
        std::sort(res.begin(), res.end(), [](const Rect& a, const Rect& b) { return a.x < b.x; });
        cols = std::max(cols, static_cast<int>(res.size()));
        for (const auto& x : res)
        {
            bounds.push_back(x);
        }
    }

    return cols;
}

bool register_bounds(const std::string& path,
                     std::function<void(const Image&, std::vector<Rect>&)> merge)
{
    if (path.empty())
        return false;

    Image src;
    if (!src.load(path) || !src.hasAlpha())
        return false;

    // 包围盒
    std::vector<Rect> bounds;
    if (!alpha_connected_bounds(src, bounds))
        return false;

    if (bounds.empty())  // 透明精灵图直接当对齐成功
        return true;

    merge(src, bounds);  // 视觉模型合并包围盒

    int cols = sort_frames(bounds);
    int rows = static_cast<int>(bounds.size() + cols - 1) / cols;

    const std::vector<Image> cropped = src.crop_by_rects(bounds);

    return stitch(cropped, path, rows, cols, false);
}

bool stitch(
    const std::vector<Image>& frames, const std::string& path, int rows, int cols, bool auto_trim)
{
    if (frames.empty() || rows <= 0 || cols <= 0)
        return false;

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

    // ---- 格子尺寸:取所有帧里最大的,帧原尺寸放进格子 ----
    int cell_w = 1;
    int cell_h = 1;
    for (const auto& f : local)
    {
        cell_w = std::max(cell_w, f.width());
        cell_h = std::max(cell_h, f.height());
    }

    const std::size_t merged_w = static_cast<std::size_t>(cols) * static_cast<std::size_t>(cell_w);
    const std::size_t merged_h = static_cast<std::size_t>(rows) * static_cast<std::size_t>(cell_h);
    if (merged_w > static_cast<std::size_t>(Image::MAX_IMAGE_DIMENSION)
        || merged_h > static_cast<std::size_t>(Image::MAX_IMAGE_DIMENSION))
    {
        return false;  // 拼出来超出单图上限,提前拦住,别先分配再失败
    }

    std::vector<unsigned char> merged(merged_w * merged_h * ch, 0);

    // ---- 第二遍:居中贴进各自的格子 ----
    for (std::size_t k = 0; k < local.size(); ++k)
    {
        const Image& frame = local[k];
        const int fw = frame.width();
        const int fh = frame.height();
        const unsigned char* src = frame.data();
        if (!src)
            continue;

        const std::size_t i = slots[k];
        const int cell_x = static_cast<int>(i % static_cast<std::size_t>(cols)) * cell_w;
        const int cell_y = static_cast<int>(i / static_cast<std::size_t>(cols)) * cell_h;
        const int begin_x = cell_x + (cell_w - fw) / 2;
        const int begin_y = cell_y + (cell_h - fh) / 2;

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

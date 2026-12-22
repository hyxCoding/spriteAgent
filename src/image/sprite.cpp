#include "image/sprite.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace sprite
{

namespace
{

void blit_frame(
    std::vector<unsigned char>& dst, std::size_t dst_w, const Image& frame, int dst_x, int dst_y)
{
    constexpr std::size_t ch = 4;
    const std::size_t row_bytes = static_cast<std::size_t>(frame.width()) * ch;
    const unsigned char* src = frame.data();

    for (int y = 0; y < frame.height(); ++y)
    {
        const std::size_t dst_off =
            ((static_cast<std::size_t>(dst_y) + static_cast<std::size_t>(y)) * dst_w
             + static_cast<std::size_t>(dst_x))
            * ch;
        const std::size_t src_off = static_cast<std::size_t>(y) * row_bytes;
        std::memcpy(dst.data() + dst_off, src + src_off, row_bytes);
    }
}

}  // namespace

bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out)
{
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

                const int dx[8] = {-1, 1, 0, 0, -1, -1, 1, 1};
                const int dy[8] = {0, 0, -1, 1, -1, 1, -1, 1};
                for (int i = 0; i < 8; ++i)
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

bool split_frames(const Image& src,
                  std::function<void(const Image&, std::vector<Rect>&)> merge,
                  std::vector<Image>& frames,
                  int& rows,
                  int& cols)
{
    frames.clear();
    rows = 0;
    cols = 0;

    // 包围盒
    std::vector<Rect> bounds;
    if (!alpha_connected_bounds(src, bounds))
        return false;

    if (bounds.empty())  // 整张图都是透明的,没有可拆的帧
        return false;

    merge(src, bounds);  // 视觉模型合并包围盒

    cols = sort_frames(bounds);
    if (cols <= 0)
        return false;

    const int n = static_cast<int>(bounds.size());
    rows = (n + cols - 1) / cols;

    // 按包围盒逐帧裁出来,顺序就是 sort_frames 排好的阅读顺序
    frames = src.crop_by_rects(bounds);
    return !frames.empty();
}

bool stitch(const std::vector<Image>& frames,
            const std::vector<std::pair<int, int>>& offsets,
            int canvas_w,
            int canvas_h,
            int rows,
            int cols,
            const std::string& path)
{
    if (frames.empty() || frames.size() != offsets.size() || canvas_w <= 0 || canvas_h <= 0
        || rows <= 0 || cols <= 0)
    {
        return false;
    }

    const std::size_t merged_w = static_cast<std::size_t>(cols) * canvas_w;
    const std::size_t merged_h = static_cast<std::size_t>(rows) * canvas_h;
    constexpr std::size_t ch = 4;

    std::vector<unsigned char> merged(merged_w * merged_h * ch, 0);

    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const int cell_x = static_cast<int>(i % static_cast<std::size_t>(cols)) * canvas_w;
        const int cell_y = static_cast<int>(i / static_cast<std::size_t>(cols)) * canvas_h;
        blit_frame(
            merged, merged_w, frames[i], cell_x + offsets[i].first, cell_y + offsets[i].second);
    }

    return Image::save(static_cast<int>(merged_w),
                       static_cast<int>(merged_h),
                       static_cast<int>(ch),
                       merged.data(),
                       path);
}

bool make_bounds_preview(const Image& src, const std::vector<Rect>& bounds, Image& out)
{
    if (src.empty())
        return false;

    Image preview = src;
    const int tw = preview.width();
    const int th = preview.height();
    const std::size_t w = static_cast<std::size_t>(tw);
    const std::size_t h = static_cast<std::size_t>(th);
    unsigned char* px = preview.mutableData();

    // 铺白底:按 alpha 混到白色,最后统一置不透明
    for (std::size_t i = 0; i < w * h; ++i)
    {
        const int a = px[i * 4 + 3];
        for (std::size_t c = 0; c < 3; ++c)
        {
            px[i * 4 + c] = static_cast<unsigned char>(
                (static_cast<int>(px[i * 4 + c]) * a + 255 * (255 - a)) / 255);
        }
        px[i * 4 + 3] = 255;
    }

    const auto put = [px, w, h](int x, int y, int r, int g, int b)
    {
        if (x < 0 || y < 0 || static_cast<std::size_t>(x) >= w || static_cast<std::size_t>(y) >= h)
            return;
        const std::size_t i = (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4;
        px[i] = static_cast<unsigned char>(r);
        px[i + 1] = static_cast<unsigned char>(g);
        px[i + 2] = static_cast<unsigned char>(b);
    };

    for (const Rect& r : bounds)
    {
        const int x0 = std::max(0, r.x);
        const int y0 = std::max(0, r.y);
        const int x1 = std::min(tw - 1, r.x + r.w - 1);
        const int y1 = std::min(th - 1, r.y + r.h - 1);
        for (int i = 1; i <= 3; ++i)
        {
            for (int x = x0 - i; x <= x1 + i; ++x)
            {
                put(x, y0 - i, 220, 30, 30);
                put(x, y1 + i, 220, 30, 30);
            }
            for (int y = y0 - i; y <= y1 + i; ++y)
            {
                put(x0 - i, y, 220, 30, 30);
                put(x1 + i, y, 220, 30, 30);
            }
        }
    }

    out = std::move(preview);
    return true;
}

bool make_align_preview(const std::vector<Image>& frames,
                        const std::vector<std::pair<int, int>>& offsets,
                        int canvas_w,
                        int canvas_h,
                        int rows,
                        int cols,
                        bool compare_first,
                        std::string& hint,
                        Image& out)
{
    hint.clear();
    if (frames.size() < 2 || frames.size() != offsets.size() || canvas_w <= 0 || canvas_h <= 0
        || rows <= 0 || cols <= 0)
    {
        return false;
    }
    for (const auto& frame : frames)
    {
        if (frame.empty())
            return false;
    }

    const long long sheet_w = static_cast<long long>(cols) * canvas_w;
    const long long sheet_h = static_cast<long long>(rows) * canvas_h;
    if (sheet_w > Image::MAX_IMAGE_DIMENSION || sheet_h > Image::MAX_IMAGE_DIMENSION)
        return false;

    const std::size_t merged_w = static_cast<std::size_t>(sheet_w);
    const std::size_t merged_h = static_cast<std::size_t>(sheet_h);
    const std::size_t pair_count = frames.size() - 1;
    constexpr std::size_t ch = 4;

    std::vector<unsigned char> sheet(merged_w * merged_h * ch, 40);
    for (std::size_t i = 3; i < sheet.size(); i += 4)
        sheet[i] = 255;

    const auto active = [](const Image& frame, int ox, int oy, int x, int y)
    {
        const int lx = x - ox;
        const int ly = y - oy;
        if (lx < 0 || ly < 0 || lx >= frame.width() || ly >= frame.height())
            return false;
        const std::size_t i =
            (static_cast<std::size_t>(ly) * static_cast<std::size_t>(frame.width())
             + static_cast<std::size_t>(lx))
            * 4;
        return frame.data()[i + 3] != 0;
    };

    for (std::size_t k = 0; k < pair_count; ++k)
    {
        const std::size_t ref = compare_first ? 0 : k;
        const Image& ref_frame = frames[ref];
        const Image& curr = frames[k + 1];
        const int ref_x = offsets[ref].first;
        const int ref_y = offsets[ref].second;
        const int curr_x = offsets[k + 1].first;
        const int curr_y = offsets[k + 1].second;
        const int cell_x = static_cast<int>(k % static_cast<std::size_t>(cols)) * canvas_w;
        const int cell_y = static_cast<int>(k / static_cast<std::size_t>(cols)) * canvas_h;
        long long sum = 0;
        long long sum_a = 0;
        long long sum_b = 0;

        for (int y = 0; y < canvas_h; ++y)
        {
            const std::size_t row = static_cast<std::size_t>(cell_y + y) * merged_w;
            for (int x = 0; x < canvas_w; ++x)
            {
                const bool a = active(ref_frame, ref_x, ref_y, x, y);
                const bool b = active(curr, curr_x, curr_y, x, y);

                unsigned char* d = sheet.data() + (row + static_cast<std::size_t>(cell_x + x)) * ch;
                if (a & b)
                {
                    d[0] = 255;
                    d[1] = 255;
                    d[2] = 255;
                    ++sum;
                    ++sum_a;
                    ++sum_b;
                }
                else if (a)
                {
                    d[0] = 255;
                    d[1] = 0;
                    d[2] = 255;
                    ++sum_a;
                }
                else if (b)
                {
                    d[0] = 0;
                    d[1] = 255;
                    d[2] = 0;
                    ++sum_b;
                }
            }
        }

        const auto pct = [](long long part, long long total) -> int
        { return total > 0 ? static_cast<int>((part * 100 + total / 2) / total) : 0; };
        const int frame_a = static_cast<int>(ref) + 1;
        const int frame_b = static_cast<int>(k) + 2;
        hint += "帧 " + std::to_string(frame_a) + " 与帧 " + std::to_string(frame_b) + ": 重叠占帧 "
                + std::to_string(frame_a) + " " + std::to_string(pct(sum, sum_a)) + "%, 占帧 "
                + std::to_string(frame_b) + " " + std::to_string(pct(sum, sum_b)) + "%";
    }

    out = Image::from_rgba(static_cast<int>(merged_w), static_cast<int>(merged_h), sheet.data());
    return !out.empty();
}

}  // namespace sprite

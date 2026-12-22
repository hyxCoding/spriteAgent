#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "image/image.hpp"

namespace sprite
{

// 按 alpha != 0 做八连通分割.单帧内部若有不连通的部分,会被拆成多个包围盒
bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out);

// 帧对齐第一步:先按 alpha 分割;再由视觉模型合并包围盒,最后按包围盒逐帧裁出来。
// 不写盘 —— frames 按阅读顺序(从上到下、从左到右)排好,rows/cols 是建议的网格。
// src 由调用方保证有效(非空、4 通道);整张图全透明(一个包围盒都没有)返回 false
bool split_frames(const Image& src,
                  std::function<void(const Image&, std::vector<Rect>&)> merge,
                  std::vector<Image>& frames,
                  int& rows,
                  int& cols);

// 按帧偏移把帧贴进统一画布的格子,拼成 rows x cols 图集写到 path。
// offsets[i] 是第 i 帧左上角在 canvas_w x canvas_h 格子里的位置;不缩放、不居中
bool stitch(const std::vector<Image>& frames,
            const std::vector<std::pair<int, int>>& offsets,
            int canvas_w,
            int canvas_h,
            int rows,
            int cols,
            const std::string& path);

// 包围盒标注预览:铺白底后画红框,原尺寸返回,不写盘
bool make_bounds_preview(const Image& src, const std::vector<Rect>& bounds, Image& out);

// 生成帧叠加预览图:共 N-1 格,每格叠加参考帧(洋红)与当前帧(绿),重叠白色,空白深灰。
// compare_first=false 时参考帧为前一帧;true 时为第 1 帧。
// hint 逐对给出重叠像素数占各自帧不透明像素总数的四舍五入整数百分比。
// 网格沿用 rows x cols 与 canvas_w x canvas_h,原尺寸返回,不写盘
bool make_align_preview(const std::vector<Image>& frames,
                        const std::vector<std::pair<int, int>>& offsets,
                        int canvas_w,
                        int canvas_h,
                        int rows,
                        int cols,
                        bool compare_first,
                        std::string& hint,
                        Image& out);

}  // namespace sprite

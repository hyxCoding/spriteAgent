#pragma once

#include <functional>
#include <string>
#include <vector>

#include "image/image.hpp"

namespace sprite
{

// 按 alpha != 0 做四连通分割.单帧内部若有不连通的部分,会被拆成多个包围盒
bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out);

// 图像校准:先按 alpha 分割;再由视觉模型合并包围盒
// 只接受 4 通道,没有 alpha 的图直接返回 false
bool register_bounds(const std::string& path,
                     float fill_ratio,
                     float pivot_x,
                     float pivot_y,
                     std::function<void(const Image&, std::vector<Rect>&)> merge);

// 把多帧按 rows x cols 网格拼成一张图集写到 path。
// frames 按行优先填格子,超出 rows*cols 的部分忽略。只接受 4 通道帧,否则返回 false。
// fill_ratio 控制单帧在格子里的占比,pivot_x / pivot_y 是归一化对齐锚点
// (0.5,1.0) 是脚底中心。这三个都必须在 [0,1] 内,否则返回 false
bool stitch(const std::vector<Image>& frames,
            const std::string& path,
            int rows,
            int cols,
            int frame_width,
            int frame_height,
            float fill_ratio,
            float pivot_x,
            float pivot_y,
            bool auto_trim);

}  // namespace sprite

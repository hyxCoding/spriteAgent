#pragma once

#include <string>
#include <vector>

#include "image/image.hpp"

namespace sprite
{

// 按 alpha != 0 做四连通分割.单帧内部若有不连通的部分,会被拆成多个包围盒
// rows / cols 只用来算格子尺寸,结果按(行,列)排成图集顺序。
bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out, int rows, int cols);

// 图像校准:先按 alpha 分割;分出的块数不等于 frames 时退回 rows x cols 固定网格。
bool register_bounds(const std::string& path,
                     int rows,
                     int cols,
                     int frames,
                     float fill_ratio,
                     float pivot_x,
                     float pivot_y);

// 把多帧按 rows x cols 网格拼成一张图集写到 path。
// frames 按行优先填格子,超出 rows*cols 的部分忽略。只接受 4 通道:
// channels 不是 4、或有帧不带 alpha,都直接返回 false。
// fill_ratio 控制单帧在格子里的占比,pivot_x / pivot_y 是归一化对齐锚点
// (0.5,1.0) 是脚底中心。这三个都必须在 [0,1] 内,否则返回 false
bool stitch(const std::vector<Image>& frames,
            const std::string& path,
            int rows,
            int cols,
            int frame_width,
            int frame_height,
            int channels,
            float fill_ratio,
            float pivot_x,
            float pivot_y,
            bool auto_trim);

}  // namespace sprite

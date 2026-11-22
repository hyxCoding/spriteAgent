#pragma once

#include <functional>
#include <string>
#include <vector>

#include "image/image.hpp"

namespace sprite
{

// 按 alpha != 0 做四连通分割.单帧内部若有不连通的部分,会被拆成多个包围盒
bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out);

// 图像校准:先按 alpha 分割;再由视觉模型合并包围盒,最后按最大帧尺寸拼回图集
// 只接受 4 通道,没有 alpha 的图直接返回 false
bool register_bounds(const std::string& path,
                     std::function<void(const Image&, std::vector<Rect>&)> merge);

// 把多帧按 rows x cols 网格拼成一张图集写到 path。
// frames 按行优先填格子,超出 rows*cols 的部分忽略。只接受 4 通道帧,否则返回 false。
// 格子尺寸取所有帧里最大的那个,帧保持原尺寸居中摆放,不缩放
bool stitch(
    const std::vector<Image>& frames, const std::string& path, int rows, int cols, bool auto_trim);

}  // namespace sprite

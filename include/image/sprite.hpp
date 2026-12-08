#pragma once

#include <functional>
#include <string>
#include <vector>

#include "image/image.hpp"

namespace sprite
{

// 按 alpha != 0 做八连通分割.单帧内部若有不连通的部分,会被拆成多个包围盒
bool alpha_connected_bounds(const Image& src, std::vector<Rect>& out);

// 帧对齐第一步:先按 alpha 分割;再由视觉模型合并包围盒,最后按包围盒逐帧裁出来。
// 不写盘 —— frames 按阅读顺序(从上到下、从左到右)排好,rows/cols 是建议的网格,
// 直接喂给 stitch 就能拼回去。src 由调用方保证有效(非空、4 通道);
// 整张图全透明(一个包围盒都没有)返回 false
bool split_frames(const Image& src,
                  std::function<void(const Image&, std::vector<Rect>&)> merge,
                  std::vector<Image>& frames,
                  int& rows,
                  int& cols);

// 把多帧按 rows x cols 网格拼成一张图集写到 path。
// frames 按行优先填格子,超出 rows*cols 的部分忽略。只接受 4 通道帧,否则返回 false。
// 格子尺寸取所有帧里最大的那个,帧保持原尺寸居中摆放,不缩放
bool stitch(
    const std::vector<Image>& frames, const std::string& path, int rows, int cols, bool auto_trim);

}  // namespace sprite

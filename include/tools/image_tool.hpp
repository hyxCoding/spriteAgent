#pragma once

#include <string>

#include "tools/tool_result.hpp"

struct ToolContext;

// 图片工具。只负责"解析参数 -> 调 Image / sprite -> 写盘 -> 返回一句描述",
// 图像算法不在这里。
//
// 约定:
//   * 参数只认索引 id,不接受任何路径;
//   * 编辑类工具(image_resize)就地改写那张图,写完刷新索引里的宽高;
//   * 生成类工具只给 name,落点由索引决定,
//     写盘前后分两步登记 + 刷新,新 id 当轮就能用;
//   * 写盘直接写目标文件,写到一半失败时目标文件是半截的;
//   * 失败返回失败的 ToolResult,detail 不带 "错误:" 前缀,不抛。
namespace ImageTool
{

// {"id","requirement"}。客户端取 ctx.vision_client,没配时直接提示
ToolResult recognize_image(const std::string& argument, const ToolContext& ctx);

// {"prompt","name","image_ids"?,"size"?,"background"?}
// image_ids 最多 3 个:给了就是图生图,不给就是文生图。
// 单轮多模态、用完即弃,图片数据不进上下文,只留新 id。
ToolResult generate_image(const std::string& argument, const ToolContext& ctx);

// ---------- 图像编辑 ----------

// {"id","w","h","scale"} -> 原地缩放。scale=true 时 w/h 是百分比(200 = 放大到 200%),
// false 时是目标像素尺寸。三个参数都必填
ToolResult image_resize(const std::string& argument, const ToolContext& ctx);

// {"id","name"} -> 按帧集记录的行列、画布和每帧偏移拼成一张图集。只接受帧集索引 id
ToolResult image_stitch(const std::string& argument, const ToolContext& ctx);

// {"id"}
// -> 检查 alpha 连通包围盒数量与尺寸差异,返回是否需要视觉模型合并包围盒或无法拆帧的结论。
//    结论仅作参考,不一定准确;无法处理时需询问用户,用户可要求继续拆帧。
ToolResult image_check_bounds(const std::string& argument, const ToolContext& ctx);

// {"id","use_vision"}
// -> 帧对齐第一步:按 alpha 分割出包围盒;use_vision=true 时再由视觉模型把属于同一帧的碎块合并,
//    整组帧登记为一个帧集索引(初始偏移居中,画布取最大帧尺寸),原图不动。
//    use_vision 必填;视觉模型没配或调用失败时跳过合并,直接按分割结果拆
ToolResult image_split_frames(const std::string& argument, const ToolContext& ctx);

// {"id","mode"}
// -> 按 mode 生成 N-1 格叠加预览图,返回每对帧的重叠比例(占各自帧不透明像素的整数百分比)。
ToolResult image_compare_frames(const std::string& argument, const ToolContext& ctx);

// {"id","adjustments":[{"frame","dx","dy"}...]}
// -> 在帧集偏移上按 dx/dy 累加调整指定帧(第 1 帧为基准不可调)。
ToolResult image_adjust_frames(const std::string& argument, const ToolContext& ctx);

}  // namespace ImageTool

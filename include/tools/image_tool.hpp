#pragma once

#include <string>

#include "tools/tool_result.hpp"

struct ToolContext;

// 图片工具。只负责"解析参数 -> 调 Image / sprite -> 写盘 -> 返回一句描述",
// 图像算法不在这里。
//
// 约定:
//   * 参数只认索引 id,不接受任何路径;
//   * 编辑类工具(image_resize / image_trim)就地改写那张图,写完刷新索引里的宽高;
//   * 生成类工具只给 name,落点由索引决定(generated_images_/ 或 sprite_anim_frames_/),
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

// {"id"} -> 原地按 alpha 裁掉四周透明空白
ToolResult image_trim(const std::string& argument, const ToolContext& ctx);

// {"frame_ids":[...],"name"} + 可选 rows/cols/auto_trim -> 按网格拼成一张图集。
// 格子尺寸取所有帧里最大的,帧保持原尺寸居中摆放。frame_ids 按摆放顺序给。
ToolResult image_stitch(const std::string& argument, const ToolContext& ctx);

// {"id"}
// -> 帧对齐第一步:按 alpha 分割出包围盒,再由视觉模型把属于同一帧的碎块合并,
//    逐帧裁出来存成 sprite_anim_frames_/<原图名>/<原图名>_01.png … _99.png。
//    原图不动,新帧逐个登记进索引。拆完可以单独微调某一帧,再用 image_stitch 拼回去。
//    标注用的预览图留在 .spriteAgent/temp_/<原图 id>.png,不进索引
// 视觉模型没配或调用失败时跳过合并,直接按分割结果拆
ToolResult image_split_frames(const std::string& argument, const ToolContext& ctx);

}  // namespace ImageTool

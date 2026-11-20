#pragma once

#include <string>

#include "tools/tool_result.hpp"

struct ToolContext;

// 图片工具。只负责"解析参数 -> 调 Image / sprite -> 写盘 -> 返回一句描述",
// 不在这里做图像算法。
//
// 约定:
//   * 编辑类工具都接受可选 out_path,省略就覆盖原图;
//   * 写盘走"先写 <name>.tmp.<ext> -> 删旧图 -> 改名",任一步失败原图都还在;
//   * 失败返回失败的 ToolResult,detail 不带 "错误:" 前缀,不抛;
//   * 视觉 / 生图模型从 ToolContext 取,子代理和主代理可以配不同模型。
namespace ImageTool
{

// {"path","requirement"}。客户端取 ctx.vision_client,没配时直接提示
ToolResult recognize_image(const std::string& argument, const ToolContext& ctx);

// {"prompt","out_path","image_paths"?,"size"?,"background"?}
// image_paths 最多 3 张(png/jpg/jpeg/webp):给了就是图生图,不给就是文生图。
// 和 recognize_image 一样是单轮多模态、用完即弃,图片数据不进上下文,只留 out_path。
// 输出统一 png;服务端返回别的格式时照原样落盘并在结果里注明。
// 客户端取 ctx.image_gen_client
ToolResult generate_image(const std::string& argument, const ToolContext& ctx);

// ---------- 图像编辑 ----------

// {"path"} -> 尺寸 / 通道 / 格式 / 文件大小。只读
ToolResult image_info(const std::string& argument);

// {"path","out_path"?} -> 按 out_path 的扩展名重新编码(png/jpg/bmp/tga)
ToolResult image_convert(const std::string& argument);

// {"path","out_path"?} -> 3 通道补成 4 通道(alpha 全不透明)
ToolResult image_convert_rgba(const std::string& argument);

// {"path","x","y","w","h","out_path"?} -> 按像素矩形裁剪,原点左上角
ToolResult image_crop(const std::string& argument);

// {"path","w","h","out_path"?} 或 {"path","scale_x","scale_y","out_path"?} -> 缩放
ToolResult image_resize(const std::string& argument);

// {"path","out_path"?} -> 按 alpha 裁掉四周透明空白
ToolResult image_trim(const std::string& argument);

// {"frames":[...],"out_path"} + 可选 rows/cols/frame_width/frame_height/
// channels/fill_ratio/pivot_x/pivot_y/auto_trim -> 按网格拼成一张图集。
// frames 每项是图片路径,或 {path,x,y,w,h} 表示先从该图裁出这块矩形。
ToolResult image_stitch(const std::string& argument);

// {"path","rows","cols","frames","out_path"?} + 可选 fill_ratio/pivot_x/pivot_y
// -> 帧对齐:按 alpha 分割出每帧的包围盒,裁掉多余空白后按统一缩放系数重拼,写回 path。
// 分割出的块数与 frames 不符时退回 rows x cols 固定网格。要求 4 通道
ToolResult image_register_bounds(const std::string& argument);

}  // namespace ImageTool

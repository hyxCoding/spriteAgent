#pragma once

#include <functional>
#include <string>

#include "llm_client.hpp"

// 图片工具。内部只负责"解析参数 -> 调 Image / ImageStitcher 的方法 -> 写盘 -> 返回一句描述",
// 不在这里做任何图像算法。
//
// 统一约定:
//   * 所有编辑类工具都接受可选字段 out_path;省略就覆盖原图。
//   * 写盘走"先写 <name>.tmp.<ext> -> 删旧图 -> 改名成目标",任何一步失败原图都还在。
//   * 失败一律返回以 "错误:" 开头的文本,不抛异常。
namespace ImageTool
{

// 工具入口:入参是 JSON 字符串 {"path":"图片路径","requirement":"图片处理要求"}
// provider 由调用方注入,内部现取一个视觉模型客户端(视觉模型不一定和主代理同一个);
// 传 provider 而不是现成的 client,是为了在没配置时能给出提示,而不是直接 bad_function_call
// 返回视觉模型按要求处理图片后的文本结果
// 失败返回以 "错误:" 开头的说明文本
std::string recognize_image(const std::string& argument,
                            const std::function<LLMClient()>& provider);

// 工具入口:入参是 JSON 字符串
// {"prompt":"画面描述","out_path":"保存路径(.png)","image_paths"?,"size"?,"background"?}
// image_paths 是输入图(最多 3 张,png/jpg/jpeg/webp):给了就是图生图,不给就是文生图。
// 和 recognize_image 一样是单轮多模态、用完即弃:图片数据不进上下文,只留 out_path。
// 输出统一为 png;服务端返回别的格式时照原样落盘,并在结果文本里注明。
// provider 同样是调用方注入,生图模型不一定和主代理、视觉模型是同一个。
// 返回一句落盘结果(路径、文件大小、尺寸);失败返回以 "错误:" 开头的说明文本
std::string generate_image(const std::string& argument, const std::function<LLMClient()>& provider);

// ---------- 图像编辑 ----------

// {"path"} -> 尺寸 / 通道 / 格式 / 文件大小。只读,不改文件
std::string image_info(const std::string& argument);

// {"path","out_path"?} -> 按 out_path 的扩展名重新编码(png/jpg/bmp/tga)
std::string image_convert(const std::string& argument);

// {"path","out_path"?} -> 3 通道补成 4 通道(alpha 全不透明)
std::string image_convert_rgba(const std::string& argument);

// {"path","x","y","w","h","out_path"?} -> 按像素矩形裁剪,原点左上角
std::string image_crop(const std::string& argument);

// {"path","w","h","out_path"?} 或 {"path","scale_x","scale_y","out_path"?} -> 缩放
std::string image_resize(const std::string& argument);

// {"path","out_path"?} -> 按 alpha 裁掉四周透明空白
std::string image_trim(const std::string& argument);

// {"path","out_path"?} -> u2net 去背景,输出带透明背景的 4 通道图
std::string image_remove_bg(const std::string& argument);

// {"frames":[...],"out_path"} + 可选 rows/cols/frame_width/frame_height/
// channels/fill_ratio/pivot_x/pivot_y/auto_trim -> 按网格拼成一张图集。
// frames 的每一项是图片路径,或 {path,x,y,w,h} 表示先从该图裁出这块矩形。
// 不做抠图:需要透明背景请先对每帧调 image_remove_bg
std::string image_stitch(const std::string& argument);

}  // namespace ImageTool

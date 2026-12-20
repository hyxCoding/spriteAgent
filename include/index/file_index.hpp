#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/result.hpp"

// 工作目录里的 png 索引,一个工作目录一份库: <root>/.spriteAgent/index.db。
// 模型看不到文件系统,所有图片工具只认这里的 id,内部换成绝对路径再往下传。
//
// 普通图片 id = <stem>_<fnv1a32(rel_path) 8 位小写 hex>,存放在 files 表。
// 帧集 id = set_<源图 id>,存放在 frame_sets 表,
// 代表 .spriteAgent/frame_sets_/<源图 id>/ 下 01.png..NN.png 这组帧文件。
//
// 新文件的落点也在这里定,工具层不拼路径:
//   生成的图   <root>/generated_images_/<name>.png
//   拆帧产物   <root>/.spriteAgent/frame_sets_/<源图 id>/01.png … 99.png
namespace file_index
{

struct Entry
{
    std::string id;
    std::string rel_path;     // 正斜杠,相对工作目录;帧集以 / 结尾
    int width = 0;            // 帧集时是统一画布宽
    int height = 0;           // 帧集时是统一画布高
    std::string description;  // 空 = 还没问过用户
    bool is_frame_set = false;
    int frame_count = 0;
    int rows = 0;
    int cols = 0;
    std::vector<std::pair<int, int>> offsets;  // 仅帧集有值,按 idx 1..frame_count 排
};

// 一次登记的结果:索引 id + 该往哪儿写。文件此时还不存在
struct Slot
{
    std::string id;
    std::string abs_path;
};

// id 解析出来的路径
struct Located
{
    std::string abs_path;
    std::string rel_path;
};

// 一页索引
struct Page
{
    int total = 0;    // 库里一共多少条
    int missing = 0;  // 其中多少条没有描述
    std::vector<Entry> items;
};

struct FrameSetInfo
{
    std::string id;
    std::string rel_dir;  // 正斜杠,相对工作目录,不带结尾斜杠
    std::string source_id;
    std::string description;
    int canvas_w = 0;
    int canvas_h = 0;
    int frame_count = 0;
    int rows = 0;
    int cols = 0;
    std::vector<std::pair<int, int>> offsets;  // 按 idx 1..frame_count 排
};

struct FrameFile
{
    std::string abs_path;
    int width = 0;
    int height = 0;
};

// 已通过磁盘校验的帧集
struct FrameSet
{
    FrameSetInfo info;
    std::vector<FrameFile> frames;  // 按帧序,已校验存在且尺寸+偏移不超画布
};

// 拆帧写盘前拿到的帧集落点
struct FrameSetTarget
{
    std::string abs_dir;
    std::vector<std::string> abs_paths;
};

class FileIndex
{
   public:
    FileIndex();
    ~FileIndex();

    FileIndex(const FileIndex&) = delete;
    FileIndex& operator=(const FileIndex&) = delete;
    FileIndex(FileIndex&&) = delete;
    FileIndex& operator=(FileIndex&&) = delete;

    // 打开(不存在则创建) <root>/.spriteAgent/index.db。root 必须是已存在的目录。
    // 失败时对象保持未打开状态,调用方降级为"索引不可用",不该挡住对话
    Result<bool> open(const std::string& root);

    bool is_open() const;

    // 工作目录的绝对路径,正斜杠,不带结尾分隔符
    const std::string& root() const;

    // 全目录同步:新出现的 png 入索引、宽高变了更新、磁盘上没了的删掉(描述一起删)。
    // .spriteAgent 内部产物不参与扫描
    // 每轮对话开头调一次
    Result<bool> scan();

    // 拆帧标注预览图的路径(是文件不是目录): <root>/.spriteAgent/temp_/<id>.png。
    // 不进索引,也不自动删
    std::string temp_preview_path(const std::string& id);

    // a) 登记一张即将写入的新图。name 只能是文件名,落在 generated_images_/ 下。
    //    文件还不存在,宽高先记 0 —— 写完盘调 update_size 补上。同名重复登记返回原 id
    Result<Slot> register_image(const std::string& name);

    // b) 拆帧写盘前算出帧集目录和 01.png..NN.png 的落点,不写库也不动文件
    Result<FrameSetTarget> prepare_frame_set(const std::string& source_id, int count);

    // c) 所有帧写完后登记/覆盖帧集元数据与偏移。沿用同目录旧记录的描述,返回帧集 id
    Result<std::string> register_frame_set(const std::string& source_id,
                                           int count,
                                           int canvas_w,
                                           int canvas_h,
                                           int rows,
                                           int cols,
                                           const std::vector<std::pair<int, int>>& offsets);

    // d) 从磁盘重读宽高,刷新普通图片记录。原地改图之后调
    Result<bool> update_size(const std::string& id);

    // 按 id 查帧集并校验目录内编号帧齐全、可读、尺寸+偏移不超画布;失效时删掉该帧集记录
    Result<FrameSet> load_frame_set(const std::string& id);

    // 更新帧集画布尺寸与全部帧偏移,单事务写回
    Result<bool> update_frame_set_offsets(const std::string& id,
                                          int canvas_w,
                                          int canvas_h,
                                          const std::vector<std::pair<int, int>>& offsets);

    // missing_only 只列没有描述的。普通图片和帧集一起列出
    Result<Page> list(bool missing_only, int limit);

    // 按 id 查,只返回查到的那些,条数可能少于 ids。id 区分大小写,可查普通图片或帧集
    Result<std::vector<Entry>> find_many(const std::vector<std::string>& ids);

    // 批量改描述,返回真正更新了几条(不存在的 id 不算),支持普通图片和帧集
    Result<int> set_descriptions(const std::vector<std::pair<std::string, std::string>>& items);

    // 普通图片 id -> 路径。查不到直接报错,id 区分大小写
    Result<Located> locate(const std::string& id);

   private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace file_index

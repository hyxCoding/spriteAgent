#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/result.hpp"

// 工作目录里的 png 索引,一个工作目录一份库: <root>/.spriteAgent/index.db。
// 模型看不到文件系统,所有图片工具只认这里的 id,内部换成绝对路径再往下传。
//
// id = <stem>_<fnv1a32(rel_path) 8 位小写 hex>。哈希按**相对路径**算,不按内容 ——
// 原地 resize 之后 id 必须不变,否则模型手里刚拿到的 id 会当场失效。
//
// 新文件的落点也在这里定,工具层不拼路径:
//   生成的图   <root>/generated_images_/<name>.png
//   拆帧产物   <root>/sprite_anim_frames_/<源图主干>/<源图主干>_01.png … _99.png
namespace file_index
{

struct Entry
{
    std::string id;
    std::string rel_path;  // 正斜杠,相对工作目录
    int width = 0;
    int height = 0;
    std::string description;  // 空 = 还没问过用户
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
    // 每轮对话开头调一次
    Result<bool> scan();

    // 拆帧标注预览图的路径(是文件不是目录): <root>/.spriteAgent/temp_/<id>.png。
    // 不进索引,也不自动删
    std::string temp_preview_path(const std::string& id);

    // a) 登记一张即将写入的新图。name 只能是文件名,落在 generated_images_/ 下。
    //    文件还不存在,宽高先记 0 —— 写完盘调 update_size 补上。同名重复登记返回原 id
    Result<Slot> register_image(const std::string& name);

    // b) 登记拆帧产物,落在 sprite_anim_frames_/<源图主干>/ 下,一共 count 个(1-99)。
    //    返回顺序就是帧序
    Result<std::vector<Slot>> register_frames(const std::string& id, int count);

    // c) 从磁盘重读宽高,刷新这条记录。原地改图之后调
    Result<bool> update_size(const std::string& id);

    // 按相对路径升序。missing_only 只列没有描述的
    Result<Page> list(bool missing_only, int limit);

    // 按 id 查,只返回查到的那些,条数可能少于 ids。id 区分大小写
    Result<std::vector<Entry>> find_many(const std::vector<std::string>& ids);

    // 批量改描述,返回真正更新了几条(不存在的 id 不算)
    Result<int> set_descriptions(const std::vector<std::pair<std::string, std::string>>& items);

    // id -> 路径。查不到直接报错,id 区分大小写
    Result<Located> locate(const std::string& id);

   private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace file_index

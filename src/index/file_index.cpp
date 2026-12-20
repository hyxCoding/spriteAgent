#include "index/file_index.hpp"

#include <SQLiteCpp/SQLiteCpp.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "common/encoding.hpp"
#include "common/image_format.hpp"
#include "common/log.hpp"
#include "image/image.hpp"

namespace
{

namespace fs = std::filesystem;

// 一次扫描最多收多少个 png,防止把一整个素材盘拖进来
constexpr std::size_t kMaxFiles = 20000;

// 新文件的落点,工具层不拼路径
constexpr char kSpriteDir[] = ".spriteAgent";
constexpr char kOutputDir[] = "generated_images_";
constexpr char kFrameSetsDir[] = "frame_sets_";
constexpr char kTempDir[] = "temp_";

// 帧名补零到两位,所以最多 99 帧
constexpr int kMaxFrames = 99;

// 递归时跳过的目录:以 . 开头的全跳过
bool skip_dir(const std::string& name)
{
    return name.empty() || name[0] == '.';
}

const char* const kSchemaSql = R"sql(
CREATE TABLE IF NOT EXISTS files (
    id          TEXT PRIMARY KEY,
    rel_path    TEXT NOT NULL UNIQUE,
    width       INTEGER NOT NULL,
    height      INTEGER NOT NULL,
    description TEXT NOT NULL DEFAULT ''
) STRICT;

CREATE TABLE IF NOT EXISTS frame_sets (
    id          TEXT PRIMARY KEY,
    rel_dir     TEXT NOT NULL UNIQUE,
    source_id   TEXT NOT NULL DEFAULT '',
    canvas_w    INTEGER NOT NULL,
    canvas_h    INTEGER NOT NULL,
    frame_count INTEGER NOT NULL,
    rows        INTEGER NOT NULL DEFAULT 0,
    cols        INTEGER NOT NULL DEFAULT 0,
    description TEXT NOT NULL DEFAULT ''
) STRICT;

CREATE TABLE IF NOT EXISTS frame_offsets (
    set_id   TEXT NOT NULL,
    idx      INTEGER NOT NULL,
    offset_x INTEGER NOT NULL,
    offset_y INTEGER NOT NULL,
    PRIMARY KEY (set_id, idx)
) STRICT;
)sql";

// path -> 正斜杠 UTF-8。path::string() 在 Windows 上按 ANSI 转,中文路径会抛
std::string generic_utf8(const fs::path& p)
{
    std::string s = encoding::path_to_utf8(p);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

std::string hex8(const std::string& str)
{
    std::uint32_t v = 2166136261u;
    for (const char c : str)
    {
        v ^= static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        v *= 16777619u;
    }
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s(8, '0');
    for (std::size_t i = 8; i > 0; --i)
    {
        s[i - 1] = kDigits[v & 0xFu];
        v >>= 4;
    }
    return s;
}

// 文件名主干:去目录、去扩展名
std::string file_stem(const std::string& rel_path)
{
    const auto slash = rel_path.find_last_of('/');
    std::string name = (slash == std::string::npos) ? rel_path : rel_path.substr(slash + 1);

    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos)
        name.erase(dot);
    return name;
}

// 主干进 id 前洗干净:空白和标点会让模型抄错
std::string stem_of(const std::string& rel_path)
{
    std::string name = file_stem(rel_path);

    for (char& c : name)
    {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x80 && std::isalnum(u) == 0 && c != '_' && c != '-')
            c = '_';
    }
    return name.empty() ? std::string("img") : name;
}

std::string pad2(int v)
{
    std::string s = std::to_string(v);
    return s.size() < 2 ? "0" + s : s;
}

std::string make_id(const std::string& rel_path)
{
    return stem_of(rel_path) + "_" + hex8(rel_path);
}

std::string make_set_id(const std::string& source_id)
{
    return "set_" + source_id;
}

// 8 位 hash 撞了才可能重,加 _2.._9 后缀
std::string unique_id(SQLite::Database& db, const std::string& rel_path)
{
    const std::string base = make_id(rel_path);
    std::string id = base;

    for (int n = 2; n <= 9; ++n)
    {
        SQLite::Statement q(db, "SELECT rel_path FROM files WHERE id = ?");
        q.bind(1, id);
        if (!q.executeStep())
            return id;
        id = base + "_" + std::to_string(n);
    }
    return {};
}

// 插一行新记录,返回 id;撞 id 返回空串,跳过还是报错交给调用方
std::string insert_row(SQLite::Database& db, const std::string& rel, int w, int h)
{
    const std::string id = unique_id(db, rel);
    if (id.empty())
        return {};

    SQLite::Statement ins(db,
                          "INSERT INTO files (id, rel_path, width, height) VALUES (?, ?, ?, ?)");
    ins.bind(1, id);
    ins.bind(2, rel);
    ins.bind(3, w);
    ins.bind(4, h);
    ins.exec();
    return id;
}

// 登记相对路径,返回 id 和绝对路径。文件可能还没写,宽高先记 0;重复登记沿用原 id
file_index::Slot register_rel(SQLite::Database& db, const std::string& root, const std::string& rel)
{
    const std::string abs = root + "/" + rel;

    SQLite::Statement q(db, "SELECT id FROM files WHERE rel_path = ?");
    q.bind(1, rel);
    if (q.executeStep())
        return {q.getColumn(0).getString(), abs};

    const std::string id = insert_row(db, rel, 0, 0);
    if (id.empty())
        throw std::runtime_error("id 冲突: " + rel);

    return {id, abs};
}

// 01.png..99.png 才算编号帧文件;其他文件名忽略
bool parse_numbered_frame(const std::string& name, int& idx)
{
    if (name.size() != 6 || name[2] != '.' || name[3] != 'p' || name[4] != 'n' || name[5] != 'g')
        return false;
    if (std::isdigit(static_cast<unsigned char>(name[0])) == 0
        || std::isdigit(static_cast<unsigned char>(name[1])) == 0)
    {
        return false;
    }

    idx = (name[0] - '0') * 10 + (name[1] - '0');
    return true;
}

std::string frame_rel_path(const std::string& rel_dir, int idx)
{
    return rel_dir + "/" + pad2(idx) + ".png";
}

std::string frame_set_rel_dir(const std::string& source_id)
{
    return std::string(kSpriteDir) + "/" + kFrameSetsDir + "/" + source_id;
}

std::vector<std::pair<int, int>> read_offsets(SQLite::Database& db, const std::string& set_id)
{
    SQLite::Statement q(
        db, "SELECT offset_x, offset_y FROM frame_offsets WHERE set_id = ? ORDER BY idx");
    q.bind(1, set_id);

    std::vector<std::pair<int, int>> out;
    while (q.executeStep())
        out.emplace_back(q.getColumn(0).getInt(), q.getColumn(1).getInt());
    return out;
}

bool query_frame_set_info(SQLite::Database& db,
                          const std::string& id,
                          file_index::FrameSetInfo& out)
{
    SQLite::Statement q(
        db,
        "SELECT id, rel_dir, source_id, canvas_w, canvas_h, frame_count, rows, cols, description "
        "FROM frame_sets WHERE id = ?");
    q.bind(1, id);
    if (!q.executeStep())
        return false;

    out.id = q.getColumn(0).getString();
    out.rel_dir = q.getColumn(1).getString();
    out.source_id = q.getColumn(2).getString();
    out.canvas_w = q.getColumn(3).getInt();
    out.canvas_h = q.getColumn(4).getInt();
    out.frame_count = q.getColumn(5).getInt();
    out.rows = q.getColumn(6).getInt();
    out.cols = q.getColumn(7).getInt();
    out.description = q.getColumn(8).getString();
    return true;
}

void delete_frame_set_rows(SQLite::Database& db, const std::string& set_id)
{
    SQLite::Statement del_off(db, "DELETE FROM frame_offsets WHERE set_id = ?");
    del_off.bind(1, set_id);
    del_off.exec();

    SQLite::Statement del_set(db, "DELETE FROM frame_sets WHERE id = ?");
    del_set.bind(1, set_id);
    del_set.exec();
}

void replace_offsets(SQLite::Database& db,
                     const std::string& set_id,
                     const std::vector<std::pair<int, int>>& offsets)
{
    SQLite::Statement del(db, "DELETE FROM frame_offsets WHERE set_id = ?");
    del.bind(1, set_id);
    del.exec();

    SQLite::Statement ins(
        db, "INSERT INTO frame_offsets (set_id, idx, offset_x, offset_y) VALUES (?, ?, ?, ?)");
    for (std::size_t i = 0; i < offsets.size(); ++i)
    {
        ins.bind(1, set_id);
        ins.bind(2, static_cast<int>(i + 1));
        ins.bind(3, offsets[i].first);
        ins.bind(4, offsets[i].second);
        ins.exec();
        ins.reset();
    }
}

file_index::Entry read_file_entry(SQLite::Statement& q)
{
    file_index::Entry e;
    e.id = q.getColumn(0).getString();
    e.rel_path = q.getColumn(1).getString();
    e.width = q.getColumn(2).getInt();
    e.height = q.getColumn(3).getInt();
    e.description = q.getColumn(4).getString();
    return e;
}

file_index::Entry read_frame_set_entry(SQLite::Statement& q)
{
    file_index::Entry e;
    e.id = q.getColumn(0).getString();
    e.rel_path = q.getColumn(1).getString() + "/";
    e.width = q.getColumn(2).getInt();
    e.height = q.getColumn(3).getInt();
    e.frame_count = q.getColumn(4).getInt();
    e.rows = q.getColumn(5).getInt();
    e.cols = q.getColumn(6).getInt();
    e.description = q.getColumn(7).getString();
    e.is_frame_set = true;
    return e;
}

template <typename T, typename F>
Result<T> attempt(F&& f)
{
    try
    {
        return make_value(f());
    }
    catch (const std::exception& e)
    {
        return make_error<T>(Err::Storage, e.what());
    }
}

}  // namespace

struct file_index::FileIndex::Impl
{
    std::string root;  // 正斜杠,不带结尾分隔符
    fs::path root_path;
    std::unique_ptr<SQLite::Database> conn;

    SQLite::Database& db() const
    {
        if (!conn)
            throw std::runtime_error("索引未打开");
        return *conn;
    }
};

file_index::FileIndex::FileIndex() : m_impl(std::make_unique<Impl>())
{
}

file_index::FileIndex::~FileIndex() = default;

Result<bool> file_index::FileIndex::open(const std::string& root)
{
    if (root.empty())
        return make_error<bool>(Err::Storage, "工作目录为空");

    fs::path dir = encoding::to_path(root);
    if (dir.empty())
        return make_error<bool>(Err::Storage, "工作目录不是合法 UTF-8: " + root);

    std::error_code ec;
    dir = fs::weakly_canonical(dir, ec);
    if (ec || !fs::is_directory(dir, ec))
        return make_error<bool>(Err::Storage, "工作目录不存在: " + root);

    const fs::path meta = dir / kSpriteDir;
    fs::create_directories(meta, ec);
    if (ec)
        return make_error<bool>(Err::Storage,
                                "无法创建" + std::string(kSpriteDir) + "目录: " + root);

    return attempt<bool>(
        [this, &dir, &meta]()
        {
            auto conn =
                std::make_unique<SQLite::Database>(encoding::path_to_utf8(meta / "index.db"),
                                                   SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);

            conn->exec("PRAGMA journal_mode=WAL");
            conn->exec("PRAGMA synchronous=NORMAL");
            conn->exec("PRAGMA busy_timeout=5000");
            conn->exec(kSchemaSql);

            m_impl->root_path = dir;
            m_impl->root = generic_utf8(dir);
            m_impl->conn = std::move(conn);
            return true;
        });
}

bool file_index::FileIndex::is_open() const
{
    return m_impl->conn != nullptr;
}

const std::string& file_index::FileIndex::root() const
{
    return m_impl->root;
}

Result<bool> file_index::FileIndex::scan()
{
    return attempt<bool>(
        [this]()
        {
            SQLite::Database& db = m_impl->db();

            // 库里已有的:rel_path -> 宽高,判增删和比尺寸都用它
            std::unordered_map<std::string, std::pair<int, int>> known;
            {
                SQLite::Statement q(db, "SELECT rel_path, width, height FROM files");
                while (q.executeStep())
                {
                    const int w = q.getColumn(1).getInt();
                    const int h = q.getColumn(2).getInt();
                    known.emplace(q.getColumn(0).getString(), std::pair<int, int>{w, h});
                }
            }

            // 磁盘上的:rel_path -> 宽高。read_size 失败的不算 png,不进这里
            std::unordered_map<std::string, std::pair<int, int>> disk;

            std::error_code ec;
            fs::recursive_directory_iterator it(
                m_impl->root_path, fs::directory_options::skip_permission_denied, ec);
            const fs::recursive_directory_iterator end;

            // 触顶或遍历中断时只看到一半磁盘,删除阶段必须跳过,
            // 否则没遍历到的记录会被当成"文件没了"连描述一起删
            bool truncated = false;

            while (it != end)
            {
                ec.clear();  // 上一个条目可能留了错误,别让它影响这一轮

                if (disk.size() >= kMaxFiles)
                {
                    logging::warn("[索引] 文件数超过上限 " + std::to_string(kMaxFiles)
                                  + ",本轮只同步前面这些");
                    truncated = true;
                    break;
                }

                const fs::directory_entry& de = *it;
                if (de.is_directory(ec))
                {
                    if (skip_dir(encoding::path_to_utf8(de.path().filename())))
                        it.disable_recursion_pending();
                }
                else if (de.is_regular_file(ec))
                {
                    const std::string name = encoding::path_to_utf8(de.path().filename());
                    if (!name.empty() && name[0] != '.' && image_format::is_png_path(name))
                    {
                        const std::string rel =
                            generic_utf8(de.path().lexically_relative(m_impl->root_path));
                        int w = 0;
                        int h = 0;
                        if (!rel.empty() && Image::read_size(generic_utf8(de.path()), w, h))
                            disk.emplace(rel, std::pair<int, int>{w, h});
                    }
                }

                it.increment(ec);
                if (ec)
                {
                    truncated = true;  // 遍历中途断了,同样没看全
                    break;
                }
            }

            SQLite::Transaction tr(db);

            // 库里没有的 INSERT,宽高对不上的 UPDATE
            for (const auto& kv : disk)
            {
                const auto hit = known.find(kv.first);
                if (hit != known.end() && hit->second == kv.second)
                    continue;  // 记录和磁盘一致

                if (hit == known.end())
                {
                    if (insert_row(db, kv.first, kv.second.first, kv.second.second).empty())
                        logging::warn("[索引] id 冲突,跳过: " + kv.first);
                }
                else
                {
                    SQLite::Statement upd(
                        db, "UPDATE files SET width = ?, height = ? WHERE rel_path = ?");
                    upd.bind(1, kv.second.first);
                    upd.bind(2, kv.second.second);
                    upd.bind(3, kv.first);
                    upd.exec();
                }
            }

            if (!truncated)
            {
                for (const auto& kv : known)
                {
                    if (disk.count(kv.first) != 0)
                        continue;

                    // 硬删除:文件没了,描述一起没
                    SQLite::Statement del(db, "DELETE FROM files WHERE rel_path = ?");
                    del.bind(1, kv.first);
                    del.exec();
                }
            }

            tr.commit();
            return true;
        });
}

Result<file_index::Slot> file_index::FileIndex::register_image(const std::string& name)
{
    // name 只是文件名。带分隔符会落到 generated_images_/ 外面,那"锁死在工作目录"就不成立了
    if (name.empty() || name.find_first_of("/\\") != std::string::npos)
        return make_error<Slot>(Err::ToolFailed, "name 必须是不带路径的文件名: " + name);

    const std::string file = image_format::is_png_path(name) ? name : name + ".png";

    return attempt<Slot>(
        [this, &file]()
        { return register_rel(m_impl->db(), m_impl->root, std::string(kOutputDir) + "/" + file); });
}

// 预览图不登记、不删,下次拆同一张图直接覆盖
std::string file_index::FileIndex::temp_preview_path(const std::string& id)
{
    return m_impl->root + "/" + kSpriteDir + "/" + kTempDir + "/" + id + ".png";
}

Result<file_index::FrameSetTarget>
file_index::FileIndex::prepare_frame_set(const std::string& source_id, int count)
{
    if (count < 1 || count > kMaxFrames)
    {
        return make_error<FrameSetTarget>(Err::ToolFailed,
                                          "帧数必须在 1-" + std::to_string(kMaxFrames)
                                              + " 之间,当前 " + std::to_string(count));
    }

    auto at = locate(source_id);
    if (!at)
        return make_error<FrameSetTarget>(at.err, at.detail);

    return attempt<FrameSetTarget>(
        [this, source_id, count]()
        {
            const std::string rel_dir = frame_set_rel_dir(source_id);

            FrameSetTarget out;
            out.abs_dir = m_impl->root + "/" + rel_dir;
            out.abs_paths.reserve(static_cast<std::size_t>(count));
            for (int i = 1; i <= count; ++i)
                out.abs_paths.push_back(m_impl->root + "/" + frame_rel_path(rel_dir, i));
            return out;
        });
}

Result<std::string>
file_index::FileIndex::register_frame_set(const std::string& source_id,
                                          int count,
                                          int canvas_w,
                                          int canvas_h,
                                          int rows,
                                          int cols,
                                          const std::vector<std::pair<int, int>>& offsets)
{
    auto at = locate(source_id);
    if (!at)
        return make_error<std::string>(at.err, at.detail);

    return attempt<std::string>(
        [this, count, canvas_w, canvas_h, rows, cols, &offsets, source_id]()
        {
            SQLite::Database& db = m_impl->db();
            const std::string rel_dir = frame_set_rel_dir(source_id);
            const std::string id = make_set_id(source_id);

            SQLite::Transaction tr(db);

            SQLite::Statement up(
                db,
                "INSERT INTO frame_sets (id, rel_dir, source_id, canvas_w, canvas_h, "
                "frame_count, rows, cols) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                "ON CONFLICT(rel_dir) DO UPDATE SET source_id = excluded.source_id, "
                "canvas_w = excluded.canvas_w, canvas_h = excluded.canvas_h, "
                "frame_count = excluded.frame_count, rows = excluded.rows, cols = excluded.cols");
            up.bind(1, id);
            up.bind(2, rel_dir);
            up.bind(3, source_id);
            up.bind(4, canvas_w);
            up.bind(5, canvas_h);
            up.bind(6, count);
            up.bind(7, rows);
            up.bind(8, cols);
            up.exec();

            replace_offsets(db, id, offsets);
            tr.commit();
            return id;
        });
}

Result<bool> file_index::FileIndex::update_size(const std::string& id)
{
    auto at = locate(id);
    if (!at)
        return make_error<bool>(at.err, at.detail);

    int w = 0;
    int h = 0;
    if (!Image::read_size(at.value.abs_path, w, h))
        return make_error<bool>(Err::ToolFailed, "读不到图片尺寸: " + at.value.rel_path);

    return attempt<bool>(
        [this, &id, w, h]()
        {
            SQLite::Statement upd(m_impl->db(),
                                  "UPDATE files SET width = ?, height = ? WHERE id = ?");
            upd.bind(1, w);
            upd.bind(2, h);
            upd.bind(3, id);
            upd.exec();
            return true;
        });
}

Result<file_index::FrameSet> file_index::FileIndex::load_frame_set(const std::string& id)
{
    try
    {
        SQLite::Database& db = m_impl->db();
        FrameSetInfo info;
        if (!query_frame_set_info(db, id, info))
            return make_error<FrameSet>(Err::ToolFailed, "找不到帧集索引 " + id);
        info.offsets = read_offsets(db, id);

        const auto stale = [&](const std::string& why) -> Result<FrameSet>
        {
            SQLite::Transaction tr(db);
            delete_frame_set_rows(db, id);
            tr.commit();
            std::string detail =
                "帧集文件发生变动(" + why + "),已将该索引删除。源图索引: " + info.source_id;
            return make_error<FrameSet>(Err::ToolFailed, detail);
        };

        const fs::path dir_path = encoding::to_path(m_impl->root + "/" + info.rel_dir);
        std::error_code ec;
        if (!fs::is_directory(dir_path, ec))
            return stale("帧目录不存在");

        std::vector<bool> seen(kMaxFrames + 1, false);
        fs::directory_iterator it(dir_path, ec);
        if (ec)
            return stale("无法遍历帧目录");

        const fs::directory_iterator end;
        while (it != end)
        {
            ec.clear();
            if (it->is_regular_file(ec))
            {
                const std::string name = encoding::path_to_utf8(it->path().filename());
                int idx = 0;
                if (parse_numbered_frame(name, idx))
                {
                    if (idx < 1 || idx > info.frame_count)
                        return stale("存在超出帧数的编号帧 " + name);
                    seen[idx] = true;
                }
            }
            it.increment(ec);
            if (ec)
                return stale("帧目录遍历中断");
        }

        for (int i = 1; i <= info.frame_count; ++i)
        {
            if (!seen[i])
                return stale("缺少 " + pad2(i) + ".png");
        }

        FrameSet out;
        out.info = info;
        const std::string abs_dir = m_impl->root + "/" + info.rel_dir;
        out.frames.reserve(static_cast<std::size_t>(info.frame_count));
        for (int i = 1; i <= info.frame_count; ++i)
        {
            const std::string path = abs_dir + "/" + pad2(i) + ".png";
            int w = 0;
            int h = 0;
            if (!Image::read_size(path, w, h))
                return stale(pad2(i) + ".png 无法读取");

            const int ox = info.offsets[static_cast<std::size_t>(i - 1)].first;
            const int oy = info.offsets[static_cast<std::size_t>(i - 1)].second;
            if (ox < 0 || oy < 0 || ox > info.canvas_w - w || oy > info.canvas_h - h)
                return stale(pad2(i) + ".png 尺寸与画布偏移不匹配");
            out.frames.push_back({path, w, h});
        }
        return make_value(std::move(out));
    }
    catch (const std::exception& e)
    {
        return make_error<FrameSet>(Err::Storage, e.what());
    }
}

Result<bool>
file_index::FileIndex::update_frame_set_offsets(const std::string& id,
                                                int canvas_w,
                                                int canvas_h,
                                                const std::vector<std::pair<int, int>>& offsets)
{
    return attempt<bool>(
        [this, &id, canvas_w, canvas_h, &offsets]()
        {
            SQLite::Database& db = m_impl->db();
            SQLite::Transaction tr(db);

            SQLite::Statement upd(db,
                                  "UPDATE frame_sets SET canvas_w = ?, canvas_h = ? WHERE id = ?");
            upd.bind(1, canvas_w);
            upd.bind(2, canvas_h);
            upd.bind(3, id);
            upd.exec();

            replace_offsets(db, id, offsets);
            tr.commit();
            return true;
        });
}

Result<file_index::Page> file_index::FileIndex::list(bool missing_only, int limit)
{
    return attempt<Page>(
        [this, missing_only, limit]()
        {
            SQLite::Database& db = m_impl->db();
            Page page;

            {
                SQLite::Statement q(db,
                                    "SELECT (SELECT COUNT(*) FROM files) + "
                                    "(SELECT COUNT(*) FROM frame_sets), "
                                    "(SELECT COUNT(*) FROM files WHERE description = '') + "
                                    "(SELECT COUNT(*) FROM frame_sets WHERE description = '')");
                q.executeStep();
                page.total = q.getColumn(0).getInt();
                page.missing = q.getColumn(1).getInt();
            }

            std::vector<Entry> items;

            {
                const char* const sql =
                    missing_only
                        ? "SELECT id, rel_path, width, height, description FROM files "
                          "WHERE description = '' LIMIT ?"
                        : "SELECT id, rel_path, width, height, description FROM files LIMIT ?";
                SQLite::Statement q(db, sql);
                q.bind(1, limit);
                while (q.executeStep())
                    items.push_back(read_file_entry(q));
            }

            {
                const char* const sql =
                    missing_only
                        ? "SELECT id, rel_dir, canvas_w, canvas_h, frame_count, rows, cols, "
                          "description FROM frame_sets WHERE description = '' LIMIT ?"
                        : "SELECT id, rel_dir, canvas_w, canvas_h, frame_count, rows, cols, "
                          "description FROM frame_sets LIMIT ?";
                SQLite::Statement q(db, sql);
                q.bind(1, limit);
                while (q.executeStep())
                    items.push_back(read_frame_set_entry(q));
            }

            if (static_cast<int>(items.size()) > limit)
                items.resize(static_cast<std::size_t>(limit));

            page.items = std::move(items);
            return page;
        });
}

Result<std::vector<file_index::Entry>>
file_index::FileIndex::find_many(const std::vector<std::string>& ids)
{
    return attempt<std::vector<Entry>>(
        [this, &ids]()
        {
            SQLite::Database& db = m_impl->db();
            std::vector<Entry> out;
            out.reserve(ids.size());

            for (const std::string& id : ids)
            {
                {
                    SQLite::Statement q(
                        db,
                        "SELECT id, rel_path, width, height, description FROM files "
                        "WHERE id = ?");
                    q.bind(1, id);
                    if (q.executeStep())
                    {
                        out.push_back(read_file_entry(q));
                        continue;
                    }
                }

                {
                    SQLite::Statement q(
                        db,
                        "SELECT id, rel_dir, canvas_w, canvas_h, frame_count, rows, cols, "
                        "description FROM frame_sets WHERE id = ?");
                    q.bind(1, id);
                    if (q.executeStep())
                    {
                        Entry e = read_frame_set_entry(q);
                        e.offsets = read_offsets(db, e.id);
                        out.push_back(std::move(e));
                    }
                }
            }
            return out;
        });
}

Result<int> file_index::FileIndex::set_descriptions(
    const std::vector<std::pair<std::string, std::string>>& items)
{
    return attempt<int>(
        [this, &items]()
        {
            SQLite::Database& db = m_impl->db();
            SQLite::Transaction tr(db);

            int n = 0;
            for (const auto& kv : items)
            {
                SQLite::Statement upd(db, "UPDATE files SET description = ? WHERE id = ?");
                upd.bind(1, kv.second);
                upd.bind(2, kv.first);
                int changed = upd.exec();
                if (changed == 0)
                {
                    SQLite::Statement upd_set(db,
                                              "UPDATE frame_sets SET description = ? WHERE id = ?");
                    upd_set.bind(1, kv.second);
                    upd_set.bind(2, kv.first);
                    changed = upd_set.exec();
                }
                n += changed;  // 返回受影响行数,id 不存在就是 0
            }

            tr.commit();
            return n;
        });
}

Result<file_index::Located> file_index::FileIndex::locate(const std::string& id)
{
    try
    {
        SQLite::Database& db = m_impl->db();
        SQLite::Statement q(db, "SELECT rel_path FROM files WHERE id = ?");
        q.bind(1, id);
        if (!q.executeStep())
        {
            SQLite::Statement s(db, "SELECT 1 FROM frame_sets WHERE id = ?");
            s.bind(1, id);
            if (s.executeStep())
            {
                return make_error<Located>(Err::ToolFailed, "这是帧集索引,不是普通图片: " + id);
            }
            return make_error<Located>(Err::ToolFailed, "找不到索引 " + id);
        }

        Located out;
        out.rel_path = q.getColumn(0).getString();
        out.abs_path = m_impl->root + "/" + out.rel_path;
        return make_value(out);
    }
    catch (const std::exception& e)
    {
        return make_error<Located>(Err::Storage, e.what());
    }
}

#include "index/file_index.hpp"

#include <SQLiteCpp/SQLiteCpp.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>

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
constexpr char kFrameDir[] = "sprite_anim_frames_";
constexpr char kTempDir[] = "temp_";

// 帧名补零到两位,所以最多 99 帧
constexpr int kMaxFrames = 99;

// 递归时跳过的目录:以 . 开头的全跳过(.spriteAgent / .git / .venv),外加几个构建目录
bool skip_dir(const std::string& name)
{
    if (name.empty() || name[0] == '.')
        return true;

    return name == "build" || name == "node_modules" || name == "venv" || name == "__pycache__"
           || name == "dist" || name == "out";
}

const char* const kSchemaSql = R"sql(
CREATE TABLE IF NOT EXISTS files (
    id          TEXT PRIMARY KEY,
    rel_path    TEXT NOT NULL UNIQUE,
    width       INTEGER NOT NULL,
    height      INTEGER NOT NULL,
    description TEXT NOT NULL DEFAULT ''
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

Result<std::vector<file_index::Slot>> file_index::FileIndex::register_frames(const std::string& id,
                                                                             int count)
{
    if (count < 1 || count > kMaxFrames)
    {
        return make_error<std::vector<Slot>>(Err::ToolFailed,
                                             "帧数必须在 1-" + std::to_string(kMaxFrames)
                                                 + " 之间,当前 " + std::to_string(count));
    }

    auto at = locate(id);
    if (!at)
        return make_error<std::vector<Slot>>(at.err, at.detail);

    const std::string stem = file_stem(at.value.rel_path);

    return attempt<std::vector<Slot>>(
        [this, &stem, count]()
        {
            SQLite::Database& db = m_impl->db();
            const std::string dir = std::string(kFrameDir) + "/" + stem;

            SQLite::Transaction tr(db);  // 几十条 INSERT 走一个事务

            std::vector<Slot> out;
            out.reserve(static_cast<std::size_t>(count));
            for (int i = 1; i <= count; ++i)
            {
                out.push_back(
                    register_rel(db, m_impl->root, dir + "/" + stem + "_" + pad2(i) + ".png"));
            }

            tr.commit();
            return out;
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

Result<file_index::Page> file_index::FileIndex::list(bool missing_only, int limit)
{
    return attempt<Page>(
        [this, missing_only, limit]()
        {
            SQLite::Database& db = m_impl->db();
            Page page;

            {
                SQLite::Statement q(db, "SELECT COUNT(*) FROM files");
                q.executeStep();
                page.total = q.getColumn(0).getInt();
            }
            {
                SQLite::Statement q(db, "SELECT COUNT(*) FROM files WHERE description = ''");
                q.executeStep();
                page.missing = q.getColumn(0).getInt();
            }

            const char* const sql =
                missing_only ? "SELECT id, rel_path, width, height, description FROM files "
                               "WHERE description = '' ORDER BY rel_path LIMIT ?"
                             : "SELECT id, rel_path, width, height, description FROM files "
                               "ORDER BY rel_path LIMIT ?";

            SQLite::Statement q(db, sql);
            q.bind(1, limit);
            while (q.executeStep())
            {
                Entry e;
                e.id = q.getColumn(0).getString();
                e.rel_path = q.getColumn(1).getString();
                e.width = q.getColumn(2).getInt();
                e.height = q.getColumn(3).getInt();
                e.description = q.getColumn(4).getString();
                page.items.push_back(std::move(e));
            }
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
                SQLite::Statement q(db,
                                    "SELECT id, rel_path, width, height, description FROM files "
                                    "WHERE id = ?");
                q.bind(1, id);
                if (!q.executeStep())
                    continue;  // 查不到的跳过,返回条数可能少于 ids

                Entry e;
                e.id = q.getColumn(0).getString();
                e.rel_path = q.getColumn(1).getString();
                e.width = q.getColumn(2).getInt();
                e.height = q.getColumn(3).getInt();
                e.description = q.getColumn(4).getString();
                out.push_back(std::move(e));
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
                n += upd.exec();  // 返回受影响行数,id 不存在就是 0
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
            return make_error<Located>(Err::ToolFailed, "找不到索引 " + id);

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

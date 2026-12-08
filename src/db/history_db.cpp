#include "db/history_db.hpp"

#include <SQLiteCpp/SQLiteCpp.h>

#include <ctime>
#include <stdexcept>
#include <string>
#include <utility>

#include "message/codec.hpp"

namespace
{

constexpr int kBusyTimeoutMs = 5000;

// 4MB 的上下文一轮就写满默认的 1000 页,把 checkpoint 摊到几轮一次
constexpr int kWalAutocheckpoint = 4000;

// 页大小只对新建的库生效;已有库的页大小写在文件头里,改不了
constexpr int kPageSize = 4096;

// 每次 open 都跑一遍,IF NOT EXISTS 让重复打开同一个库无害
const char* const kSchemaSql = R"sql(
CREATE TABLE IF NOT EXISTS sessions (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    title      TEXT    NOT NULL DEFAULT '',
    workspace  TEXT    NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE IF NOT EXISTS turns (
    id         INTEGER PRIMARY KEY,
    session_id INTEGER NOT NULL REFERENCES sessions(id) ON DELETE CASCADE,
    question   TEXT    NOT NULL,
    answer     TEXT    NOT NULL,
    created_at INTEGER NOT NULL
) STRICT;

CREATE INDEX IF NOT EXISTS idx_turns_session ON turns(session_id, id);

CREATE TABLE IF NOT EXISTS session_context (
    session_id    INTEGER PRIMARY KEY REFERENCES sessions(id) ON DELETE CASCADE,
    messages_json TEXT    NOT NULL,
    usage         INTEGER NOT NULL DEFAULT 0,
    updated_at    INTEGER NOT NULL
) STRICT;
)sql";

std::int64_t now()
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

// SQLiteCpp 全程抛异常,这里是唯一把异常翻成 Result 的地方。
// 库外只认 Result,不认 SQLite::Exception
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

struct db::HistoryDb::Impl
{
    std::unique_ptr<SQLite::Database> conn;

    SQLite::Database& handle() const
    {
        if (!conn)
            throw std::runtime_error("数据库未打开");
        return *conn;
    }
};

db::HistoryDb::HistoryDb() : m_impl(std::make_unique<Impl>())
{
}

db::HistoryDb::~HistoryDb() = default;

Result<bool> db::HistoryDb::open(const std::string& path)
{
    return attempt<bool>(
        [&]
        {
            close();

            auto conn = std::make_unique<SQLite::Database>(
                path, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE, kBusyTimeoutMs);

            SQLite::Database& d = *conn;
            d.exec("PRAGMA page_size = " + std::to_string(kPageSize));
            d.exec("PRAGMA journal_mode = WAL");

            // 连接级设置,每次开库都要重来
            d.exec("PRAGMA synchronous = NORMAL");
            d.exec("PRAGMA foreign_keys = ON");
            d.exec("PRAGMA wal_autocheckpoint = " + std::to_string(kWalAutocheckpoint));

            d.exec(kSchemaSql);

            m_impl->conn = std::move(conn);
            return true;
        });
}

bool db::HistoryDb::is_open() const
{
    return m_impl->conn != nullptr;
}

void db::HistoryDb::close()
{
    m_impl->conn.reset();
}

Result<std::vector<db::SessionInfo>> db::HistoryDb::list_sessions(int limit)
{
    return attempt<std::vector<SessionInfo>>(
        [&]
        {
            SQLite::Statement q(m_impl->handle(),
                                "SELECT id, title, created_at, updated_at FROM sessions"
                                " ORDER BY updated_at DESC LIMIT ?");
            q.bind(1, limit);

            std::vector<SessionInfo> out;
            while (q.executeStep())
            {
                SessionInfo s;
                s.id = q.getColumn(0).getInt64();
                s.title = q.getColumn(1).getString();
                s.created_at = q.getColumn(2).getInt64();
                s.updated_at = q.getColumn(3).getInt64();
                out.push_back(std::move(s));
            }
            return out;
        });
}

Result<bool> db::HistoryDb::set_title(std::int64_t session_id, const std::string& title)
{
    return attempt<bool>(
        [&]
        {
            // 不动 updated_at:改标题不该把会话顶到列表最前面,
            // 那个字段的含义是"最后一次对话时间"
            SQLite::Statement up(m_impl->handle(), "UPDATE sessions SET title = ? WHERE id = ?");
            up.bind(1, title);
            up.bind(2, session_id);

            if (up.exec() == 0)
                throw std::runtime_error("会话不存在: " + std::to_string(session_id));
            return true;
        });
}

Result<bool> db::HistoryDb::remove_session(std::int64_t session_id)
{
    return attempt<bool>(
        [&]
        {
            // turns 和 session_context 靠 ON DELETE CASCADE 带走,
            // 依赖 open 时打开的 foreign_keys
            SQLite::Statement del(m_impl->handle(), "DELETE FROM sessions WHERE id = ?");
            del.bind(1, session_id);
            return del.exec() > 0;  // false = 没有这个 id
        });
}

Result<std::int64_t> db::HistoryDb::commit_turn(std::int64_t session_id,
                                                const std::string& question,
                                                const std::string& answer,
                                                const std::vector<msg::Message>& context,
                                                int usage,
                                                const std::string& workspace)
{
    return attempt<std::int64_t>(
        [&]() -> std::int64_t
        {
            SQLite::Database& d = m_impl->handle();

            const std::string blob = msg::messages_to_json(context, /*skip_system=*/true).dump();

            // IMMEDIATE:一开始就拿写锁,避免后面升级锁时撞上 BUSY
            SQLite::Transaction txn(d, SQLite::TransactionBehavior::IMMEDIATE);

            const std::int64_t ts = now();

            if (session_id == 0)
            {
                SQLite::Statement ins_session(
                    d, "INSERT INTO sessions(created_at, updated_at, workspace) VALUES(?, ?, ?)");
                ins_session.bind(1, ts);
                ins_session.bind(2, ts);
                ins_session.bind(3, workspace);
                ins_session.exec();
                session_id = d.getLastInsertRowid();
            }

            SQLite::Statement ins_turn(
                d,
                "INSERT INTO turns(session_id, question, answer, created_at) VALUES(?, ?, ?, ?)");
            ins_turn.bind(1, session_id);
            ins_turn.bind(2, question);
            ins_turn.bind(3, answer);
            ins_turn.bind(4, ts);
            ins_turn.exec();

            SQLite::Statement up_ctx(
                d,
                "INSERT INTO session_context(session_id, messages_json, usage, updated_at)"
                " VALUES(?, ?, ?, ?)"
                " ON CONFLICT(session_id) DO UPDATE SET"
                " messages_json = excluded.messages_json,"
                " usage         = excluded.usage,"
                " updated_at    = excluded.updated_at");
            up_ctx.bind(1, session_id);
            up_ctx.bind(2, blob);
            up_ctx.bind(3, usage);
            up_ctx.bind(4, ts);
            up_ctx.exec();

            SQLite::Statement up_session(
                d, "UPDATE sessions SET updated_at = ?, workspace = ? WHERE id = ?");
            up_session.bind(1, ts);
            up_session.bind(2, workspace);
            up_session.bind(3, session_id);
            up_session.exec();

            txn.commit();
            return session_id;
        });
}

Result<std::vector<db::Turn>> db::HistoryDb::load_turns(std::int64_t session_id)
{
    return attempt<std::vector<Turn>>(
        [&]
        {
            SQLite::Statement q(
                m_impl->handle(),
                "SELECT question, answer, created_at FROM turns WHERE session_id = ? ORDER BY id");
            q.bind(1, session_id);

            std::vector<Turn> out;
            while (q.executeStep())
            {
                Turn t;
                t.question = q.getColumn(0).getString();
                t.answer = q.getColumn(1).getString();
                t.created_at = q.getColumn(2).getInt64();
                out.push_back(std::move(t));
            }
            return out;
        });
}

Result<db::ContextRecord> db::HistoryDb::load_context(std::int64_t session_id)
{
    return attempt<ContextRecord>(
        [&]
        {
            // 从 sessions 出发:会话存在但还没写过上下文时,workspace 也要能拿到
            SQLite::Statement q(m_impl->handle(),
                                "SELECT s.workspace, c.messages_json, c.usage FROM sessions s"
                                " LEFT JOIN session_context c ON c.session_id = s.id"
                                " WHERE s.id = ?");
            q.bind(1, session_id);

            ContextRecord rec;
            if (!q.executeStep())
                return rec;  // 没有这个会话

            rec.workspace = q.getColumn(0).getString();

            if (q.getColumn(1).isNull())
                return rec;  // 会话在,但还没写过上下文

            rec.usage = q.getColumn(2).getInt();

            const auto arr = nlohmann::json::parse(q.getColumn(1).getString(), nullptr, false);
            if (arr.is_discarded())
                throw std::runtime_error("上下文不是合法 JSON");

            auto msgs = msg::messages_from_json(arr);
            if (!msgs)
                throw std::runtime_error("上下文里有无法解析的消息,拒绝带着残缺上下文恢复");

            rec.messages = std::move(*msgs);
            return rec;
        });
}

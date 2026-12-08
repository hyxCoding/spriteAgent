#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "common/result.hpp"
#include "message/msg_base.hpp"

// 会话与模型上下文的持久化。SQLite 的细节全封在 .cpp 里,
// 这个头文件不出现 SQLiteCpp,用到完整类型的地方自己去 include。
//
// 两样东西分开存:
//   turns           —— 一轮问答,给人看
//   session_context —— 当前模型上下文,整体一份,给模型用
namespace db
{

// 会话列表的一行
struct SessionInfo
{
    std::int64_t id = 0;
    std::string title;  // 由调用方写入,可以是空串
    std::int64_t created_at = 0;
    std::int64_t updated_at = 0;
};

// 一轮问答
struct Turn
{
    std::string question;
    std::string answer;
    std::int64_t created_at = 0;
};

// 一个会话的上下文,连同它的 token 用量
struct ContextRecord
{
    std::vector<msg::Message> messages;
    int usage = 0;          // 上次请求的 input tokens,用来判断该不该压缩
    std::string workspace;  // 会话绑定的工作目录,空 = 没设过
};

class HistoryDb
{
   public:
    HistoryDb();
    ~HistoryDb();

    HistoryDb(const HistoryDb&) = delete;
    HistoryDb& operator=(const HistoryDb&) = delete;
    HistoryDb(HistoryDb&&) = delete;
    HistoryDb& operator=(HistoryDb&&) = delete;

    // 打开(不存在则创建)并建表。path 是 UTF-8,sqlite3 认的就是 UTF-8。
    // 失败时对象保持未打开状态,可以再用别的路径重试
    Result<bool> open(const std::string& path);

    bool is_open() const;
    void close();

    // ---------- 会话 ----------

    // 按 updated_at 倒序
    Result<std::vector<SessionInfo>> list_sessions(int limit = 50);

    // 改标题。不动 updated_at,改标题不该把会话顶到列表最前面
    Result<bool> set_title(std::int64_t session_id, const std::string& title);

    // 返回是否真的删掉了一行。turns 和上下文靠外键级联带走
    Result<bool> remove_session(std::int64_t session_id);

    // ---------- 一轮 ----------

    // QA 与上下文在同一个事务里写,失败就整体不落库。
    // session_id 传 0 表示还没有会话:先建再写,返回真正的 id;
    // 事务回滚时连会话行一起回滚,不会留下空壳会话。
    // workspace 每次跟着刷新,会话中途 /cd 换过目录也能记住
    Result<std::int64_t> commit_turn(std::int64_t session_id,
                                     const std::string& question,
                                     const std::string& answer,
                                     const std::vector<msg::Message>& context,
                                     int usage,
                                     const std::string& workspace);

    Result<std::vector<Turn>> load_turns(std::int64_t session_id);

    // 严格:任何一条消息解析失败都整体失败,不返回残缺上下文。
    // 会话不存在或还没写过上下文时返回空记录,workspace 照样带出来
    Result<ContextRecord> load_context(std::int64_t session_id);

   private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace db

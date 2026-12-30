#include "backend.hpp"

#include <QWidget>
#include <exception>
#include <utility>
#include <vector>

#include "agent.hpp"
#include "common/encoding.hpp"
#include "common/str_util.hpp"
#include "config/config.hpp"
#include "mcp/mcp_registry.hpp"
#include "message/message.hpp"
#include "prompts.hpp"
#include "tools/tool_context.hpp"

namespace gui {
namespace {

QString toQ(const std::string& s) {
    return QString::fromStdString(s);
}

} // namespace

// ---------------- Backend（主线程侧） ----------------

Backend::Backend(QWidget* ui, AskBridge ask, QObject* parent)
    : QObject(parent), thread_(new QThread(this)) {
    qRegisterMetaType<QVector<SessionItem>>();
    qRegisterMetaType<QVector<ModelEntry>>();
    qRegisterMetaType<QVector<McpEntry>>();

    worker_ = new BackendWorker(ui, std::move(ask), &agent_);
    worker_->moveToThread(thread_);
    connect(thread_, &QThread::finished, worker_, &QObject::deleteLater);

    thread_->start();
}

Backend::~Backend() {
    // 先置取消标志再等线程：run 循环和工具入口会在下一处检查点退出。
    if (Agent* agent = agent_.load())
        agent->stop();

    if (thread_ && thread_->isRunning()) {
        thread_->quit();
        if (!thread_->wait(3000)) {
            // 网络请求可能卡在 curl 里；退出时不能让窗口永远关不掉。
            thread_->terminate();
            thread_->wait();
        }
    }
}

void Backend::start() {
    post(&BackendWorker::start);
}

void Backend::send(const QString& text) {
    post(&BackendWorker::send, text);
}

void Backend::cancel() {
    if (Agent* agent = agent_.load())
        agent->stop();
}

void Backend::newSession() {
    post(&BackendWorker::newSession);
}

void Backend::openSession(qint64 id) {
    post(&BackendWorker::openSession, id);
}

void Backend::renameSession(qint64 id, const QString& title) {
    post(&BackendWorker::renameSession, id, title);
}

void Backend::deleteSession(qint64 id) {
    post(&BackendWorker::deleteSession, id);
}

void Backend::switchModel(int index) {
    post(&BackendWorker::switchModel, index);
}

void Backend::setWorkspace(const QString& path) {
    post(&BackendWorker::setWorkspace, path);
}

void Backend::setServerEnabled(const QString& name, bool enabled) {
    post(&BackendWorker::setServerEnabled, name, enabled);
}

// ---------------- BackendWorker（工作线程侧） ----------------

BackendWorker::BackendWorker(QWidget* ui,
                             Backend::AskBridge ask,
                             std::atomic<Agent*>* agentSlot,
                             QObject* parent)
    : QObject(parent), ui_(ui), ask_(std::move(ask)), agentSlot_(agentSlot) {}

BackendWorker::~BackendWorker() {
    if (agentSlot_)
        agentSlot_->store(nullptr);
}

void BackendWorker::start() {
    config::ConfigReport report;
    config::AppConfig cfg;
    try {
        cfg = config::load_config(config::ConfigPaths{}, report);
    } catch (const std::exception& e) {
        emit errorOccurred(QString("配置解析失败: %1").arg(QString::fromUtf8(e.what())));
        emitModels();
        return;
    } catch (...) {
        emit errorOccurred(QString("配置解析失败"));
        emitModels();
        return;
    }

    for (const std::string& warning : report.warnings)
        emit errorOccurred(QString("配置: %1").arg(toQ(warning)));

    if (!report.ok) {
        emit errorOccurred(QString("配置错误: %1").arg(toQ(report.error)));
        emitModels();
        return;
    }

    agent_ = std::make_unique<Agent>();
    if (agentSlot_)
        agentSlot_->store(agent_.get());

    config::apply(cfg, *agent_, mcp::McpRegistry::instance());
    currentModel_ = cfg.chat;
    Agent::set_system_prompt(gui::prompts::kSystem);

    agent_->set_ask_handler([this](const AskRequest& request) {
        return askOnUi(request).toStdString();
    });
    agent_->set_summary_handler([this](const std::string& body) {
        emit summaryShown(toQ(body));
    });
    agent_->set_reasoning([this] { emit reasoningStarted(); });
    std::function<void()> onCompacting = [this] { emit compactingStarted(); };
    agent_->set_compacting(onCompacting);
    std::function<void()> onExecuting = [this] { emit executingStarted(); };
    agent_->set_executing(onExecuting);

    serverUrls_.clear();
    for (const auto& server : cfg.servers)
        serverUrls_[server.name] = server.url;

    auto opened = history_.open("agent.db");
    dbOpen_ = static_cast<bool>(opened);
    if (!dbOpen_)
        emit errorOccurred(QString("会话库打开失败，本次不落库: %1").arg(toQ(opened.detail)));

    emitSessions();
    emitModels();
    emitServers();

    mcp::McpRegistry& registry = mcp::McpRegistry::instance();
    const auto servers = registry.list();
    bool hasServers = false;
    for (const auto& info : servers)
        hasServers = hasServers || info.enabled;

    if (hasServers) {
        emit statusChanged(QString("正在加载 MCP"), true);
        for (const auto& info : servers) {
            if (info.enabled)
                registry.load(info.name);
        }
        emitServers();
    }

    emit statusChanged(QString("就绪"), false);
}

void BackendWorker::send(const QString& text) {
    if (!agent_ || agent_->client_count() == 0) {
        emit turnFinished(QString(), QString("没有可用的模型配置"));
        return;
    }

    const std::string input = text.toStdString();
    std::vector<msg::Message> before = agent_->context();
    std::string reply;
    QString error;

    try {
        reply = agent_->run(input);
    } catch (const std::exception& e) {
        error = QString("本轮异常: %1").arg(QString::fromUtf8(e.what()));
    } catch (...) {
        error = QString("本轮异常");
    }

    if (!error.isEmpty()) {
        agent_->set_context(std::move(before));
        emit usageChanged(agent_->usage());
        emit turnFinished(QString(), error);
        return;
    }

    // 失败要整轮回滚：压缩会改变上下文长度，所以用整份快照而不是记 size。
    if (!agent_->last_turn_ok()) {
        agent_->set_context(std::move(before));
        emit usageChanged(agent_->usage());
        const QString reason = toQ(reply);
        emit turnFinished(QString(), reason.isEmpty() ? QString("本轮未完成") : reason);
        return;
    }

    emit usageChanged(agent_->usage());

    if (dbOpen_) {
        const bool fresh = (current_ == 0);
        auto committed = history_.commit_turn(current_, input, reply, agent_->context(),
                                              agent_->usage(), agent_->workspace());
        if (!committed) {
            emit errorOccurred(QString("本轮未写入会话库: %1").arg(toQ(committed.detail)));
        } else {
            current_ = committed.value;
            if (fresh) {
                const QString title = toQ(encoding::clip_utf8(input, 20));
                (void)history_.set_title(current_, title.toStdString());
                emit sessionCreated(current_);
            }
            emitSessions();
        }
    }

    emit turnFinished(toQ(reply), QString());
}

void BackendWorker::resetToEmpty() {
    if (agent_) {
        agent_->set_context(std::vector<msg::Message>{});
        agent_->set_usage(0);
        agent_->reset_workspace();
    }
    current_ = 0;
}

void BackendWorker::newSession() {
    resetToEmpty();
}

void BackendWorker::openSession(qint64 id) {
    if (!agent_) {
        emit sessionCleared(id);
        return;
    }

    if (!dbOpen_) {
        resetToEmpty();
        emit sessionCleared(id);
        emit errorOccurred(QString("会话库未打开，无法恢复会话"));
        return;
    }

    auto turns = history_.load_turns(id);
    auto context = history_.load_context(id);
    if (!turns || !context) {
        resetToEmpty();
        emit sessionCleared(id);
        emit errorOccurred(QString("读取会话 %1 失败: %2")
                               .arg(id)
                               .arg(toQ(turns ? context.detail : turns.detail)));
        return;
    }

    // 会话行只在 commit_turn 里建；QA 和上下文都空就是没有这个会话。
    if (turns.value.empty() && context.value.messages.empty()) {
        resetToEmpty();
        emit sessionCleared(id);
        emit errorOccurred(QString("没有 id 为 %1 的会话").arg(id));
        return;
    }

    const int usage = context.value.usage;
    const std::string workspace = context.value.workspace;

    agent_->set_context(std::move(context.value.messages));
    agent_->set_usage(usage);
    current_ = id;

    // 工作目录跟着会话走；目录被删掉只警告，不挡上下文恢复。
    if (!workspace.empty()) {
        if (auto r = agent_->set_workspace(workspace); !r)
            emit errorOccurred(QString("工作目录 %1 打不开: %2").arg(toQ(workspace), toQ(r.detail)));
    } else {
        agent_->reset_workspace();
    }

    QStringList questions;
    QStringList answers;
    for (const auto& turn : turns.value) {
        questions.append(toQ(turn.question));
        answers.append(toQ(turn.answer));
    }

    emit sessionOpened(id, questions, answers, toQ(agent_->workspace()), agent_->usage());
}

void BackendWorker::renameSession(qint64 id, const QString& title) {
    if (!dbOpen_)
        return;

    auto renamed = history_.set_title(id, title.toStdString());
    if (!renamed)
        emit errorOccurred(QString("重命名失败: %1").arg(toQ(renamed.detail)));
    else
        emitSessions();
}

void BackendWorker::deleteSession(qint64 id) {
    if (!dbOpen_) {
        emit errorOccurred(QString("会话库未打开，无法删除会话"));
        return;
    }

    auto removed = history_.remove_session(id);
    if (!removed) {
        emit errorOccurred(QString("删除会话失败: %1").arg(toQ(removed.detail)));
        return;
    }
    if (!removed.value) {
        emit errorOccurred(QString("没有 id 为 %1 的会话").arg(id));
        return;
    }

    if (agent_ && current_ == id) {
        agent_->set_context(std::vector<msg::Message>{});
        agent_->set_usage(0);
        current_ = 0;
    }
    emitSessions();
}

void BackendWorker::switchModel(int index) {
    if (!agent_ || !agent_->switch_client(index))
        return;

    currentModel_ = index;
    const LLMConfig& cfg = agent_->current_client().config;
    emit syncModelInfo(currentModel_, toQ(str::after_last_slash(cfg.model)), agent_->usage(),
                       cfg.context);
}

void BackendWorker::setWorkspace(const QString& path) {
    if (!agent_)
        return;

    auto applied = agent_->set_workspace(path.toStdString());
    if (!applied)
        emit errorOccurred(QString("工作目录切换失败: %1").arg(toQ(applied.detail)));
    emit workspaceChanged(toQ(agent_->workspace()));
}

void BackendWorker::setServerEnabled(const QString& name, bool enabled) {
    mcp::McpRegistry& registry = mcp::McpRegistry::instance();
    if (enabled) {
        (void)registry.enable(name.toStdString());
        // 启动时停用的 server 没有连接过，这里补一次加载；在工作线程里做，不挡界面。
        emit statusChanged(QString("正在加载 %1").arg(name), true);
        (void)registry.load(name.toStdString());
        emit statusChanged(QString("就绪"), false);
    } else {
        (void)registry.disable(name.toStdString());
    }
    emitServers();
}

QString BackendWorker::askOnUi(const AskRequest& request) {
    if (!ui_ || !ask_)
        return QString();

    const QString question = toQ(request.question);
    QStringList options;
    options.reserve(static_cast<int>(request.options.size()));
    for (const auto& option : request.options)
        options.append(toQ(option));

    QString answer;
    QMetaObject::invokeMethod(
        ui_,
        [this, question, options, &answer] {
            answer = ask_(question, options);
        },
        Qt::BlockingQueuedConnection);
    return answer;
}

void BackendWorker::emitSessions() {
    QVector<SessionItem> sessions;

    if (dbOpen_) {
        auto listed = history_.list_sessions();
        if (!listed) {
            emit errorOccurred(QString("读取会话列表失败: %1").arg(toQ(listed.detail)));
        } else {
            sessions.reserve(static_cast<int>(listed.value.size()));
            for (const auto& info : listed.value) {
                SessionItem item;
                item.id = static_cast<qint64>(info.id);
                item.title = info.title.empty() ? QString("(未命名)") : toQ(info.title);
                item.updatedAt = static_cast<qint64>(info.updated_at);
                sessions.append(item);
            }
        }
    }

    emit sessionsLoaded(sessions);
}

void BackendWorker::emitModels() {
    QVector<ModelEntry> models;
    const int count = agent_ ? agent_->client_count() : 0;

    for (int i = 0; i < count; ++i) {
        const LLMConfig& cfg = agent_->clients()[static_cast<std::size_t>(i)].config;
        ModelEntry entry;
        entry.name = toQ(str::after_last_slash(cfg.model));
        entry.detail = toQ(cfg.base_url);
        entry.contextLength = cfg.context;
        models.append(entry);
    }

    emit modelsLoaded(models, count > 0 ? currentModel_ : -1);
}

void BackendWorker::emitServers() {
    QVector<McpEntry> servers;
    for (const auto& info : mcp::McpRegistry::instance().list()) {
        McpEntry entry;
        entry.name = toQ(info.name);
        entry.enabled = info.enabled;

        const auto found = serverUrls_.find(info.name);
        entry.endpoint = found != serverUrls_.end() ? toQ(found->second) : QString();

        switch (info.state) {
        case mcp::ConnState::Ready:
            entry.status = QString("已连接 · %1 个工具").arg(static_cast<qulonglong>(info.tools));
            entry.tone = QStringLiteral("ok");
            break;
        case mcp::ConnState::Connecting:
            entry.status = QString("连接中");
            entry.tone = QStringLiteral("accent");
            break;
        case mcp::ConnState::Failed:
            entry.status = QString("失败");
            entry.tone = QStringLiteral("fail");
            if (!info.error.empty())
                entry.endpoint = toQ(info.error);
            break;
        default:
            entry.status = QString("未连接");
            entry.tone = QStringLiteral("muted");
            break;
        }

        servers.append(entry);
    }
    emit serversLoaded(servers);
}

} // namespace gui

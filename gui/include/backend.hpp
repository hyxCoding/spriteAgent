#pragma once

// 后端桥：Agent、会话库、MCP 全部跑在单独的工作线程里，界面只收发信号。
// 主线程不做网络 / SQLite / MCP；唯一反向等待是 ask_user：工作线程把问题
// BlockingQueued 到主线程的选项面板，用户作答后再继续这一轮。

#include "db/history_db.hpp"
#include "drawer.hpp"
#include "model_panel.hpp"
#include "session_sidebar.hpp"

#include <QMetaObject>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QThread>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

class Agent;
class QWidget;
struct AskRequest;

namespace gui {

class BackendWorker;

class Backend : public QObject {
    Q_OBJECT
public:
    // 在主线程弹选择题，返回用户的选择；空串 = 取消 / 没答。
    using AskBridge =
        std::function<QString(const QString& question, const QStringList& options)>;

    Backend(QWidget* ui, AskBridge ask, QObject* parent = nullptr);
    ~Backend() override;

    void start();
    void send(const QString& text);
    void cancel();
    void newSession();
    void openSession(qint64 id);
    void renameSession(qint64 id, const QString& title);
    void deleteSession(qint64 id);
    void switchModel(int index);
    void setWorkspace(const QString& path);
    void setServerEnabled(const QString& name, bool enabled);

    BackendWorker* worker() const { return worker_; }

private:
    template <typename Fn, typename... Args>
    void post(Fn fn, Args... args) {
        if (!worker_ || !thread_ || !thread_->isRunning()) return;
        BackendWorker* worker = worker_;
        QMetaObject::invokeMethod(
            worker, [worker, fn, args...] { (worker->*fn)(args...); }, Qt::QueuedConnection);
    }

    // 工作线程启动后才赋值；stop() 可以跨线程直接置位 Agent 的取消标志。
    std::atomic<Agent*> agent_{nullptr};
    QThread* thread_ = nullptr;
    BackendWorker* worker_ = nullptr;
};

// 工作线程里的实现。声明放在头里只是为了让 moc 生成信号。
class BackendWorker : public QObject {
    Q_OBJECT
public:
    BackendWorker(QWidget* ui,
                  Backend::AskBridge ask,
                  std::atomic<Agent*>* agentSlot,
                  QObject* parent = nullptr);
    ~BackendWorker() override;

    void start();
    void send(const QString& text);
    void newSession();
    void openSession(qint64 id);
    void renameSession(qint64 id, const QString& title);
    void deleteSession(qint64 id);
    void switchModel(int index);
    void setWorkspace(const QString& path);
    void setServerEnabled(const QString& name, bool enabled);

signals:
    void statusChanged(const QString& text, bool accent);
    void errorOccurred(const QString& text);
    void modelsLoaded(const QVector<ModelEntry>& models, int selectedIndex);
    void usageChanged(int used);
    void workspaceChanged(const QString& path);
    void sessionsLoaded(const QVector<SessionItem>& sessions);
    // 首轮提交成功后，后端当前会话换成了这个新 id。
    void sessionCreated(qint64 id);
    void sessionOpened(qint64 id,
                       const QStringList& questions,
                       const QStringList& answers,
                       const QString& workspace,
                       int usage);
    void sessionCleared(qint64 id);
    void turnFinished(const QString& reply, const QString& error);
    void compactingStarted();
    void reasoningStarted();
    void executingStarted();
    void summaryShown(const QString& body);
    void serversLoaded(const QVector<McpEntry>& servers);
    void syncModelInfo(int index, const QString& name, int used, int limit);

private:
    QString askOnUi(const AskRequest& request);
    void resetToEmpty();
    void emitSessions();
    void emitModels();
    void emitServers();

    QWidget* ui_ = nullptr;
    Backend::AskBridge ask_;
    std::atomic<Agent*>* agentSlot_ = nullptr;
    std::unique_ptr<Agent> agent_;
    db::HistoryDb history_;
    bool dbOpen_ = false;
    std::int64_t current_ = 0; // 0 = 还没有落库的会话
    int currentModel_ = 0;
    std::map<std::string, std::string> serverUrls_;
};

} // namespace gui

Q_DECLARE_METATYPE(gui::SessionItem)
Q_DECLARE_METATYPE(gui::ModelEntry)
Q_DECLARE_METATYPE(gui::McpEntry)

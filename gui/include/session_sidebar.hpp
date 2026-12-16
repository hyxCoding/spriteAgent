#pragma once

// 会话侧边栏：品牌头 + 按「今天 / 昨天 / 更早」分组的会话列表 + 后端标识。
// 行内 hover 才浮出改名/删除，列表本来就不该看起来全是图标。

#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

namespace gui {

class SessionList;

struct SessionItem {
    qint64 id = 0;
    QString title;
    qint64 updatedAt = 0; // Unix 秒，按它分组与排序
};

class SessionSidebar : public QWidget {
    Q_OBJECT
public:
    explicit SessionSidebar(QWidget* parent = nullptr);

    void setSessions(const QVector<SessionItem>& sessions, qint64 currentId);
    void setCurrent(qint64 id);
    void setTitle(qint64 id, const QString& title);

signals:
    void picked(qint64 id);
    void newRequested();
    void renamed(qint64 id, const QString& title);
    void deleted(qint64 id);

private:
    qint64 currentId_ = 0;
    SessionList* list_ = nullptr;
    QPointer<QWidget> confirm_;
};

} // namespace gui

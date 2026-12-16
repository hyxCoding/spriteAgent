#pragma once

// 右侧 MCP 抽屉：只负责显示服务器列表；开关通过 serverToggled 交给后端执行。

#include <QFrame>
#include <QString>
#include <QVector>

class QVBoxLayout;

namespace gui {

struct McpEntry {
    QString name;
    QString endpoint;
    QString status;
    QString tone = QStringLiteral("muted"); // muted / accent / ok / fail
    bool enabled = true;
};

class ServerRow;

class Drawer : public QFrame {
    Q_OBJECT
public:
    explicit Drawer(QWidget* parent = nullptr);

    void setServers(const QVector<McpEntry>& servers);

signals:
    void closeRequested();
    void serverToggled(const QString& name, bool enabled);

private:
    QWidget* buildHead();
    void renderServers();
    bool sameRows(const QVector<McpEntry>& servers) const;

    QVBoxLayout* serverList_ = nullptr;
    QVector<ServerRow*> serverRows_;
    QVector<McpEntry> servers_;
};

} // namespace gui

#include "drawer.hpp"

#include "common.hpp"
#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <functional>

namespace gui {
namespace {

constexpr int kDrawerWidth = 384;
constexpr int kServerRowHeight = 64;

QWidget* scrollPage(QWidget* parent, QVBoxLayout** contentLayout) {
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->setAlignment(Qt::AlignTop);
    scroll->setWidget(content);
    // setWidget 会把内容控件重新设成 autoFillBackground(true)，顺序不能反。
    content->setAutoFillBackground(false);
    *contentLayout = layout;
    return scroll;
}

// 整列清空：控件销毁，伸缩占位也一并摘掉，避免每渲染一次多留一个空档。
void clearLayout(QVBoxLayout* layout) {
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

} // namespace

// 一行 MCP 服务：名字和状态同一行，端点在下。状态文案变长只影响这一行。
class ServerRow : public QFrame {
public:
    ServerRow(const McpEntry& entry, QWidget* parent) : QFrame(parent), entry_(entry) {
        setObjectName(QStringLiteral("drawerRow"));
        setAttribute(Qt::WA_StyledBackground, true);
        setFixedHeight(kServerRowHeight);

        auto* line = new QHBoxLayout(this);
        line->setContentsMargins(10, 0, 8, 0);
        line->setSpacing(style::GAP_MD);

        auto* glyph = new QLabel(this);
        glyph->setFixedSize(16, 16);
        glyph->setPixmap(iconPixmap(Icon::Globe, resolveColor(style::TEXT_MUTED), 16));
        line->addWidget(glyph);

        auto* texts = new QVBoxLayout;
        texts->setContentsMargins(0, 0, 0, 0);
        texts->setSpacing(1);

        auto* titleLine = new QHBoxLayout;
        titleLine->setContentsMargins(0, 0, 0, 0);
        titleLine->setSpacing(style::GAP_SM);
        name_ = plainLabel(QString(), style::FS_BASE, this, QStringLiteral("drawerRowTitle"));
        titleLine->addWidget(name_);
        status_ = plainLabel(QString(), style::FS_XS, this, QStringLiteral("drawerStatus"));
        titleLine->addWidget(status_);
        titleLine->addStretch(1);
        texts->addLayout(titleLine);

        endpoint_ = plainLabel(QString(), style::FS_XS, this, QStringLiteral("drawerRowSub"));
        texts->addWidget(endpoint_);
        line->addLayout(texts, 1);

        toggle_ = new Switch(this);
        connect(toggle_, &Switch::toggled, this, [this](bool on) {
            entry_.enabled = on;
            if (onToggle) onToggle(entry_.name, on);
        });
        line->addWidget(toggle_, 0, Qt::AlignVCenter);

        apply(entry);
    }

    const QString& name() const { return entry_.name; }

    void apply(const McpEntry& entry) {
        entry_ = entry;
        name_->setText(entry.name);
        status_->setText(entry.status);
        applyTone(status_, entry.tone);
        endpoint_->setText(entry.endpoint);
        toggle_->setCheckedSilently(entry.enabled);
    }

    std::function<void(const QString&, bool)> onToggle;

private:
    McpEntry entry_;
    QLabel* name_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* endpoint_ = nullptr;
    Switch* toggle_ = nullptr;
};

Drawer::Drawer(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("drawer"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(kDrawerWidth);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(buildHead());

    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(style::GAP_LG, style::GAP_MD, style::GAP_MD, style::GAP_MD);
    layout->setSpacing(0);
    QVBoxLayout* content = nullptr;
    layout->addWidget(scrollPage(page, &content), 1);
    serverList_ = content;
    root->addWidget(page, 1);
}

QWidget* Drawer::buildHead() {
    auto* head = new QWidget(this);
    head->setObjectName(QStringLiteral("drawerHead"));
    head->setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(head);
    layout->setContentsMargins(style::GAP_LG, style::GAP_MD, style::GAP_MD, style::GAP_MD);
    layout->setSpacing(style::GAP_XS);

    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(style::GAP_SM);
    auto* title = plainLabel(QString("MCP 服务"), style::FS_MD, head, QStringLiteral("drawerTitle"));
    row->addWidget(title, 1);
    auto* close = iconButton(head, Icon::Close, style::CONTROL_H_SM, 16);
    connect(close, &QPushButton::clicked, this, &Drawer::closeRequested);
    row->addWidget(close);
    layout->addLayout(row);

    auto* subtitle = plainLabel(QString("启用的服务器会加载工具并接入对话；停用只收起工具。"),
                                style::FS_SM, head, QStringLiteral("drawerSubtitle"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);
    return head;
}

void Drawer::setServers(const QVector<McpEntry>& servers) {
    servers_ = servers;
    // 启停只改状态文案和开关，原地更新即可；只有服务器增删才重建整列。
    if (sameRows(servers)) {
        for (int i = 0; i < servers.size(); ++i) serverRows_.at(i)->apply(servers.at(i));
        return;
    }
    renderServers();
}

bool Drawer::sameRows(const QVector<McpEntry>& servers) const {
    if (serverRows_.size() != servers.size()) return false;
    for (int i = 0; i < servers.size(); ++i) {
        if (serverRows_.at(i)->name() != servers.at(i).name) return false;
    }
    return true;
}

void Drawer::renderServers() {
    clearLayout(serverList_);
    serverRows_.clear();
    for (const McpEntry& entry : servers_) {
        auto* row = new ServerRow(entry, this);
        row->onToggle = [this](const QString& name, bool on) { emit serverToggled(name, on); };
        serverList_->addWidget(row);
        serverRows_.append(row);
    }
    serverList_->addStretch(1);
}

} // namespace gui

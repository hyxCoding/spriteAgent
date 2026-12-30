#include "session_sidebar.hpp"

#include "common.hpp"
#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QDateTime>
#include <QEnterEvent>
#include <QHBoxLayout>
#include <QHash>
#include <QSet>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace gui {
namespace {

//: 侧边栏窄，标题得截一下，完整标题在顶栏。
constexpr int kTitleChars = 14;

QString shorten(const QString& text, int limit) {
    return text.size() <= limit ? text : text.left(limit - 1) + QStringLiteral("…");
}

QString bucketOf(qint64 seconds) {
    const QDate day = QDateTime::fromSecsSinceEpoch(seconds).date();
    const QDate today = QDate::currentDate();
    if (day >= today) return QStringLiteral("今天");
    if (day == today.addDays(-1)) return QStringLiteral("昨天");
    return QStringLiteral("更早");
}

// 「确认删除」小气泡。用浮层而不是 QMessageBox：系统弹窗和整个界面割裂，还会抢焦点。
class ConfirmPopover : public Popover {
public:
    ConfirmPopover(QWidget* parent, const QString& title, const QString& detail,
                   std::function<void()> onConfirm)
        : Popover(parent, 232) {
        auto* heading = plainLabel(title, style::FS_BASE, this, QStringLiteral("noteStrong"));
        heading->setWordWrap(true);
        body()->addWidget(heading);

        auto* note = plainLabel(detail, style::FS_XS, this, QStringLiteral("muted"));
        note->setWordWrap(true);
        body()->addWidget(note);

        auto* row = new QHBoxLayout;
        row->setSpacing(style::GAP_SM);
        row->addStretch(1);
        auto* cancel = new QPushButton(QString("取消"), this);
        cancel->setObjectName(QStringLiteral("ghost"));
        cancel->setCursor(Qt::PointingHandCursor);
        connect(cancel, &QPushButton::clicked, this, &QWidget::hide);
        row->addWidget(cancel);

        auto* confirm = new QPushButton(QString("删除"), this);
        confirm->setObjectName(QStringLiteral("danger"));
        confirm->setCursor(Qt::PointingHandCursor);
        connect(confirm, &QPushButton::clicked, this, [this, onConfirm] {
            hide();
            onConfirm();
        });
        row->addWidget(confirm);
        body()->addLayout(row);
    }
};

// 一行会话：标题 / 就地改名 / hover 操作。颜色交给 QSS 的 selected 属性。
class SessionRow : public QFrame {
public:
    SessionRow(const SessionItem& item, bool active, QWidget* parent)
        : QFrame(parent), item_(item) {
        setObjectName(QStringLiteral("sessionRow"));
        setAttribute(Qt::WA_StyledBackground, true);
        setFixedHeight(style::LIST_ROW_H);
        setCursor(Qt::PointingHandCursor);

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(10, 0, 6, 0);
        row->setSpacing(2);

        title_ = new ElidedLabel(this);
        title_->setObjectName(QStringLiteral("sessionTitle"));
        row->addWidget(title_, 1);

        editor_ = new QLineEdit(this);
        editor_->setObjectName(QStringLiteral("sessionRename"));
        editor_->hide();
        connect(editor_, &QLineEdit::editingFinished, this, [this] { commitRename(); });
        row->addWidget(editor_, 1);

        actions_ = new QWidget(this);
        auto* actionRow = new QHBoxLayout(actions_);
        actionRow->setContentsMargins(0, 0, 0, 0);
        actionRow->setSpacing(1);
        rename_ = iconButton(actions_, Icon::Pencil, style::ROW_ACTION_H, 13);
        rename_->setObjectName(QStringLiteral("rowAction"));
        connect(rename_, &QPushButton::clicked, this, [this] { startRename(); });
        actionRow->addWidget(rename_);
        remove_ = iconButton(actions_, Icon::Trash, style::ROW_ACTION_H, 13);
        remove_->setObjectName(QStringLiteral("rowActionDanger"));
        connect(remove_, &QPushButton::clicked, this, [this] {
            if (onDelete) onDelete(remove_, item_);
        });
        actionRow->addWidget(remove_);
        actions_->hide();
        row->addWidget(actions_);

        apply(item, active);
    }

    const SessionItem& item() const { return item_; }

    void setActive(bool active) {
        if (active_ == active) return;
        active_ = active;
        applyProperty(this, "selected", active);
        title_->setFont(uiFont(style::FS_BASE, active));
    }

    void apply(const SessionItem& item, bool active) {
        item_ = item;
        title_->setFullText(shorten(item.title, kTitleChars));
        setActive(active);
    }

    std::function<void(qint64)> onPick;
    std::function<void(qint64, const QString&)> onRename;
    std::function<void(QWidget*, const SessionItem&)> onDelete;

protected:
    void enterEvent(QEnterEvent* event) override {
        hovering_ = true;
        if (!editing_) actions_->show();
        QFrame::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        hovering_ = false;
        if (!editing_) actions_->hide();
        QFrame::leaveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!editing_ && event->button() == Qt::LeftButton && onPick) onPick(item_.id);
        QFrame::mouseReleaseEvent(event);
    }

private:
    void startRename() {
        if (editing_) return;
        editing_ = true;
        title_->hide();
        actions_->hide();
        editor_->setText(item_.title);
        editor_->show();
        editor_->setFocus();
        editor_->selectAll();
    }

    void commitRename() {
        if (!editing_) return;
        editing_ = false;
        const QString text = editor_->text().trimmed();
        editor_->hide();
        title_->show();
        if (hovering_) actions_->show();
        if (!text.isEmpty() && text != item_.title && onRename) onRename(item_.id, text);
    }

    SessionItem item_;
    bool active_ = false;
    bool hovering_ = false;
    bool editing_ = false;
    ElidedLabel* title_ = nullptr;
    QLineEdit* editor_ = nullptr;
    QWidget* actions_ = nullptr;
    QPushButton* rename_ = nullptr;
    QPushButton* remove_ = nullptr;
};

} // namespace

// 列表本体：分组标题 + 行。行按 id 复用，刷新列表时只重建布局顺序，不重建行控件。
class SessionList : public QWidget {
public:
    explicit SessionList(QWidget* parent) : QWidget(parent) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);
        layout->setAlignment(Qt::AlignTop);
        layout_ = layout;
    }

    void rebuild(const QVector<SessionItem>& sessions, qint64 currentId) {
        // 只拆布局不删行：旧行留在 rows_ 里复用，改名编辑、hover 状态不会被刷新打断。
        while (QLayoutItem* item = layout_->takeAt(0)) {
            if (auto* widget = item->widget();
                widget && widget->objectName() == QLatin1String("groupLabel")) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }

        QVector<SessionItem> sorted = sessions;
        std::sort(sorted.begin(), sorted.end(), [](const SessionItem& a, const SessionItem& b) {
            return a.updatedAt > b.updatedAt;
        });

        QSet<qint64> live;
        live.reserve(sorted.size());
        for (const SessionItem& item : sorted) live.insert(item.id);
        for (auto it = rows_.begin(); it != rows_.end();) {
            if (live.contains(it.key())) {
                ++it;
            } else {
                it.value()->hide();
                it.value()->deleteLater();
                it = rows_.erase(it);
            }
        }

        QString group;
        for (const SessionItem& item : sorted) {
            const QString bucket = bucketOf(item.updatedAt);
            if (bucket != group) {
                group = bucket;
                auto* label = new QLabel(group, this);
                label->setObjectName(QStringLiteral("groupLabel"));
                label->setContentsMargins(8, 12, 8, 4);
                layout_->addWidget(label);
            }
            SessionRow* row = rows_.value(item.id);
            if (!row) {
                row = new SessionRow(item, item.id == currentId, this);
                row->onPick = [this](qint64 id) {
                    if (onPick) onPick(id);
                };
                row->onRename = [this](qint64 id, const QString& title) {
                    if (onRename) onRename(id, title);
                };
                row->onDelete = [this](QWidget* anchor, const SessionItem& target) {
                    if (onDelete) onDelete(anchor, target);
                };
                rows_.insert(item.id, row);
            } else {
                row->apply(item, item.id == currentId);
            }
            layout_->addWidget(row);
            row->show();
        }
        layout_->addStretch(1);
    }

    void setCurrent(qint64 id) {
        for (auto* row : rows_) row->setActive(row->item().id == id);
    }

    void setTitle(qint64 id, const QString& title, bool active) {
        if (auto* row = rows_.value(id)) {
            row->apply(SessionItem{id, title, row->item().updatedAt}, active);
        }
    }

    std::function<void(qint64)> onPick;
    std::function<void(qint64, const QString&)> onRename;
    std::function<void(QWidget*, const SessionItem&)> onDelete;

private:
    QVBoxLayout* layout_ = nullptr;
    QHash<qint64, SessionRow*> rows_;
};

SessionSidebar::SessionSidebar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("sidebar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(style::SIDEBAR_WIDTH);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 头：品牌 + 新建。和主区顶栏同高，下边框才能连成一条。
    auto* head = new QWidget(this);
    head->setObjectName(QStringLiteral("sidebarHead"));
    head->setAttribute(Qt::WA_StyledBackground, true);
    head->setFixedHeight(style::HEADER_HEIGHT);
    auto* headRow = new QHBoxLayout(head);
    headRow->setContentsMargins(style::GAP_LG, 0, style::GAP_MD, 0);
    headRow->setSpacing(style::GAP_SM);

    auto* logo = new QLabel(head);
    logo->setPixmap(logoPixmap(26));
    logo->setFixedSize(26, 26);
    headRow->addWidget(logo);

    auto* brand = new QLabel(QStringLiteral("spriteAgent"), head);
    brand->setObjectName(QStringLiteral("brandName"));
    headRow->addWidget(brand);
    headRow->addStretch(1);

    auto* newButton = iconButton(head, Icon::Plus, style::CONTROL_H_SM, 16);
    connect(newButton, &QPushButton::clicked, this, &SessionSidebar::newRequested);
    headRow->addWidget(newButton);
    root->addWidget(head);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);

    auto* holder = new QWidget;
    auto* holderLayout = new QVBoxLayout(holder);
    holderLayout->setContentsMargins(style::GAP_SM, 0, style::GAP_SM, style::GAP_SM);
    holderLayout->setSpacing(0);

    list_ = new SessionList(holder);
    list_->onPick = [this](qint64 id) { emit picked(id); };
    list_->onRename = [this](qint64 id, const QString& title) { emit renamed(id, title); };
    list_->onDelete = [this](QWidget* anchor, const SessionItem& target) {
        if (confirm_) {
            confirm_->hide();
            confirm_->deleteLater();
        }
        auto* popover = new ConfirmPopover(
            window(), QString("删除「%1」？").arg(shorten(target.title, 10)),
            QString("会话和它的全部消息会一起删掉，无法恢复。"),
            [this, id = target.id] { emit deleted(id); });
        confirm_ = popover;
        popover->showAt(anchor);
    };
    holderLayout->addWidget(list_, 1);
    scroll->setWidget(holder);
    // setWidget 会把内容控件重新设成 autoFillBackground(true)，顺序不能反。
    holder->setAutoFillBackground(false);
    root->addWidget(scroll, 1);

    root->addWidget(hairline(this));

    // 脚注：后端标识。离线时就是一个灰点，不假装连上了什么。
    auto* footer = new QWidget(this);
    auto* footerRow = new QHBoxLayout(footer);
    footerRow->setContentsMargins(style::GAP_LG, style::GAP_SM, style::GAP_LG, style::GAP_MD);
    footerRow->setSpacing(style::GAP_SM);

    auto* backendLabel = plainLabel(QStringLiteral("v0.1.0-alpha.1"), style::FS_XS, footer,
                                    QStringLiteral("backendLabel"));
    footerRow->addWidget(backendLabel, 1);
    root->addWidget(footer);
}

void SessionSidebar::setSessions(const QVector<SessionItem>& sessions, qint64 currentId) {
    currentId_ = currentId;
    list_->rebuild(sessions, currentId);
}

void SessionSidebar::setCurrent(qint64 id) {
    currentId_ = id;
    list_->setCurrent(id);
}

void SessionSidebar::setTitle(qint64 id, const QString& title) {
    list_->setTitle(id, title, id == currentId_);
}

} // namespace gui

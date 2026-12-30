#include "input_bar.hpp"

#include "common.hpp"
#include "context_panel.hpp"
#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QTextEdit>
#include <QTextCursor>
#include <QTextDocument>
#include <QVBoxLayout>

#include <cmath>
#include <functional>
#include <optional>

namespace gui {

namespace {

struct MenuItem {
    Icon glyph;
    QString text;
    std::function<void()> action;
};

Popover* buildMenu(QWidget* parent, const QVector<MenuItem>& items) {
    auto* popover = new Popover(parent, 196);
    for (const MenuItem& item : items) {
        auto* button = new QPushButton(item.text, popover);
        button->setObjectName(QStringLiteral("ghost"));
        button->setCursor(Qt::PointingHandCursor);
        button->setFont(uiFont(style::FS_BASE));
        button->setIcon(icon(item.glyph, resolveColor(style::TEXT_MUTED),
                             resolveColor(style::TEXT_PRIMARY),
                             resolveColor(style::TEXT_MUTED), 14));
        button->setIconSize(QSize(14, 14));
        button->setMinimumHeight(style::CONTROL_H_MD);
        button->setStyleSheet(QStringLiteral("text-align: left; padding: 4px 8px;"));
        const std::function<void()> action = item.action;
        QObject::connect(button, &QPushButton::clicked, popover, [popover, action] {
            popover->hide();
            action();
        });
        popover->body()->addWidget(button);
    }
    return popover;
}

} // namespace

namespace {

//: 输入框固定占 3 行，再多就滚动，不把输入区往上顶。
constexpr int kInputLines = 3;

QString folderName(const QString& path) {
    QString cleaned = path;
    cleaned.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (cleaned.endsWith(QLatin1Char('/'))) cleaned.chop(1);
    const int slash = cleaned.lastIndexOf(QLatin1Char('/'));
    const QString tail = slash >= 0 ? cleaned.mid(slash + 1) : cleaned;
    return tail.isEmpty() ? path : tail;
}

} // namespace

// 输入框本体。回车发送、Shift+回车换行。
class ComposerEdit : public QTextEdit {
public:
    explicit ComposerEdit(QWidget* parent = nullptr) : QTextEdit(parent) {
        setObjectName(QStringLiteral("composerEdit"));
        setAcceptRichText(false);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        document()->setDocumentMargin(0);
    }

    QString text() const {
        return document()->toPlainText().trimmed();
    }

    void setPlain(const QString& text) {
        setPlainText(text);
        QTextCursor cursor(document());
        cursor.movePosition(QTextCursor::End);
        setTextCursor(cursor);
    }

    void clearAll() { clear(); }

    std::function<void()> onSend;

protected:
    void keyPressEvent(QKeyEvent* event) override {
        const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
        if (enter && !(event->modifiers() & Qt::ShiftModifier)) {
            if (onSend) onSend();
            return;
        }
        QTextEdit::keyPressEvent(event);
    }

    // 粘贴一律取纯文本：富文本会把字体、字号、颜色一起带进来。
    void insertFromMimeData(const QMimeData* source) override {
        const QString text = source->text();
        if (text.isEmpty()) return;
        QTextCursor cursor = textCursor();
        cursor.insertText(QString(text).replace(QStringLiteral("\r\n"), QStringLiteral("\n")),
                          QTextCharFormat());
        setTextCursor(cursor);
    }
};

InputBar::InputBar(const QVector<ModelEntry>& models, QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("inputBar"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, style::GAP_LG);
    outer->setSpacing(style::GAP_SM);
    outer->addWidget(buildComposer());

    contextPanel_ = new ContextPanel(window());
    modelPanel_ = new ModelPanel(models, window());
    connect(modelPanel_, &ModelPanel::picked, this, &InputBar::modelPicked);
}

InputBar::~InputBar() = default;

QWidget* InputBar::buildComposer() {
    card_ = new QFrame(this);
    card_->setObjectName(QStringLiteral("composerCard"));
    card_->setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(card_);
    layout->setContentsMargins(style::GAP_MD, style::GAP_SM + 2, style::GAP_MD, style::GAP_SM);
    layout->setSpacing(style::GAP_XS);

    edit_ = new ComposerEdit(card_);
    edit_->setFont(uiFont(style::FS_MD));
    edit_->setPlaceholderText(QString("输入消息，回车发送，Shift+回车换行"));
    edit_->onSend = [this] { send(); };

    const int line = static_cast<int>(std::ceil(QFontMetricsF(edit_->font()).height()));
    edit_->setFixedHeight(kInputLines * line + 1);
    layout->addWidget(edit_);
    layout->addWidget(buildToolbar(card_));

    applySendState();
    return card_;
}

QWidget* InputBar::buildToolbar(QWidget* parent) {
    auto* bar = new QWidget(parent);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(style::GAP_SM);

    menu_ = buildMenu(window(), {
        {Icon::Globe, QString("MCP 服务"), [this] { emit openMcpRequested(); }},
        {Icon::Circle, QString("选择工作目录"), [this] { emit pickWorkspaceRequested(); }},
    });

    plus_ = iconButton(bar, Icon::Plus);
    connect(plus_, &QPushButton::clicked, this, [this](){
        menu_->toggleAbove(plus_, false);
    });
    row->addWidget(plus_);

    // 工作目录：它说明「这一轮在哪个目录里干活」。
    workspace_ = plainLabel(QString(), style::FS_SM, bar, QStringLiteral("workspaceTag"));
    workspace_->hide();
    row->addWidget(workspace_);

    row->addStretch(1);

    ring_ = new ContextRing(bar);
    connect(ring_, &ContextRing::clicked, this,
            [this] { contextPanel_->toggleAbove(ring_, true); });
    row->addWidget(ring_, 0, Qt::AlignVCenter);

    modelButton_ = new QPushButton(bar);
    modelButton_->setObjectName(QStringLiteral("modelChip"));
    modelButton_->setFont(uiFont(style::FS_SM));
    modelButton_->setIconSize(QSize(13, 13));
    modelButton_->setFixedHeight(style::CONTROL_H_SM);
    modelButton_->setCursor(Qt::PointingHandCursor);
    modelButton_->setText(QString("选择模型"));
    connect(modelButton_, &QPushButton::clicked, this,
            [this] { modelPanel_->toggleAbove(modelButton_, false); });
    row->addWidget(modelButton_);

    send_ = new QPushButton(bar);
    send_->setObjectName(QStringLiteral("sendButton"));
    send_->setFixedSize(30, 30);
    send_->setIconSize(QSize(16, 16));
    send_->setCursor(Qt::PointingHandCursor);
    connect(send_, &QPushButton::clicked, this, [this] {
        if (waiting_) {
            emit cancelRequested();
            return;
        }
        send();
    });
    row->addWidget(send_);
    return bar;
}

void InputBar::send() {
    // 等回答时回车什么都不做；想停这一轮点发送键（见 buildToolbar）。
    if (waiting_) return;
    const QString text = edit_->text();
    if (text.isEmpty()) return;
    emit sendRequested(text);
    edit_->clearAll();
}

void InputBar::setContextUsage(int used, int limit) {
    if (limit > 0) contextLimit_ = limit;
    const std::optional<int> usage = used > 0 ? std::optional<int>(used) : std::nullopt;
    ring_->setUsage(usage, contextLimit_);
    contextPanel_->setUsage(usage, contextLimit_);
}

void InputBar::setWorkspace(const QString& path) {
    if (path.isEmpty()) {
        workspace_->hide();
        return;
    }
    workspace_->setText(folderName(path));
    workspace_->show();
}

void InputBar::setWaiting(bool waiting) {
    if (waiting_ == waiting) return;
    waiting_ = waiting;
    applySendState();
}

void InputBar::setHorizontalPadding(int left, int right) {
    QMargins margins = layout()->contentsMargins();
    layout()->setContentsMargins(left, margins.top(), right, margins.bottom());
}

void InputBar::focusInput() {
    edit_->setFocus();
}

void InputBar::fill(const QString& text) {
    edit_->setPlain(text);
    focusInput();
}

void InputBar::setModelLabel(int index, const QString& name) {
    modelButton_->setText(name);
    modelButton_->setIcon(icon(Icon::Spark, resolveColor(style::TEXT_MUTED),
                               resolveColor(style::TEXT_PRIMARY),
                               resolveColor(style::TEXT_MUTED), 13));
    modelPanel_->setSelected(index);
}

void InputBar::applySendState() {
    // 等待时这个按钮变成停止键，不能置灰，否则没法取消当前轮。
    const QColor color = resolveColor(waiting_ ? style::TEXT_MUTED : style::TEXT_ON_FILL);
    send_->setIcon(icon(waiting_ ? Icon::Stop : Icon::ArrowUp, color, color, color, 16));
}

} // namespace gui

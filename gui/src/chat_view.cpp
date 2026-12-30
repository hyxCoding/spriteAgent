#include "chat_view.hpp"

#include "common.hpp"
#include "icons.hpp"
#include "markdown.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace gui {
namespace {

//: 离底部小于这个像素数就算「贴着底」。滚动条是整数量化的，留一点余量。
constexpr int kBottomEpsilon = 4;
//: 用户气泡最大宽度占可视区宽度的比例。
constexpr qreal kWrapRatio = 0.66;
constexpr int kJumpMargin = 16;
constexpr int kJumpWidth = 104;

} // namespace

UserBubble::UserBubble(const QString& text, QWidget* parent)
    : QFrame(parent), text_(text) {
    setObjectName(QStringLiteral("userBubble"));
    setAttribute(Qt::WA_StyledBackground, true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(style::GAP_LG, style::GAP_MD, style::GAP_LG, style::GAP_MD);
    layout->setSpacing(0);

    label_ = new QLabel(text, this);
    label_->setObjectName(QStringLiteral("userBubbleText"));
    label_->setFont(uiFont(style::FS_MD));
    label_->setTextFormat(Qt::PlainText);
    label_->setWordWrap(true);
    label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(label_);
    fit();
}

void UserBubble::setWrapWidth(int pixels) {
    wrap_ = qMax(200, pixels);
    fit();
}

void UserBubble::fit() {
    // 用与 QLabel 相同的 QTextDocument 排版：自然宽度决定气泡宽度，再按最终宽度量高度，
    // 避免整数 advance 与子像素换行不一致导致多折一行。
    QTextDocument doc;
    doc.setDocumentMargin(0);
    doc.setDefaultFont(label_->font());
    doc.setPlainText(text_);

    const int width = qBound(1, static_cast<int>(std::ceil(doc.idealWidth())), wrap_);
    doc.setTextWidth(width);
    const int height = static_cast<int>(std::ceil(doc.size().height()));

    label_->setFixedSize(width, height);
    setFixedWidth(width + 2 * style::GAP_LG);
}

ChatView::ChatView(QWidget* parent) : QScrollArea(parent) {
    setObjectName(QStringLiteral("chatView"));
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);

    content_ = new QWidget;
    content_->setObjectName(QStringLiteral("chatContent"));
    layout_ = new QVBoxLayout(content_);
    // 新消息显示时 Qt 会先同步激活祖先布局；此时 QScrollArea 还没来得及按新的最小高度放大
    // content_。若不把高度约束交给布局，溢出状态会先按旧高度做一轮压缩布局再恢复，表现为抖动。
    layout_->setVerticalSizeConstraint(QLayout::SetMinimumSize);
    layout_->setContentsMargins(style::GAP_XL, style::GAP_LG, style::GAP_LG, style::GAP_LG);
    layout_->setSpacing(style::GAP_LG);
    setWidget(content_);
    // setWidget 会把内容控件重新设成 autoFillBackground(true)，顺序不能反。
    content_->setAutoFillBackground(false);

    jump_ = new QPushButton(tr("回到底部"), this);
    jump_->setObjectName(QStringLiteral("jumpButton"));
    jump_->setCursor(Qt::PointingHandCursor);
    jump_->setFont(uiFont(style::FS_SM));
    jump_->setIcon(icon(Icon::ChevronDown, resolveColor(style::TEXT_MUTED), 12));
    jump_->setIconSize(QSize(12, 12));
    jump_->setFixedSize(kJumpWidth, style::CONTROL_H_MD);
    jump_->hide();
    connect(jump_, &QPushButton::clicked, this, [this] {
        stickBottom_ = true;
        scrollToBottom();
        refreshJump();
    });

    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (autoScrolling_) return;
        stickBottom_ = value >= verticalScrollBar()->maximum() - kBottomEpsilon;
        refreshJump();
    });
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) {
        if (batching_) return;
        if (stickBottom_) scheduleScrollToBottom();
        refreshJump();
    });

    showEmpty();
}

void ChatView::setColumnPadding(int left, int right) {
    const QMargins margins = layout_->contentsMargins();
    layout_->setContentsMargins(left, margins.top(), right, margins.bottom());
}

void ChatView::beginBatch() {
    if (batching_) return;
    batching_ = true;
    layout_->setEnabled(false);
}

void ChatView::endBatch() {
    if (!batching_) return;
    layout_->setEnabled(true);
    layout_->invalidate();
    layout_->activate();
    stickBottom_ = true;
    scrollToBottom();
    batching_ = false;
    refreshJump();
}

void ChatView::showEmpty() {
    if (!empty_) {
        empty_ = new EmptyState(content_);
        connect(empty_, &EmptyState::samplePicked, this, &ChatView::samplePicked);
        layout_->addWidget(empty_, 1);
    }
    empty_->show();
}

void ChatView::hideEmpty() {
    // 不能先判 isVisible()：构造期整棵树都还没显示，isVisible() 恒为 false，
    // 结果空态一直留在布局里，和消息叠在一起。
    if (!empty_) return;
    const int index = layout_->indexOf(empty_);
    if (index >= 0) layout_->setStretch(index, 0);
    empty_->hide();
}

UserBubble* ChatView::addUser(const QString& text) {
    hideEmpty();
    auto* bubble = new UserBubble(text, content_);
    bubble->setWrapWidth(wrap_);
    layout_->addWidget(bubble, 0, Qt::AlignRight);
    if (batching_) bubble->show();
    return bubble;
}

MarkdownView* ChatView::addAssistant(const QString& text) {
    auto* markdown = new MarkdownView(content_);
    const QMargins margins = layout_->contentsMargins();
    markdown->setColumnWidth(
        qMax(1, content_->width() - margins.left() - margins.right()));
    layout_->addWidget(markdown);
    markdown->setMarkdownText(text);
    if (batching_) markdown->show();
    return markdown;
}

void ChatView::clear(bool show_empty) {
    while (QLayoutItem* item = layout_->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    empty_ = nullptr;
    stickBottom_ = true;
    if(show_empty)
    {
        showEmpty();
    }
}

void ChatView::scrollToBottom() {
    if (!stickBottom_) return;
    autoScrolling_ = true;
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    autoScrolling_ = false;
}

void ChatView::scheduleScrollToBottom() {
    if (scrollPending_) return;
    scrollPending_ = true;
    QTimer::singleShot(0, this, [this] {
        scrollPending_ = false;
        scrollToBottom();
        refreshJump();
    });
}

void ChatView::refreshJump() {
    const QScrollBar* bar = verticalScrollBar();
    const bool visible = bar->maximum() > 0 && bar->value() < bar->maximum() - kBottomEpsilon;
    if (visible == jump_->isVisible()) return;
    jump_->setVisible(visible);
    if (visible) {
        placeJump();
        jump_->raise();
    }
}

void ChatView::placeJump() {
    jump_->move(qMax(0, viewport()->width() - jump_->width() - kJumpMargin),
                qMax(0, viewport()->height() - jump_->height() - kJumpMargin));
}

void ChatView::resizeEvent(QResizeEvent* event) {
    QScrollArea::resizeEvent(event);
    if (jump_->isVisible()) placeJump();

    const int next = qMax(260, static_cast<int>(viewport()->width() * kWrapRatio));
    if (qAbs(next - wrap_) > 8) {
        wrap_ = next;
        for (auto* bubble : content_->findChildren<UserBubble*>()) bubble->setWrapWidth(wrap_);
    }
}

} // namespace gui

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
#include <QTimer>
#include <QVBoxLayout>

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
    // 宽度先定死（自然宽度夹到上限），高度再按这个宽度取。
    // 只靠 wordWrap 的 sizeHint，外层布局算出的高度会与实际宽度对不上，正文底部会被裁掉。
    const QFontMetrics metrics = label_->fontMetrics();
    int natural = 0;
    for (const QString& line : text_.split(QLatin1Char('\n')))
        natural = qMax(natural, metrics.horizontalAdvance(line));

    const int width = qMax(1, qMin(natural, wrap_));
    label_->setFixedWidth(width);
    label_->setFixedHeight(label_->heightForWidth(width));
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
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maximum) {
        if (stickBottom_) {
            autoScrolling_ = true;
            verticalScrollBar()->setValue(maximum);
            autoScrolling_ = false;
        }
        refreshJump();
    });

    showEmpty();
}

void ChatView::setColumnPadding(int left, int right) {
    QMargins margins = layout_->contentsMargins();
    layout_->setContentsMargins(left, margins.top(), right, margins.bottom());
}

void ChatView::showEmpty() {
    if (!empty_) {
        empty_ = new EmptyState(content_);
        connect(empty_, &EmptyState::samplePicked, this, &ChatView::samplePicked);
        layout_->addWidget(empty_, 1);
    }
    dropSpacer();
    empty_->show();
}

void ChatView::hideEmpty() {
    // 不能先判 isVisible()：构造期整棵树都还没显示，isVisible() 恒为 false，
    // 结果空态一直留在布局里，和消息叠在一起。
    if (empty_) empty_->hide();
}

// 顶部放一个伸缩占位：内容不满一屏时整段贴着输入区往上长，
// 而不是被 QVBoxLayout 把多余高度平均摊到控件之间（那会让消息之间出现空缝）。
void ChatView::ensureSpacer() {
    if (spacer_) return;
    spacer_ = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding);
    layout_->insertItem(0, spacer_);
}

void ChatView::dropSpacer() {
    if (!spacer_) return;
    layout_->removeItem(spacer_);
    delete spacer_;
    spacer_ = nullptr;
}

UserBubble* ChatView::addUser(const QString& text) {
    hideEmpty();
    ensureSpacer();
    auto* bubble = new UserBubble(text, content_);
    bubble->setWrapWidth(wrap_);
    layout_->addWidget(bubble, 0, Qt::AlignRight);
    QTimer::singleShot(0, this, [this] { scrollToBottom(); refreshJump(); });
    return bubble;
}

MarkdownView* ChatView::addAssistant(const QString& text) {
    auto* markdown = new MarkdownView(content_);
    markdown->setMarkdownText(text);
    layout_->addWidget(markdown);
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
    spacer_ = nullptr; // 上面那一轮 takeAt 已经连带删掉了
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

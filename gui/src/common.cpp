#include "common.hpp"

#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QEnterEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QStringList>
#include <QStyle>
#include <QVBoxLayout>
#include <QVariantAnimation>

namespace gui {
namespace {

constexpr qreal kSwitchTrackH = 16.0;
constexpr qreal kSwitchKnob = 13.0;
constexpr qreal kSwitchPad = 3.0;
constexpr qreal kRingStroke = 2.4;
constexpr int kSampleWidth = 420;

} // namespace

void applyProperty(QWidget* widget, const char* name, const QVariant& value) {
    if (!widget || widget->property(name) == value) return;
    widget->setProperty(name, value);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

void applyTone(QWidget* widget, const QString& tone) {
    applyProperty(widget, "tone", tone);
}

QString formatContextLimit(int limit) {
    if (limit >= 1000) return QStringLiteral("%1K").arg(limit / 1000);
    return QString::number(limit);
}

QString formatContextPercent(int used, int limit) {
    if (limit <= 0) return QStringLiteral("0%");
    const double percent = used * 100.0 / limit;
    if (percent < 0.1) return QStringLiteral("<0.1%");
    return QStringLiteral("%1%").arg(qRound(percent));
}

QString formatContextUsage(int used, int limit) {
    return QStringLiteral("%1 / %2 tokens")
        .arg(formatContextLimit(used), formatContextLimit(limit));
}

QPushButton* iconButton(QWidget* parent,
                        Icon glyph,
                        int box,
                        int glyphSize) {
    auto* button = new QPushButton(parent);
    button->setObjectName(QStringLiteral("icon"));
    button->setFixedSize(box, box);
    button->setIcon(icon(glyph, resolveColor(style::TEXT_MUTED),
                         resolveColor(style::TEXT_PRIMARY),
                         resolveColor(style::TEXT_MUTED), glyphSize));
    button->setIconSize(QSize(glyphSize, glyphSize));
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QFrame* hairline(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("divider"));
    line->setFixedHeight(style::HAIRLINE);
    return line;
}

QLabel* sectionTitle(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("sectionTitle"));
    return label;
}

QLabel* plainLabel(const QString& text,
                   int pixelSize,
                   QWidget* parent,
                   const QString& objectName) {
    auto* label = new QLabel(text, parent);
    if (!objectName.isEmpty()) label->setObjectName(objectName);
    label->setFont(uiFont(pixelSize));
    label->setTextFormat(Qt::PlainText);
    return label;
}

ElidedLabel::ElidedLabel(QWidget* parent) : QLabel(parent) {
    setTextFormat(Qt::PlainText);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setMinimumWidth(0);
}

void ElidedLabel::setFullText(const QString& text) {
    full_ = text;
    refresh();
}

void ElidedLabel::resizeEvent(QResizeEvent* event) {
    QLabel::resizeEvent(event);
    refresh();
}

void ElidedLabel::refresh() {
    const int available = qMax(0, width());
    QLabel::setText(fontMetrics().elidedText(full_, mode_, available));
}

Switch::Switch(QWidget* parent) : QAbstractButton(parent) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFixedSize(style::SWITCH_W, style::SWITCH_H);
    animation_ = new QVariantAnimation(this);
    animation_->setDuration(150);
    animation_->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        position_ = value.toReal();
        update();
    });
    connect(this, &QAbstractButton::toggled, this, [this](bool checked) {
        animation_->stop();
        animation_->setStartValue(position_);
        animation_->setEndValue(checked ? 1.0 : 0.0);
        animation_->start();
    });
}

QSize Switch::sizeHint() const {
    return QSize(style::SWITCH_W, style::SWITCH_H);
}

void Switch::setCheckedSilently(bool checked) {
    if (isChecked() == checked) return;
    // 覆盖正在播放的动画，否则它会按旧终点继续滑回去。
    animation_->stop();
    QSignalBlocker blocker(this);
    setChecked(checked);
    position_ = checked ? 1.0 : 0.0;
    update();
}

void Switch::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const bool enabled = isEnabled();
    const bool on = enabled && isChecked();
    QColor track;
    QColor knob;
    if (on) {
        track = resolveColor(style::ACCENT);
        knob = resolveColor(style::TEXT_ON_FILL);
    } else if (enabled) {
        track = resolveColor(style::BORDER);
        knob = resolveColor(style::BG_ELEVATED);
    } else {
        track = resolveColor(style::BG_HOVER);
        knob = resolveColor(style::TEXT_MUTED);
    }

    painter.setPen(Qt::NoPen);
    painter.setBrush(track);
    painter.drawRoundedRect(
        QRectF(0, (style::SWITCH_H - kSwitchTrackH) / 2.0, style::SWITCH_W, kSwitchTrackH),
        kSwitchTrackH / 2.0, kSwitchTrackH / 2.0);

    if (!on) painter.setPen(QPen(resolveColor(style::BORDER_STRONG), 1));
    const qreal travel = style::SWITCH_W - kSwitchKnob - 2 * kSwitchPad;
    const qreal x = kSwitchPad + position_ * travel;
    const qreal y = (style::SWITCH_H - kSwitchKnob) / 2.0;
    painter.setBrush(knob);
    painter.drawEllipse(QRectF(x, y, kSwitchKnob, kSwitchKnob));
}

Popover::Popover(QWidget* parent, int width) : QFrame(parent) {
    setObjectName(QStringLiteral("popover"));
    // 不带窗口阴影：Windows 会给无边框浮层画一圈矩形投影，圆角卡片下会露出直角边。
    setWindowFlags(Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    // 关闭 popup 的那次外部按下不再重放给下方按钮，否则会立刻再触发 clicked 把浮层打开。
    setAttribute(Qt::WA_NoMouseReplay, true);
    if (width > 0) setFixedWidth(width);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("popoverCard"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    outer->addWidget(card);

    body_ = new QVBoxLayout(card);
    body_->setContentsMargins(style::GAP_LG, style::GAP_MD + 2, style::GAP_LG,
                              style::GAP_MD + 2);
    body_->setSpacing(style::GAP_SM + 2);
}

QVBoxLayout* Popover::body() const {
    return body_;
}

namespace {

// 浮层是贴着实窗口用的，边界该按窗口算：屏幕往往比窗口大得多，只按屏幕夹
// 会让浮层跑到窗口外面去。
QRect clampBounds(QWidget* anchor) {
    if (!anchor || !anchor->window()) return QRect();
    return anchor->window()->frameGeometry();
}

QPoint clampToBounds(QPoint target, const QSize& size, const QRect& bounds) {
    if (!bounds.isValid()) return target;
    constexpr int margin = 8;
    target.setX(qBound(bounds.left() + margin, target.x(),
                       bounds.right() - size.width() - margin));
    target.setY(qBound(bounds.top() + margin, target.y(),
                       bounds.bottom() - size.height() - margin));
    return target;
}

} // namespace

void Popover::present(const QPoint& target) {
    move(target);
    show();
    raise();
}

void Popover::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        hide();
        event->accept();
        return;
    }
    QFrame::keyPressEvent(event);
}

void Popover::mousePressEvent(QMouseEvent* event) {
    // Qt 派发鼠标事件前会清掉接收者的 WA_NoMouseReplay，所以要在基类关闭浮层之前重新设上，
    // 否则这次用于关闭浮层的按下会被重放给下方按钮，松开时又触发 clicked 把浮层打开。
    setAttribute(Qt::WA_NoMouseReplay, true);
    QFrame::mousePressEvent(event);
}

void Popover::showAt(QWidget* anchor, bool alignRight) {
    if (!anchor) return;
    anchor_ = anchor;
    adjustSize();
    const QPoint below = anchor->mapToGlobal(QPoint(0, anchor->height() + style::GAP_SM));
    QPoint target = alignRight ? QPoint(below.x() + anchor->width() - width(), below.y()) : below;
    const QRect bounds = clampBounds(anchor);
    if (target.y() + height() > bounds.bottom() - style::GAP_SM) {
        target.setY(anchor->mapToGlobal(QPoint(0, 0)).y() - height() - style::GAP_SM);
    }
    present(clampToBounds(target, size(), bounds));
}

void Popover::showAbove(QWidget* anchor, bool alignRight) {
    if (!anchor) return;
    anchor_ = anchor;
    adjustSize();
    const QPoint anchorTop = anchor->mapToGlobal(QPoint(0, 0));
    QPoint target(alignRight ? anchorTop.x() + anchor->width() - width() : anchorTop.x(),
                  anchorTop.y() - height() - style::GAP_SM);
    present(clampToBounds(target, size(), clampBounds(anchor)));
}

void Popover::toggleAbove(QWidget* anchor, bool alignRight) {
    if (isVisible() && anchor_ == anchor) {
        hide();
        return;
    }
    showAbove(anchor, alignRight);
}

ContextRing::ContextRing(QWidget* parent) : QWidget(parent) {
    setFixedSize(22, 22);
    setCursor(Qt::PointingHandCursor);
}

void ContextRing::setUsage(std::optional<int> used, int limit) {
    used_ = used;
    limit_ = limit;
    update();
}

void ContextRing::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (hovered_) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(resolveColor(style::BG_HOVER));
        painter.drawEllipse(QRectF(0, 0, width(), height()));
    }

    const qreal inset = kRingStroke / 2 + 0.5;
    const QRectF rect(inset, inset, width() - 2 * inset, height() - 2 * inset);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(resolveColor(style::BORDER), kRingStroke));
    painter.drawEllipse(rect);

    if (!used_ || limit_ <= 0) return;
    const qreal raw = static_cast<qreal>(*used_) / limit_;
    QColor color = resolveColor(style::ACCENT);
    if (raw >= 0.9) {
        color = resolveColor(style::DANGER);
    } else if (raw >= 0.7) {
        color = resolveColor(style::WARNING_TEXT);
    }
    QPen arc(color, kRingStroke);
    arc.setCapStyle(Qt::RoundCap);
    painter.setPen(arc);
    painter.drawArc(rect, 90 * 16, static_cast<int>(-360 * qMin(raw, 1.0) * 16));
}

void ContextRing::enterEvent(QEnterEvent* event) {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
}

void ContextRing::leaveEvent(QEvent* event) {
    hovered_ = false;
    update();
    QWidget::leaveEvent(event);
}

void ContextRing::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) emit clicked();
    QWidget::mouseReleaseEvent(event);
}

EmptyState::EmptyState(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, style::GAP_XL, 0, style::GAP_XL);
    layout->setSpacing(0);
    layout->addStretch(1);

    auto* logo = new QLabel(this);
    logo->setPixmap(logoPixmap(52));
    logo->setFixedSize(52, 52);
    logo->setAlignment(Qt::AlignCenter);
    layout->addWidget(logo, 0, Qt::AlignHCenter);

    layout->addSpacing(style::GAP_LG);

    auto* title = new QLabel(QString("今天想做点什么？"), this);
    title->setObjectName(QStringLiteral("emptyTitle"));
    title->setFont(uiFont(style::FS_DISPLAY - 6, true));
    title->setAlignment(Qt::AlignCenter);
    layout->addWidget(title);

    layout->addSpacing(style::GAP_SM);

    auto* hint = new QLabel(QString("描述目标，我会拆解步骤、调用工具，并把过程摊开给你看"), this);
    hint->setObjectName(QStringLiteral("emptyHint"));
    hint->setFont(uiFont(style::FS_BASE));
    hint->setAlignment(Qt::AlignCenter);
    layout->addWidget(hint);

    layout->addSpacing(style::GAP_XL);

    const QStringList samples{
        QString("帮我对齐这张精灵表的每帧."),
        QString("描述一下这张精灵表的内容,并将结果落盘."),
        QString("生成一张像素风格的精灵表,内容为史莱姆攻击的序列帧."),
    };
    for (const QString& sample : samples) {
        auto* button = new QPushButton(sample, this);
        button->setObjectName(QStringLiteral("sample"));
        button->setIcon(icon(Icon::Spark, resolveColor(style::ACCENT), 14));
        button->setIconSize(QSize(14, 14));
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(44);
        button->setFixedWidth(kSampleWidth);
        connect(button, &QPushButton::clicked, this, [this, sample] {
            emit samplePicked(sample);
        });
        layout->addWidget(button, 0, Qt::AlignHCenter);
        layout->addSpacing(style::GAP_SM);
    }

    layout->addSpacing(style::GAP_SM);

    auto* keys = new QWidget(this);
    auto* keysRow = new QHBoxLayout(keys);
    keysRow->setContentsMargins(0, 0, 0, 0);
    keysRow->setSpacing(6);
    keysRow->addStretch(1);
    const auto addKey = [this, keysRow](const QString& glyph, const QString& text) {
        auto* cap = new QLabel(glyph, this);
        cap->setObjectName(QStringLiteral("keyCap"));
        cap->setFont(monoFont(style::FS_XS));
        keysRow->addWidget(cap);
        auto* label = new QLabel(text, this);
        label->setObjectName(QStringLiteral("emptyHint"));
        label->setFont(uiFont(style::FS_XS));
        keysRow->addWidget(label);
    };
    addKey(QStringLiteral("Enter"), QString("发送"));
    addKey(QStringLiteral("Shift+Enter"), QString("换行"));
    keysRow->addStretch(1);
    layout->addWidget(keys);

    layout->addStretch(1);
}

} // namespace gui

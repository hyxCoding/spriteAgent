#include "frameless_window.hpp"

#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QHBoxLayout>
#include <QMouseEvent>
#include <QToolButton>
#include <QWindow>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif

namespace gui {

namespace chrome {

void applyRoundedCorners(QWidget* window) {
#if defined(Q_OS_WIN)
    if (!window) return;
    const WId id = window->winId();
    if (!id) return;
    HWND hwnd = reinterpret_cast<HWND>(id);
    const DWORD attribute = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
    const int preference = 2;   // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, attribute, &preference, sizeof(preference));
#else
    Q_UNUSED(window);
#endif
}

void beginSystemMove(QWidget* window) {
    if (window && window->windowHandle()) window->windowHandle()->startSystemMove();
}

} // namespace chrome

WindowControls::WindowControls(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("windowControls"));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto makeButton = [this, layout](Icon glyph, bool whiteActive) {
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("windowButton"));
        button->setCursor(Qt::ArrowCursor);
        button->setIconSize(QSize(12, 12));
        button->setIcon(whiteActive
                            ? icon(glyph, resolveColor(style::TEXT_SECONDARY),
                                   resolveColor(style::TEXT_ON_FILL),
                                   resolveColor(style::TEXT_MUTED), 12)
                            : icon(glyph, resolveColor(style::TEXT_SECONDARY), 12));
        button->setFixedSize(38, 28);
        layout->addWidget(button);
        return button;
    };

    auto* minimize = makeButton(Icon::Minimize, false);
    maximize_ = makeButton(Icon::Maximize, false);
    auto* close = makeButton(Icon::Close, true);
    close->setObjectName(QStringLiteral("closeButton"));

    // 顶栏就是标题栏，这三个键得真的管用。
    connect(minimize, &QToolButton::clicked, this, [this] { window()->showMinimized(); });
    connect(maximize_, &QToolButton::clicked, this, [this] {
        QWidget* target = window();
        if (target->isMaximized()) target->showNormal();
        else target->showMaximized();
    });
    connect(close, &QToolButton::clicked, this, [this] { window()->close(); });
}

void WindowControls::setMaximized(bool maximized) {
    if (maximized_ == maximized) return;
    maximized_ = maximized;
    maximize_->setIcon(icon(maximized ? Icon::Restore : Icon::Maximize,
                            resolveColor(style::TEXT_SECONDARY), 12));
}

FramelessWindow::FramelessWindow(QWidget* parent) : QWidget(parent) {
    setWindowFlag(Qt::FramelessWindowHint, true);
    setAttribute(Qt::WA_TranslucentBackground, false);
    setAttribute(Qt::WA_StyledBackground, true); // 让 #appRoot 的 QSS 背景生效
    chrome::applyRoundedCorners(this);
}

bool FramelessWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result) {
#if defined(Q_OS_WIN)
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        auto* msg = static_cast<MSG*>(message);
        if (msg && msg->message == WM_NCHITTEST && !isMaximized()) {
            const qreal scale = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
            const QPoint local = mapFromGlobal(
                QPoint(qRound(msg->pt.x / scale), qRound(msg->pt.y / scale)));
            constexpr int edge = 6;
            const QRect r = rect();
            const bool left = local.x() < edge;
            const bool right = local.x() >= r.width() - edge;
            const bool top = local.y() < edge;
            const bool bottom = local.y() >= r.height() - edge;
            if (top && left) {
                *result = HTTOPLEFT;
                return true;
            }
            if (top && right) {
                *result = HTTOPRIGHT;
                return true;
            }
            if (bottom && left) {
                *result = HTBOTTOMLEFT;
                return true;
            }
            if (bottom && right) {
                *result = HTBOTTOMRIGHT;
                return true;
            }
            if (left) {
                *result = HTLEFT;
                return true;
            }
            if (right) {
                *result = HTRIGHT;
                return true;
            }
            if (top) {
                *result = HTTOP;
                return true;
            }
            if (bottom) {
                *result = HTBOTTOM;
                return true;
            }
        }
    }
#endif
    return QWidget::nativeEvent(eventType, message, result);
}

void FramelessWindow::mousePressEvent(QMouseEvent* event) {
    const bool inHeader = event->position().y() <= style::HEADER_HEIGHT + style::GAP_MD;
    if (event->button() == Qt::LeftButton && inHeader && !isMaximized()) {
        chrome::beginSystemMove(this);
    }
    QWidget::mousePressEvent(event);
}

void FramelessWindow::mouseDoubleClickEvent(QMouseEvent* event) {
    const bool inHeader = event->position().y() <= style::HEADER_HEIGHT + style::GAP_MD;
    if (event->button() == Qt::LeftButton && inHeader) {
        if (isMaximized()) {
            showNormal();
        } else {
            showMaximized();
        }
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

} // namespace gui
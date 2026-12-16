#pragma once

// 无边框窗口。

#include <QByteArray>
#include <QWidget>

class QMouseEvent;
class QToolButton;

namespace gui {

namespace chrome {
void applyRoundedCorners(QWidget* window);
void beginSystemMove(QWidget* window);
} // namespace chrome

class WindowControls : public QWidget {
    Q_OBJECT
public:
    explicit WindowControls(QWidget* parent = nullptr);
    void setMaximized(bool maximized);

private:
    bool maximized_ = false;
    QToolButton* maximize_ = nullptr;
};

class FramelessWindow : public QWidget {
    Q_OBJECT
public:
    explicit FramelessWindow(QWidget* parent = nullptr);

protected:
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
};

} // namespace gui
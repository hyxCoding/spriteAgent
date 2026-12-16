#pragma once

// 复用小手件：开关、浮层、上下文圆环、空态，以及三处以上重复的构造小工具。

#include "icons.hpp"
#include "style_tokens.hpp"

#include <QAbstractButton>
#include <QFrame>
#include <QLabel>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <optional>

class QEnterEvent;
class QEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QPushButton;
class QResizeEvent;
class QVBoxLayout;
class QVariantAnimation;

namespace gui {

// 改动态属性并让 QSS 重新匹配；值没变时直接返回，避免无谓的样式重算与重绘。
void applyProperty(QWidget* widget, const char* name, const QVariant& value);
void applyTone(QWidget* widget, const QString& tone);

// 显示格式化：上下文用量。
QString formatContextLimit(int limit);
QString formatContextPercent(int used, int limit);
QString formatContextUsage(int used, int limit);

// 构造小工具：三处以上重复的取值/尺寸/样式集中在这里，组件里不再各写一遍。
QPushButton* iconButton(QWidget* parent,
                        Icon glyph,
                        int box = style::CONTROL_H_SM,
                        int glyphSize = 16);
QFrame* hairline(QWidget* parent);
QLabel* sectionTitle(const QString& text, QWidget* parent);
QLabel* plainLabel(const QString& text, int pixelSize, QWidget* parent,
                   const QString& objectName = QString());

// 单行省略标签：文字过长时按当前宽度自动加省略号，不靠调用方算宽度。
class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget* parent = nullptr);

    void setFullText(const QString& text);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void refresh();

    QString full_;
    Qt::TextElideMode mode_ = Qt::ElideRight;
};

class Switch : public QAbstractButton {
    Q_OBJECT
public:
    explicit Switch(QWidget* parent = nullptr);

    QSize sizeHint() const override;
    // 直接落到目标位置，不播放动画：同步后端状态时不该让开关滑一下。
    void setCheckedSilently(bool checked);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVariantAnimation* animation_ = nullptr;
    qreal position_ = 0.0;
};

class Popover : public QFrame {
    Q_OBJECT
public:
    explicit Popover(QWidget* parent = nullptr, int width = 0);
    void showAt(QWidget* anchor, bool alignRight = false);
    void showAbove(QWidget* anchor, bool alignRight = true);
    void toggleAbove(QWidget* anchor, bool alignRight = true);
    QVBoxLayout* body() const;

protected:
    // 浮层抢到了键盘，Esc 得先关它——否则会直接落到主窗口的快捷键上。
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    void present(const QPoint& target);

    QPointer<QWidget> anchor_;
    QVBoxLayout* body_ = nullptr;
};

class ContextRing : public QWidget {
    Q_OBJECT
public:
    explicit ContextRing(QWidget* parent = nullptr);
    void setUsage(std::optional<int> used, int limit);

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    std::optional<int> used_;
    int limit_ = 0;
    bool hovered_ = false;
};

class EmptyState : public QWidget {
    Q_OBJECT
public:
    explicit EmptyState(QWidget* parent = nullptr);

signals:
    // 点了示例问题。主窗口负责把它填进输入框。
    void samplePicked(const QString& text);
};

} // namespace gui

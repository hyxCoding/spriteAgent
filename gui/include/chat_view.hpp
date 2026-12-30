#pragma once

// 对话区：滚动容器 + 气泡堆叠 + 「回到底部」。
// 只有贴着底时才跟着新内容滚，用户往上翻历史不会被拽回来。

#include <QFrame>
#include <QScrollArea>

class QLabel;
class QPushButton;
class QResizeEvent;
class QVBoxLayout;

namespace gui {

class EmptyState;
class MarkdownView;

// 右对齐的用户气泡：纯文本，宽度按内容与上限取小值。
class UserBubble : public QFrame {
    Q_OBJECT
public:
    explicit UserBubble(const QString& text, QWidget* parent = nullptr);

    void setWrapWidth(int pixels);

private:
    void fit();

    QString text_;
    QLabel* label_ = nullptr;
    int wrap_ = 520;
};

class ChatView : public QScrollArea {
    Q_OBJECT
public:
    explicit ChatView(QWidget* parent = nullptr);

    void clear(bool show_empty = true);
    void setColumnPadding(int left, int right);
    void beginBatch();
    void endBatch();

    UserBubble* addUser(const QString& text);
    MarkdownView* addAssistant(const QString& text);

signals:
    void samplePicked(const QString& text);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void showEmpty();
    void hideEmpty();
    void scrollToBottom();
    void scheduleScrollToBottom();
    void refreshJump();
    void placeJump();

    QWidget* content_ = nullptr;
    QVBoxLayout* layout_ = nullptr;
    QPushButton* jump_ = nullptr;
    EmptyState* empty_ = nullptr;
    int wrap_ = 520;
    bool stickBottom_ = true;
    bool autoScrolling_ = false;
    bool scrollPending_ = false;
    bool batching_ = false;
};

} // namespace gui

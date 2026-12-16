#pragma once

// 主窗口。结构：左侧会话栏 / 右侧（顶栏 / 消息列表 / 选项面板 / 输入区）。
//
// 窗口是无边框的（见 frameless_window.hpp）：原生标题栏由系统绘制，样式表管不到，
// 所以整条去掉，顶栏兼任标题栏——它既是拖动区，右上角也放着自己的最小化/最大化/关闭。
//
// 这里只有界面：会话列表、消息与模型数据由 Backend 工作线程通过信号推入。

#include "common.hpp"
#include "session_sidebar.hpp"
#include "frameless_window.hpp"

#include <QPointer>

#include <memory>

class QEvent;
class QLabel;
class QPushButton;
class QResizeEvent;
class QPropertyAnimation;
class QVBoxLayout;

namespace gui {

class Backend;
class ChatView;
class ChoicePanel;
class InputBar;
class Drawer;
class WindowControls;

class MainWindow : public FramelessWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void buildLayout();
    QWidget* buildHeader();
    void connectBackend();

    void newSession();
    void toggleSidebar();
    void openDrawer();
    void closeDrawer();
    void placeDrawer();
    void animateDrawer(int targetX, bool hideWhenDone);

    void selectSession(qint64 id);
    void onSend(const QString& text);
    void setStatus(const QString& text, bool accent);
    void showTitle(qint64 id);
    void syncColumnPadding();

    std::unique_ptr<Backend> backend_;
    SessionSidebar* sidebar_ = nullptr;
    QWidget* main_ = nullptr;
    QVBoxLayout* column_ = nullptr;
    ElidedLabel* title_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* collapse_ = nullptr;
    ChatView* chat_ = nullptr;
    ChoicePanel* choice_ = nullptr;
    InputBar* input_ = nullptr;
    WindowControls* controls_ = nullptr;
    Drawer* drawer_ = nullptr;
    QPointer<QPropertyAnimation> drawerAnimation_;

    QVector<SessionItem> sessions_;
    qint64 currentId_ = 0; // 0 = 空状态（还没有落库的会话）
    bool turnActive_ = false; // 一轮正在跑：禁止切换/删除/新建会话
    int columnPad_ = -1;
    bool sidebarVisible_ = true;
};

} // namespace gui

#include "main_window.hpp"

#include "backend.hpp"
#include "chat_view.hpp"
#include "choice_panel.hpp"
#include "common.hpp"
#include "input_bar.hpp"
#include "session_sidebar.hpp"
#include "drawer.hpp"
#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QResizeEvent>
#include <QShortcut>
#include <QVBoxLayout>

#include <algorithm>

namespace gui {
namespace {

int sidePadding(int pad) {
    return style::GAP_XL + qMax(0, pad);
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : FramelessWindow(parent) {
    setObjectName(QStringLiteral("appRoot"));
    setMinimumSize(1280, 820);
    resize(1280, 820);

    buildLayout();
    syncColumnPadding();

    backend_ = std::make_unique<Backend>(
        this,
        [this](const QString& question, const QStringList& options) {
            setStatus(QString("等待选择"), true);
            const QString picked = choice_->ask(question, options);
            return picked;
        });
    connectBackend();
    backend_->start();

    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escape, &QShortcut::activated, this, &MainWindow::closeDrawer);
}

MainWindow::~MainWindow() = default;

void MainWindow::buildLayout() {
    auto* root = new QHBoxLayout(this);
    // 留 1px 给外框：无边框窗口没有系统阴影，靠这圈描边把窗口从桌面上拎出来。
    root->setContentsMargins(1, 1, 1, 1);
    root->setSpacing(0);

    sidebar_ = new SessionSidebar(this);
    connect(sidebar_, &SessionSidebar::picked, this, &MainWindow::selectSession);
    connect(sidebar_, &SessionSidebar::newRequested, this, &MainWindow::newSession);
    connect(sidebar_, &SessionSidebar::renamed, this, [this](qint64 id, const QString& title) {
        for (SessionItem& item : sessions_) {
            if (item.id == id) item.title = title;
        }
        sidebar_->setTitle(id, title);
        if (id == currentId_) showTitle(id);
        backend_->renameSession(id, title);
    });
    connect(sidebar_, &SessionSidebar::deleted, this, [this](qint64 id) {
        if (turnActive_) { return; } // 运行时禁止删除会话
        backend_->deleteSession(id);
        sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(),
                                       [&id](const SessionItem& item) { return item.id == id; }),
                        sessions_.end());
        if (sessions_.isEmpty()) {
            newSession();
            return;
        }
        if (id == currentId_) {
            selectSession(sessions_.first().id);
        }
        sidebar_->setSessions(sessions_, currentId_);
    });
    root->addWidget(sidebar_);

    main_ = new QWidget(this);
    main_->setObjectName(QStringLiteral("mainArea"));
    main_->setAttribute(Qt::WA_StyledBackground, true);
    root->addWidget(main_, 1);

    column_ = new QVBoxLayout(main_);
    column_->setContentsMargins(0, 0, 0, 0);
    column_->setSpacing(0);
    column_->addWidget(buildHeader());

    chat_ = new ChatView(main_);
    connect(chat_, &ChatView::samplePicked, this, [this](const QString& text) {
        if (input_) input_->fill(text);
    });
    column_->addWidget(chat_, 1);

    // 选项面板紧贴输入区上方：布局间距为 0，面板自己的下边框不画。
    choice_ = new ChoicePanel(main_);
    column_->addWidget(choice_);

    // 抽屉常驻但默认隐藏：后端随时会推送服务状态，不必等第一次打开再建。
    drawer_ = new Drawer(this);
    connect(drawer_, &Drawer::closeRequested, this, &MainWindow::closeDrawer);
    connect(drawer_, &Drawer::serverToggled, this, [this](const QString& name, bool enabled) {
        backend_->setServerEnabled(name, enabled);
    });
    drawer_->hide();
}

QWidget* MainWindow::buildHeader() {
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("header"));
    header->setAttribute(Qt::WA_StyledBackground, true);
    header->setFixedHeight(style::HEADER_HEIGHT);

    auto* row = new QHBoxLayout(header);
    // 右边只留 8px：窗口按钮要贴着窗口角，像原生标题栏那样。
    row->setContentsMargins(style::GAP_LG, style::GAP_SM, style::GAP_SM, style::GAP_SM);
    row->setSpacing(style::GAP_SM);

    collapse_ = iconButton(header, Icon::ChevronLeft);
    connect(collapse_, &QPushButton::clicked, this, &MainWindow::toggleSidebar);
    row->addWidget(collapse_);

    title_ = new ElidedLabel(header);
    title_->setObjectName(QStringLiteral("appTitle"));
    title_->setMinimumWidth(80);
    title_->setFullText(QString("新会话"));
    row->addWidget(title_, 1);

    status_ = plainLabel(QString("就绪"), style::FS_SM, header, QStringLiteral("statusPill"));
    status_->setProperty("tone", QStringLiteral("muted"));
    status_->setAlignment(Qt::AlignCenter);
    // 定高才像胶囊；跟着顶栏拉伸会变成一块方牌。
    status_->setFixedHeight(style::CONTROL_H_SM);
    row->addWidget(status_, 0, Qt::AlignVCenter);

    controls_ = new WindowControls(header);
    row->addWidget(controls_);
    return header;
}

void MainWindow::connectBackend() {
    connect(backend_->worker(), &BackendWorker::statusChanged, this,
            [this](const QString& text, bool accent) { setStatus(text, accent); });

    connect(backend_->worker(), &BackendWorker::errorOccurred, this, [this](const QString&) {
        setStatus(QString("错误"), false);
    });

    connect(backend_->worker(), &BackendWorker::modelsLoaded, this,
            [this](const QVector<ModelEntry>& models, int selectedIndex) {
                input_ = new InputBar(models, main_);
                connect(input_, &InputBar::sendRequested, this, &MainWindow::onSend);
                connect(input_, &InputBar::cancelRequested, this, [this] {
                    choice_->cancel();
                    backend_->cancel();
                });
                connect(input_, &InputBar::modelPicked, this, [this](int index) {
                    backend_->switchModel(index);
                });
                connect(input_, &InputBar::pickWorkspaceRequested, this, [this] {
                    const QString dir =
                        QFileDialog::getExistingDirectory(this, QString("选择工作目录"));
                    if (!dir.isEmpty()) backend_->setWorkspace(dir);
                });
                connect(input_, &InputBar::openMcpRequested, this, &MainWindow::openDrawer);
                column_->addWidget(input_);
                const int side = sidePadding(columnPad_);
                input_->setHorizontalPadding(side, side);
                if (selectedIndex >= 0 &&
                    selectedIndex < static_cast<int>(models.size())) {
                    input_->setModelLabel(selectedIndex, models.at(selectedIndex).name);
                    input_->setContextUsage(0, models.at(selectedIndex).contextLength);
                }
            });

    connect(backend_->worker(), &BackendWorker::usageChanged, this,
            [this](int used) { input_->setContextUsage(used); });

    connect(backend_->worker(), &BackendWorker::syncModelInfo, this,
            [this](int index, const QString& name, int used, int limit) {
                input_->setModelLabel(index, name);
                input_->setContextUsage(used, limit);
            });
    connect(backend_->worker(), &BackendWorker::workspaceChanged, this,
            [this](const QString& path) { input_->setWorkspace(path); });

    connect(backend_->worker(), &BackendWorker::sessionsLoaded, this,
            [this](const QVector<SessionItem>& loaded) {
                sessions_ = loaded;
                sidebar_->setSessions(sessions_, currentId_);
                showTitle(currentId_);
            });

    connect(backend_->worker(), &BackendWorker::sessionCreated, this,
            [this](qint64 id) { currentId_ = id; });

    connect(backend_->worker(), &BackendWorker::sessionOpened, this,
            [this](qint64 id, const QStringList& questions, const QStringList& answers,
                   const QString& workspace, int usage) {
                if (id != currentId_) return;
                const int count =
                    static_cast<int>(qMin(questions.size(), answers.size()));
                chat_->beginBatch();
                for (int i = 0; i < count; ++i) {
                    chat_->addUser(questions.at(i));
                    chat_->addAssistant(answers.at(i));
                }
                chat_->endBatch();
                input_->setWorkspace(workspace);
                input_->setContextUsage(usage);
                input_->setWaiting(false);
                showTitle(id);
                setStatus(QString("就绪"), false);
            });

    connect(backend_->worker(), &BackendWorker::sessionCleared, this, [this](qint64 id) {
        if (id != currentId_) return;
        chat_->clear();
        input_->setWorkspace(QString());
        input_->setContextUsage(0);
        input_->setWaiting(false);
        setStatus(QString("就绪"), false);
    });

    connect(backend_->worker(), &BackendWorker::turnFinished, this,
            [this](const QString& reply, const QString& error) {
                turnActive_ = false;
                input_->setWaiting(false);
                if (!reply.isEmpty()) {
                    chat_->addAssistant(reply);
                } else if (!error.isEmpty()) {
                    chat_->addAssistant(error);
                }
                setStatus(QString("就绪"), false);
            });

    connect(backend_->worker(), &BackendWorker::compactingStarted, this, [this] {
        setStatus(QString("压缩中"), true);
    });
    connect(backend_->worker(), &BackendWorker::reasoningStarted, this, [this] {
        setStatus(QString("思考中"), true);
    });
    connect(backend_->worker(), &BackendWorker::executingStarted, this, [this] {
        setStatus(QString("执行中"), true);
    });

    connect(backend_->worker(), &BackendWorker::summaryShown, this, [this](const QString& body) {
        chat_->addAssistant(QStringLiteral("> 阶段总结\n\n") + body);
    });

    connect(backend_->worker(), &BackendWorker::serversLoaded, this,
            [this](const QVector<McpEntry>& servers) { drawer_->setServers(servers); });
}

void MainWindow::onSend(const QString& text) {
    if (text.isEmpty()) return;
    chat_->addUser(text);
    input_->setWaiting(true);
    turnActive_ = true;
    backend_->send(text);
}

void MainWindow::selectSession(qint64 id) {
    if (!input_ || id == currentId_ || turnActive_) return; // 运行时禁止切换会话
    currentId_ = id;
    sidebar_->setCurrent(id);
    showTitle(id);
    chat_->clear(false);
    // 等后端把会话上下文装回来再允许发送，避免新消息落进旧上下文。
    input_->setWaiting(true);
    setStatus(QString("加载中"), true);
    backend_->openSession(id);
}

void MainWindow::newSession() {
    if (!input_ || turnActive_) return; // 运行时禁止切换会话
    // 只进空状态：侧栏不动，会话等首轮成功落库后才出现在列表里。
    currentId_ = 0;
    chat_->clear();
    title_->setFullText(QString("新会话"));
    input_->setWaiting(false);
    input_->setWorkspace(QString());
    input_->setContextUsage(0);
    setStatus(QString("就绪"), false);
    backend_->newSession();
    input_->focusInput();
}

void MainWindow::toggleSidebar() {
    sidebarVisible_ = !sidebarVisible_;
    sidebar_->setVisible(sidebarVisible_);
    collapse_->setIcon(icon(sidebarVisible_ ? Icon::ChevronLeft : Icon::ChevronRight,
                            resolveColor(style::TEXT_MUTED),
                            resolveColor(style::TEXT_PRIMARY),
                            resolveColor(style::TEXT_MUTED), 16));
    syncColumnPadding();
}

void MainWindow::setStatus(const QString& text, bool accent) {
    status_->setText(text);
    applyTone(status_, accent ? QStringLiteral("accent") : QStringLiteral("muted"));
}

void MainWindow::showTitle(qint64 id) {
    for (const SessionItem& item : sessions_) {
        if (item.id == id) {
            title_->setFullText(item.title);
            return;
        }
    }
}

void MainWindow::syncColumnPadding() {
    if (width() <= 1) return;
    // 只认标志位：构造期整棵树还没显示，isVisible() 恒为 false，会把侧栏宽度算丢。
    const int sidebar = sidebarVisible_ ? style::SIDEBAR_WIDTH : 0;
    const int available = width() - 2 - sidebar;
    const int pad = qMax(0, available - style::CONTENT_MAX_WIDTH) / 2;
    if (pad == columnPad_) return;
    columnPad_ = pad;
    // 对话区和输入区共用一份留白，两列边界才对得齐。
    const int side = sidePadding(pad);
    chat_->setColumnPadding(side, side);
    if (input_) input_->setHorizontalPadding(side, side);
    choice_->setHorizontalPadding(side, side);
}

void MainWindow::openDrawer() {
    placeDrawer();
    if (drawer_->isVisible()) {
        drawer_->raise();
        return;
    }
    drawer_->move(width(), 1);
    drawer_->show();
    drawer_->raise();
    animateDrawer(width() - drawer_->width() - 1, false);
    drawer_->setFocus();
}

void MainWindow::placeDrawer() {
    if (!drawer_) return;
    drawer_->resize(drawer_->width(), qMax(1, height() - 2));
    if (drawer_->isVisible()) drawer_->move(width() - drawer_->width() - 1, 1);
}

void MainWindow::closeDrawer() {
    if (!drawer_ || !drawer_->isVisible()) return;
    animateDrawer(width(), true);
}

void MainWindow::animateDrawer(int targetX, bool hideWhenDone) {
    if (drawerAnimation_) {
        drawerAnimation_->stop();
        drawerAnimation_->deleteLater();
        drawerAnimation_ = nullptr;
    }
    auto* animation = new QPropertyAnimation(drawer_, "pos", this);
    animation->setDuration(hideWhenDone ? 150 : 190);
    animation->setEasingCurve(hideWhenDone ? QEasingCurve::InCubic : QEasingCurve::OutCubic);
    animation->setStartValue(drawer_->pos());
    animation->setEndValue(QPoint(targetX, drawer_->y()));
    if (hideWhenDone) connect(animation, &QPropertyAnimation::finished, drawer_, &QWidget::hide);
    drawerAnimation_ = animation;
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    FramelessWindow::resizeEvent(event);
    syncColumnPadding();
    if (drawer_ && drawer_->isVisible()) {
        if (drawerAnimation_) drawerAnimation_->stop();
        placeDrawer();
    }
}

void MainWindow::changeEvent(QEvent* event) {
    FramelessWindow::changeEvent(event);
    // 最大化可能来自系统（快捷键、任务栏菜单），不能只在自己点按钮时同步。
    if (event->type() == QEvent::WindowStateChange && controls_) {
        controls_->setMaximized(isMaximized());
    }
}

} // namespace gui

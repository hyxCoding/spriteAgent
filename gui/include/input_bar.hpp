#pragma once

// 输入区：输入框 + 工具条（+ / 工作目录 / 上下文圆环 / 模型 / 发送）。

#include "model_panel.hpp"

#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

class QFrame;
class QLabel;
class QPushButton;

namespace gui {

class ComposerEdit;
class ContextPanel;
class ContextRing;
class Popover;

class InputBar : public QWidget {
    Q_OBJECT
public:
    explicit InputBar(const QVector<ModelEntry>& models, QWidget* parent = nullptr);
    ~InputBar() override;

    void setContextUsage(int used, int limit = 0);
    void setModelLabel(int index, const QString& name);
    void setWorkspace(const QString& path);
    void setWaiting(bool waiting);
    void setHorizontalPadding(int left, int right);
    void focusInput();
    void fill(const QString& text);

signals:
    void sendRequested(const QString& text);
    void cancelRequested();
    void modelPicked(int index);
    void pickWorkspaceRequested();
    void openMcpRequested();

private:
    QWidget* buildComposer();
    QWidget* buildToolbar(QWidget* parent);
    void send();
    void applySendState();

    ComposerEdit* edit_ = nullptr;
    QFrame* card_ = nullptr;
    QLabel* workspace_ = nullptr;
    QPushButton* plus_ = nullptr;
    QPushButton* modelButton_ = nullptr;
    QPushButton* send_ = nullptr;
    ContextRing* ring_ = nullptr;
    QPointer<ContextPanel> contextPanel_;
    QPointer<ModelPanel> modelPanel_;
    QPointer<Popover> menu_;
    int contextLimit_ = 0;
    bool waiting_ = false;
};

} // namespace gui

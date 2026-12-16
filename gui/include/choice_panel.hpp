#pragma once

// 输入框上方的选项面板：Agent 停下来问一道选择题时从输入框上方长出来。
// 底部贴输入框、宽度一致、选项左对齐；不是模态窗，正文照旧看得见。

#include <QString>
#include <QStringList>
#include <QWidget>

class QEventLoop;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace gui {

class ChoicePanel : public QWidget {
    Q_OBJECT
public:
    explicit ChoicePanel(QWidget* parent = nullptr);

    // 显示问题并等待选择：点选项或自定义框回车即返回，取消返回空串。
    QString ask(const QString& question, const QStringList& options);
    // 和输入区套同一份留白，两边宽度才一致。
    void setHorizontalPadding(int left, int right);
    void cancel();

private:
    void fill(const QString& question, const QStringList& options);
    void clearOptions();
    void addOption(const QString& text);
    void syncConfirm();
    void finish(const QString& result);

    QFrame* card_ = nullptr;
    QLabel* question_ = nullptr;
    QLabel* spark_ = nullptr;
    QVBoxLayout* options_ = nullptr;
    QLineEdit* custom_ = nullptr;
    QPushButton* customButton_ = nullptr;
    QPushButton* confirm_ = nullptr;
    QEventLoop* loop_ = nullptr;
    QString result_;
};

} // namespace gui

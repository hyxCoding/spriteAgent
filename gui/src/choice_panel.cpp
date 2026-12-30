#include "choice_panel.hpp"

#include "common.hpp"
#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace gui {

ChoicePanel::ChoicePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("choicePanelHost"));

    auto* outer = new QVBoxLayout(this);
    // 底部留一点，面板才像一张浮在输入区上方的独立卡片。
    outer->setContentsMargins(0, 0, 0, style::GAP_MD);
    outer->setSpacing(0);

    card_ = new QFrame(this);
    card_->setObjectName(QStringLiteral("choicePanel"));
    card_->setAttribute(Qt::WA_StyledBackground, true);
    outer->addWidget(card_);

    auto* body = new QVBoxLayout(card_);
    body->setContentsMargins(style::GAP_XL, style::GAP_LG, style::GAP_XL, style::GAP_LG);
    body->setSpacing(style::GAP_SM + 2);

    question_ = new QLabel(card_);
    question_->setObjectName(QStringLiteral("choiceQuestion"));
    question_->setFont(uiFont(style::FS_MD, true));
    question_->setWordWrap(true);
    question_->setTextFormat(Qt::PlainText);

    auto* head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(style::GAP_SM);
    spark_ = new QLabel(card_);
    spark_->setFixedSize(15, 15);
    head->addWidget(spark_, 0, Qt::AlignTop);
    head->addWidget(question_, 1);
    body->addLayout(head);

    options_ = new QVBoxLayout;
    options_->setContentsMargins(0, 0, 0, 0);
    options_->setSpacing(style::GAP_XS);
    body->addLayout(options_);

    // 自定义按钮与普通选项同款；点击后原地切换成编辑框。
    customButton_ = new QPushButton(QString("自定义"), card_);
    customButton_->setObjectName(QStringLiteral("choice"));
    customButton_->setFont(uiFont(style::FS_BASE));
    customButton_->setFixedHeight(style::LIST_ROW_H);
    customButton_->setCursor(Qt::PointingHandCursor);
    body->addWidget(customButton_);

    custom_ = new QLineEdit(card_);
    custom_->setObjectName(QStringLiteral("choiceCustom"));
    custom_->setFont(uiFont(style::FS_BASE));
    custom_->setPlaceholderText(QString("写一条自己的…"));
    custom_->setFixedHeight(style::LIST_ROW_H);
    custom_->hide();
    body->addWidget(custom_);

    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(0, 0, 0, 0);
    footer->setSpacing(style::GAP_SM);
    footer->addStretch(1);

    confirm_ = new QPushButton(QString("确认"), card_);
    confirm_->setObjectName(QStringLiteral("primary"));
    confirm_->setFixedHeight(style::CONTROL_H_MD);
    confirm_->setCursor(Qt::PointingHandCursor);
    confirm_->setEnabled(false);
    connect(confirm_, &QPushButton::clicked, this, [this] { finish(custom_->text().trimmed()); });
    footer->addWidget(confirm_);
    body->addLayout(footer);

    connect(customButton_, &QPushButton::clicked, this, [this] {
        customButton_->hide();
        custom_->show();
        custom_->setFocus();
        syncConfirm();
    });
    connect(custom_, &QLineEdit::textChanged, this, [this] { syncConfirm(); });
    connect(custom_, &QLineEdit::returnPressed, this, [this] {
        if (confirm_->isEnabled()) finish(custom_->text().trimmed());
    });

    spark_->setPixmap(iconPixmap(Icon::Spark, resolveColor(style::ACCENT), 15));
    hide();
}

QString ChoicePanel::ask(const QString& question, const QStringList& options) {
    if (loop_) return {};
    fill(question, options);
    result_.clear();
    show();
    setFocus();

    QEventLoop loop;
    loop_ = &loop;
    // 关窗时主循环先退，嵌套循环也必须跟着退出，否则进程关不掉。
    const QMetaObject::Connection quitOnExit =
        connect(qApp, &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    loop.exec();
    disconnect(quitOnExit);
    loop_ = nullptr;
    return result_;
}

void ChoicePanel::setHorizontalPadding(int left, int right) {
    QMargins margins = layout()->contentsMargins();
    layout()->setContentsMargins(left, margins.top(), right, margins.bottom());
}

void ChoicePanel::cancel() {
    if (!loop_) return;
    result_.clear();
    hide();
    loop_->quit();
}

void ChoicePanel::fill(const QString& question, const QStringList& options) {
    question_->setText(question);

    clearOptions();
    for (const QString& option : options) addOption(option);

    custom_->clear();
    custom_->hide();
    customButton_->show();
    syncConfirm();
}

void ChoicePanel::clearOptions() {
    while (QLayoutItem* item = options_->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

void ChoicePanel::addOption(const QString& text) {
    auto* button = new QPushButton(text, card_);
    button->setObjectName(QStringLiteral("choice"));
    button->setFont(uiFont(style::FS_BASE));
    button->setFixedHeight(style::LIST_ROW_H);
    button->setCursor(Qt::PointingHandCursor);
    connect(button, &QPushButton::clicked, this, [this, button] {
        finish(button->text());
    });
    options_->addWidget(button);
}

void ChoicePanel::syncConfirm() {
    confirm_->setEnabled(!custom_->isHidden() && !custom_->text().trimmed().isEmpty());
}

void ChoicePanel::finish(const QString& result) {
    if (!loop_) return;
    result_ = result;
    hide();
    loop_->quit();
}

} // namespace gui

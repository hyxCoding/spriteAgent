#include "context_panel.hpp"

#include "style_tokens.hpp"
#include "style.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QVBoxLayout>

#include <cmath>

namespace gui {
namespace {

constexpr int kBarSteps = 1000;
constexpr int kPanelWidth = 352;
constexpr int kPercentFontSize = 30;

} // namespace

ContextPanel::ContextPanel(QWidget* parent) : Popover(parent) {
    setFixedWidth(kPanelWidth);
    auto* body = this->body();

    auto* top = new QHBoxLayout();
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(style::GAP_MD);

    auto* left = new QVBoxLayout();
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(2);
    percent_ = new QLabel(QStringLiteral("—"), this);
    percent_->setObjectName(QStringLiteral("contextPercent"));
    percent_->setFont(uiFont(kPercentFontSize, true));
    left->addWidget(percent_);

    usedLine_ = new QLabel(this);
    usedLine_->setObjectName(QStringLiteral("contextHint"));
    usedLine_->setFont(uiFont(style::FS_XS));
    left->addWidget(usedLine_);
    top->addLayout(left, 1);

    auto* caption = new QLabel(QString("上下文占用"), this);
    caption->setObjectName(QStringLiteral("sectionTitle"));
    caption->setFont(trackedFont(style::FS_SM, 0.3, true));
    caption->setAlignment(Qt::AlignRight | Qt::AlignTop);
    top->addWidget(caption, 0, Qt::AlignTop);
    body->addLayout(top);

    bar_ = new QProgressBar(this);
    bar_->setObjectName(QStringLiteral("contextBar"));
    bar_->setTextVisible(false);
    bar_->setRange(0, kBarSteps);
    bar_->setFixedHeight(6);
    body->addWidget(bar_);
    body->addWidget(hairline(this));

    auto* rows = new QVBoxLayout();
    rows->setContentsMargins(0, 2, 0, 0);
    rows->setSpacing(style::GAP_SM);

    const auto addRow = [&](const QString& name) {
        auto* row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(style::GAP_SM);
        auto* label = new QLabel(name, this);
        label->setObjectName(QStringLiteral("contextLabel"));
        label->setFont(uiFont(style::FS_SM));
        row->addWidget(label);
        row->addStretch(1);
        auto* value = new QLabel(QStringLiteral("—"), this);
        value->setObjectName(QStringLiteral("contextValue"));
        value->setFont(uiFont(style::FS_SM));
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        row->addWidget(value);
        rows->addLayout(row);
        return value;
    };

    windowValue_ = addRow(QString("上下文窗口"));
    usedValue_ = addRow(QString("已使用"));
    leftValue_ = addRow(QString("剩余"));
    body->addLayout(rows);

    hint_ = new QLabel(this);
    hint_->setObjectName(QStringLiteral("contextHint"));
    hint_->setFont(uiFont(style::FS_XS));
    hint_->setWordWrap(true);
    body->addWidget(hint_);

    sync();
}

void ContextPanel::setUsage(std::optional<int> used, int limit) {
    used_ = used;
    limit_ = limit > 0 ? std::optional<int>(limit) : std::nullopt;
    sync();
}

void ContextPanel::sync() {
    const bool hasModel = limit_.has_value();
    const bool hasUsage = used_.has_value();

    percent_->setText(hasModel && hasUsage ? formatContextPercent(*used_, *limit_)
                                           : QStringLiteral("—"));

    if (!hasModel) {
        usedLine_->setText(QString("尚未选择模型"));
        windowValue_->setText(QStringLiteral("—"));
        usedValue_->setText(QStringLiteral("—"));
        leftValue_->setText(QStringLiteral("—"));
        hint_->setText(QString("选择一个模型后即可查看上下文占用。"));
        bar_->setValue(0);
    } else if (!hasUsage) {
        usedLine_->setText(QString("暂无用量"));
        windowValue_->setText(QString("%1 tokens").arg(formatContextLimit(*limit_)));
        usedValue_->setText(QStringLiteral("—"));
        leftValue_->setText(QStringLiteral("—"));
        hint_->setText(QString("发出第一条消息后，这里会显示上下文占用。"));
        bar_->setValue(0);
    } else {
        const int used = *used_;
        const int limit = *limit_;
        usedLine_->setText(formatContextUsage(used, limit));
        windowValue_->setText(QString("%1 tokens").arg(formatContextLimit(limit)));
        usedValue_->setText(QString("%1 tokens").arg(formatContextLimit(used)));
        leftValue_->setText(QString("%1 tokens").arg(formatContextLimit(qMax(limit - used, 0))));
        hint_->setText(QString("按最近一次模型调用的输入 + 输出 token 估算。"));
        bar_->setValue(qMin(kBarSteps, int(std::round(qreal(used) / limit * kBarSteps))));
    }
}

} // namespace gui

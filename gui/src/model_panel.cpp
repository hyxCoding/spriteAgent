#include "model_panel.hpp"

#include "icons.hpp"
#include "style_tokens.hpp"
#include "style.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QVBoxLayout>

#include <functional>

namespace gui {

class ModelRow : public QFrame {
public:
    ModelRow(const ModelEntry& entry, QWidget* parent) : QFrame(parent) {
        setObjectName(QStringLiteral("modelRow"));
        setAttribute(Qt::WA_StyledBackground, true);
        setFixedHeight(style::LIST_ROW_H);
        setCursor(Qt::PointingHandCursor);

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(10, 0, 10, 0);
        row->setSpacing(style::GAP_SM);

        auto* texts = new QVBoxLayout;
        texts->setContentsMargins(0, 0, 0, 0);
        texts->setSpacing(0);
        auto* name = plainLabel(entry.name, style::FS_BASE, this, QStringLiteral("modelName"));
        texts->addWidget(name);
        auto* detail = plainLabel(entry.detail, style::FS_XS, this, QStringLiteral("muted"));
        texts->addWidget(detail);
        row->addLayout(texts, 1);

        check_ = new QLabel(this);
        check_->setFixedSize(14, 14);
        row->addWidget(check_);
    }

    void setSelected(bool selected) {
        applyProperty(this, "selected", selected);
        check_->setPixmap(selected ? iconPixmap(Icon::Check, resolveColor(style::ACCENT), 14)
                                   : QPixmap());
    }

    std::function<void()> onPick;

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onPick) onPick();
        QFrame::mouseReleaseEvent(event);
    }

private:
    QLabel* check_ = nullptr;
};

ModelPanel::ModelPanel(const QVector<ModelEntry>& models, QWidget* parent)
    : Popover(parent, 352) {
    body()->addWidget(sectionTitle(QString("模型"), this));

    auto* list = new QVBoxLayout;
    list->setContentsMargins(0, 0, 0, 0);
    list->setSpacing(2);
    body()->addLayout(list);

    rows_.reserve(models.size());
    for (int i = 0; i < static_cast<int>(models.size()); ++i) {
        auto* row = new ModelRow(models.at(i), this);
        row->onPick = [this, i] {
            emit picked(i);
            hide();
        };
        rows_.append(row);
        list->addWidget(row);
    }

    if (models.isEmpty()) {
        auto* empty =
            plainLabel(QString("还没有配置模型"), style::FS_SM, this, QStringLiteral("muted"));
        empty->setFixedHeight(style::LIST_ROW_H);
        body()->addWidget(empty);
    }
}

void ModelPanel::setSelected(int index) {
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) rows_.at(i)->setSelected(i == index);
}

} // namespace gui

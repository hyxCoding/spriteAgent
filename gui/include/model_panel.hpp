#pragma once

// 模型选择浮层：列表 + 当前项打勾。
// 模型列表加载后不再变化，这里只在创建时建一次行。
// 浮层只管选模型；温度、上下文长度属于模型档案，不混在这里。

#include "common.hpp"

#include <QString>
#include <QVector>

namespace gui {

struct ModelEntry {
    QString name;
    QString detail;
    int contextLength = 128000;
};

class ModelRow;

class ModelPanel : public Popover {
    Q_OBJECT
public:
    ModelPanel(const QVector<ModelEntry>& models, QWidget* parent = nullptr);

    void setSelected(int index);

signals:
    void picked(int index);

private:
    QVector<ModelRow*> rows_;
};

} // namespace gui

#pragma once

// 上下文详情浮层：百分比、进度条、窗口/已用/剩余。

#include "common.hpp"

#include <optional>

class QLabel;
class QProgressBar;

namespace gui {

class ContextPanel : public Popover {
    Q_OBJECT
public:
    explicit ContextPanel(QWidget* parent = nullptr);

    void setUsage(std::optional<int> used, int limit);

private:
    void sync();

    std::optional<int> used_;
    std::optional<int> limit_;
    QLabel* percent_ = nullptr;
    QLabel* usedLine_ = nullptr;
    QProgressBar* bar_ = nullptr;
    QLabel* windowValue_ = nullptr;
    QLabel* usedValue_ = nullptr;
    QLabel* leftValue_ = nullptr;
    QLabel* hint_ = nullptr;
};

} // namespace gui

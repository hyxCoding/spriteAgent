#pragma once

// 手绘图标。原版用 QPainterPath 常量绘制，没有 SVG 资源。

#include <QColor>
#include <QIcon>
#include <QPixmap>

namespace gui {

enum class Icon {
    ChevronLeft,
    ChevronRight,
    ChevronDown,
    Plus,
    ArrowUp,
    Stop,
    Check,
    Circle,
    Close,
    Pencil,
    Trash,
    Spark,
    Globe,
    Minimize,
    Maximize,
    Restore,
};

QPixmap iconPixmap(Icon icon, const QColor& color, int size = 16);
QIcon icon(Icon icon, const QColor& color, int size = 16);
QIcon icon(Icon icon,
           const QColor& color,
           const QColor& active,
           const QColor& disabled,
           int size = 16);
QPixmap logoPixmap(int size = 28);

} // namespace gui
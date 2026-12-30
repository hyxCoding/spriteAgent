#include "icons.hpp"

#include "style.hpp"

#include <QGuiApplication>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>

#include <initializer_list>

namespace gui {
namespace {

constexpr qreal kGrid = 16.0;
constexpr qreal kStroke = 1.5;
constexpr int kDisabledAlpha = 90;

// 图标按屏幕缩放比出图：1x 屏不浪费显存，3x 屏不糊。
qreal iconRatio() {
    const qreal ratio = qGuiApp ? qGuiApp->devicePixelRatio() : 1.0;
    return ratio > 0.0 ? ratio : 1.0;
}

QPixmap blankPixmap(int size) {
    const qreal ratio = iconRatio();
    QPixmap pixmap(qMax(1, qRound(size * ratio)), qMax(1, qRound(size * ratio)));
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    return pixmap;
}

QPen glyphPen(const QColor& color, qreal width) {
    QPen pen(color, width);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    return pen;
}

void polyline(QPainter& painter, std::initializer_list<QPointF> points) {
    QPainterPath path(*points.begin());
    for (auto it = points.begin() + 1; it != points.end(); ++it) path.lineTo(*it);
    painter.drawPath(path);
}

void drawGlyph(QPainter& painter, Icon glyph, const QColor& color) {
    switch (glyph) {
    case Icon::ChevronLeft:
        polyline(painter, {{10, 3.5}, {5.5, 8}, {10, 12.5}});
        break;
    case Icon::ChevronRight:
        polyline(painter, {{6, 3.5}, {10.5, 8}, {6, 12.5}});
        break;
    case Icon::ChevronDown:
        polyline(painter, {{3.5, 6}, {8, 10.5}, {12.5, 6}});
        break;
    case Icon::Plus:
        polyline(painter, {{8, 3.5}, {8, 12.5}});
        polyline(painter, {{3.5, 8}, {12.5, 8}});
        break;
    case Icon::ArrowUp:
        polyline(painter, {{8, 13}, {8, 3.5}});
        polyline(painter, {{3.5, 8}, {8, 3.5}, {12.5, 8}});
        break;
    case Icon::Stop:
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(4.5, 4.5, 7, 7), 1.6, 1.6);
        painter.setBrush(Qt::NoBrush);
        break;
    case Icon::Check:
        polyline(painter, {{3.5, 8.5}, {6.6, 11.6}, {12.5, 4.4}});
        break;
    case Icon::Circle:
        painter.drawEllipse(QPointF(8, 8), 5.2, 5.2);
        break;
    case Icon::Close:
        polyline(painter, {{4.5, 4.5}, {11.5, 11.5}});
        polyline(painter, {{11.5, 4.5}, {4.5, 11.5}});
        break;
    case Icon::Pencil: {
        QPainterPath path(QPointF(3.2, 12.8));
        path.lineTo(4.2, 9.4);
        path.lineTo(10.9, 2.7);
        path.lineTo(13.3, 5.1);
        path.lineTo(6.6, 11.8);
        path.closeSubpath();
        painter.drawPath(path);
        break;
    }
    case Icon::Trash:
        polyline(painter, {{3.2, 4.6}, {12.8, 4.6}});
        polyline(painter, {{6, 4.6}, {6, 2.9}, {10, 2.9}, {10, 4.6}});
        polyline(painter, {{4.4, 4.6}, {5.1, 13.1}, {10.9, 13.1}, {11.6, 4.6}});
        polyline(painter, {{6.7, 7}, {6.7, 10.9}});
        polyline(painter, {{9.3, 7}, {9.3, 10.9}});
        break;
    case Icon::Spark: {
        QPainterPath path(QPointF(8, 2.2));
        path.lineTo(9.5, 6.5);
        path.lineTo(13.8, 8);
        path.lineTo(9.5, 9.5);
        path.lineTo(8, 13.8);
        path.lineTo(6.5, 9.5);
        path.lineTo(2.2, 8);
        path.lineTo(6.5, 6.5);
        path.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawPath(path);
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Icon::Globe:
        painter.drawEllipse(QRectF(2.8, 2.8, 10.4, 10.4));
        painter.drawEllipse(QRectF(5.9, 2.8, 4.2, 10.4));
        polyline(painter, {{2.8, 8}, {13.2, 8}});
        break;
    case Icon::Minimize:
        painter.drawLine(QPointF(4, 8.5), QPointF(12, 8.5));
        break;
    case Icon::Maximize:
        painter.drawRect(QRectF(4, 4, 8, 8));
        break;
    case Icon::Restore:
        painter.drawRect(QRectF(3.5, 5, 7, 7));
        painter.drawRect(QRectF(5.5, 3, 7, 7));
        break;
    }
}

struct GlyphKey {
    Icon glyph;
    QRgb color;
    int size;
    quint32 ratio;

    bool operator==(const GlyphKey& other) const {
        return glyph == other.glyph && color == other.color && size == other.size &&
               ratio == other.ratio;
    }
};

size_t qHash(const GlyphKey& key, size_t seed = 0) {
    return qHashMulti(seed, static_cast<int>(key.glyph), key.color, key.size, key.ratio);
}

} // namespace

QPixmap iconPixmap(Icon glyph, const QColor& color, int size) {
    // 图标会被行控件反复构造，尺寸、颜色、缩放比组合有限，画一次缓存即可。
    static QHash<GlyphKey, QPixmap> cache;
    const GlyphKey key{glyph, color.rgba(), size,
                       static_cast<quint32>(qRound(iconRatio() * 100))};
    if (const auto it = cache.constFind(key); it != cache.constEnd()) return it.value();

    QPixmap pixmap = blankPixmap(size);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(size / kGrid, size / kGrid);
    painter.setPen(glyphPen(color, kStroke));
    painter.setBrush(Qt::NoBrush);
    drawGlyph(painter, glyph, color);
    painter.end();
    cache.insert(key, pixmap);
    return pixmap;
}

QIcon icon(Icon icon, const QColor& color, int size) {
    QColor disabled = color;
    disabled.setAlpha(kDisabledAlpha);
    return gui::icon(icon, color, color, disabled, size);
}

QIcon icon(Icon icon,
           const QColor& color,
           const QColor& active,
           const QColor& disabled,
           int size) {
    QIcon result;
    result.addPixmap(iconPixmap(icon, color, size), QIcon::Normal);
    result.addPixmap(iconPixmap(icon, active, size), QIcon::Active);
    result.addPixmap(iconPixmap(icon, disabled, size), QIcon::Disabled);
    return result;
}

QPixmap logoPixmap(int size) {
    QPixmap pixmap = blankPixmap(size);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

            // 重叠双帧：两帧各 30×30、圆角 9，沿对角线错开 18，交叠 12×12（40%）。
            // 按 64×64 网格设计后整体等比缩放，四周留 8 格余量，与其它手绘图标一致。
    constexpr qreal kSpan = 64.0;
    constexpr qreal kFrame = 30.0;
    constexpr qreal kOffset = 18.0;
    constexpr qreal kRadius = 9.0;
    constexpr qreal kInset = 8.0;

    painter.scale(size / kSpan, size / kSpan);
    const QRectF back(kInset, kInset, kFrame, kFrame);
    const QRectF front(kInset + kOffset, kInset + kOffset, kFrame, kFrame);

            // 后帧：深青，作为参照的那一帧
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#0F4A44")));
    painter.drawRoundedRect(back, kRadius, kRadius);

            // 前帧：亮青，当前帧
    painter.setBrush(QColor(QStringLiteral("#2FB39B")));
    painter.drawRoundedRect(front, kRadius, kRadius);

            // 交叠区：两色叠印后的第三阶深青。不填白 —— 界面背景本身是暖白，
            // 白块看上去像被挖掉一角。用两帧路径求交后填充，边缘仍是矢量。
    QPainterPath backPath;
    backPath.addRoundedRect(back, kRadius, kRadius);
    QPainterPath frontPath;
    frontPath.addRoundedRect(front, kRadius, kRadius);
    painter.setBrush(QColor(QStringLiteral("#186F64")));
    painter.drawPath(backPath.intersected(frontPath));

    painter.end();
    return pixmap;
}

} // namespace gui

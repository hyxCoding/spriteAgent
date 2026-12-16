#pragma once

// 样式装配：令牌 → QSS、字体、QPalette 与富文本配色。
// QSS 不支持变量，整张表在启动时按 style_tokens 生成一次。

#include "style_tokens.hpp"

#include <QColor>
#include <QFont>
#include <QPalette>
#include <QString>

namespace gui {

// 富文本渲染用的具体颜色与字体。
struct Palette {
    QString text;
    QString muted;
    QString accent;
    QString codeFg;
    QString codeBg;
    QString inlineCodeBg;
    QString quoteBar;
    QString quoteBg;
    QString rule;
    QString tableBg;
    QString fontMono;
    int baseSize = style::FS_MD;
    QString tableStripe;
};

QColor resolveColor(const QString& color);

Palette markdownPalette();
QFont uiFont(int size = style::FS_MD, bool bold = false);
QFont monoFont(int size = style::FS_BASE, bool bold = false);
// 标题类文字加一点字距，小字号时更透气。
QFont trackedFont(int size, qreal spacing, bool bold = false);
QPalette applicationPalette();

QString stylesheet();

// 组件按区域拆分的 QSS，最终由 stylesheet() 拼接。
QString baseQss();
QString buttonQss();
QString scrollbarQss();
QString inputQss();
QString containerQss();
QString choiceQss();
QString drawerQss();

} // namespace gui

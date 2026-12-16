#pragma once

// 视觉令牌
// 这是 UI 风格唯一出处：颜色、圆角、间距、字号、控件高度、窗口骨架尺寸。

#include <QString>
#include <QtGlobal>

namespace gui::style {

// ---- 表面
inline const QString BG_APP{QStringLiteral("#F6F6F4")};
inline const QString BG_SIDEBAR{QStringLiteral("#EFEFEC")};
inline const QString BG_CARD{QStringLiteral("#FFFFFF")};
inline const QString BG_INPUT{QStringLiteral("#FFFFFF")};
inline const QString BG_HOVER{QStringLiteral("#E8E8E4")};
inline const QString BG_PRESSED{QStringLiteral("#DDDDD8")};
inline const QString BG_ELEVATED{QStringLiteral("#FFFFFF")};

// ---- 描边
inline const QString BORDER{QStringLiteral("#DEDEDA")};
inline const QString BORDER_SUBTLE{QStringLiteral("#EAEAE6")};

// ---- 文字
inline const QString TEXT_PRIMARY{QStringLiteral("#191917")};
inline const QString TEXT_SECONDARY{QStringLiteral("#575753")};
inline const QString TEXT_MUTED{QStringLiteral("#8C8C86")};
inline const QString TEXT_ON_FILL{QStringLiteral("#FFFFFF")};

// ---- 强调 / 状态
inline const QString ACCENT{QStringLiteral("#3A6DF0")};
inline const QString ACCENT_HOVER{QStringLiteral("#2C5BD8")};
inline const QString ACCENT_SOFT{QStringLiteral("#EDF2FF")};
inline const QString DANGER{QStringLiteral("#C2453E")};
inline const QString DANGER_HOVER{QStringLiteral("#A93A34")};
inline const QString DANGER_SOFT{QStringLiteral("#FBEDEB")};
inline const QString SUCCESS{QStringLiteral("#2E8A5F")};

// ---- 富文本 / 代码
inline const QString CODE_BG{QStringLiteral("#F0F0EC")};
inline const QString CODE_FG{QStringLiteral("#2F2F2C")};
inline const QString INLINE_CODE_BG{QStringLiteral("#E9E9E4")};
inline const QString QUOTE_BAR{QStringLiteral("#C9C9C3")};
inline const QString QUOTE_BG{QStringLiteral("#F1F1ED")};
inline const QString RULE{QStringLiteral("#DDDDD8")};
inline const QString TABLE_BG{QStringLiteral("#F1F1ED")};
inline const QString SELECT_BG{QStringLiteral("#D6E1FD")};

// ---- 组件
inline const QString BUBBLE_USER = ACCENT_SOFT;
inline const QString CHIP_BG{QStringLiteral("#EFEFEC")};
inline const QString CHIP_HOVER{QStringLiteral("#E6E6E2")};
inline const QString CHIP_TEXT{QStringLiteral("#575753")};

// ---- 警告
inline const QString WARNING_TEXT{QStringLiteral("#8A5A0B")};

// ---- 扩展：层次与质感。只做追加，基准数值保持不动。
inline const QString BORDER_STRONG{QStringLiteral("#CFCFC9")};
inline const QString SURFACE_SUNKEN{QStringLiteral("#F2F2EE")};
inline const QString TABLE_STRIPE{QStringLiteral("#F8F8F4")};
inline const QString ACCENT_GRAD_FROM{QStringLiteral("#4E7CF6")};
inline const QString ACCENT_GRAD_TO{QStringLiteral("#2C5BD8")};
inline const QString SCROLL_HANDLE{QStringLiteral("#D3D3CD")};
inline const QString SCROLL_HANDLE_HOVER{QStringLiteral("#B0B0A9")};
inline const QString SIDEBAR_GRAD_TO{QStringLiteral("#E9E9E5")};

// ---- 圆角刻度
inline constexpr int RADIUS_XS = 6;
inline constexpr int RADIUS_SM = 8;
inline constexpr int RADIUS_MD = 10;
inline constexpr int RADIUS_LG = 14;
inline constexpr int RADIUS_XL = 18;
// 胶囊圆角：取「最低那颗药丸的半高」。Qt 只在这个范围内画圆弧，写 999 会
// 直接退回直角；比它矮的控件夹到半高，刚好是正圆。
inline constexpr int RADIUS_PILL = 14;

// ---- 间距刻度（4 的倍数）
inline constexpr int GAP_XS = 4;
inline constexpr int GAP_SM = 8;
inline constexpr int GAP_MD = 12;
inline constexpr int GAP_LG = 16;
inline constexpr int GAP_XL = 24;

// ---- 字号刻度（像素）
inline constexpr int FS_XS = 11;
inline constexpr int FS_SM = 12;
inline constexpr int FS_BASE = 13;
inline constexpr int FS_MD = 18;
inline constexpr int FS_DISPLAY = 30;

// ---- 控件尺寸
inline constexpr int CONTROL_H_SM = 28;
inline constexpr int CONTROL_H_MD = 30;
inline constexpr int ROW_ACTION_H = 24;
inline constexpr int LIST_ROW_H = 36;
inline constexpr int HAIRLINE = 1;
inline constexpr int SWITCH_W = 36;
inline constexpr int SWITCH_H = 20;

// ---- 窗口骨架
inline constexpr int SIDEBAR_WIDTH = 248;
inline constexpr int HEADER_HEIGHT = 56;
inline constexpr int CONTENT_MAX_WIDTH = 980;

inline QString uiFontFamily() {
#if defined(Q_OS_WIN)
    return QStringLiteral("Microsoft YaHei UI");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("PingFang SC");
#else
    return QStringLiteral("Noto Sans CJK SC");
#endif
}

inline QString monoFontFamily() {
#if defined(Q_OS_WIN)
    return QStringLiteral("Consolas");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("Menlo");
#else
    return QStringLiteral("DejaVu Sans Mono");
#endif
}

} // namespace gui::style

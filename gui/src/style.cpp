#include "style.hpp"

#include <QColor>
#include <QFont>
#include <QHash>
#include <QPalette>
#include <QString>

namespace gui {
namespace {

// QSS 变量表：令牌只有一套值，构建一次后复用。
const QHash<QString, QString>& varTable() {
    static const QHash<QString, QString> vars = [] {
        QHash<QString, QString> table;
        table.reserve(64);
        table.insert(QStringLiteral("@bgApp@"), style::BG_APP);
        table.insert(QStringLiteral("@bgSidebar@"), style::BG_SIDEBAR);
        table.insert(QStringLiteral("@bgSidebarTo@"), style::SIDEBAR_GRAD_TO);
        table.insert(QStringLiteral("@bgCard@"), style::BG_CARD);
        table.insert(QStringLiteral("@bgInput@"), style::BG_INPUT);
        table.insert(QStringLiteral("@bgHover@"), style::BG_HOVER);
        table.insert(QStringLiteral("@bgPressed@"), style::BG_PRESSED);
        table.insert(QStringLiteral("@bgElevated@"), style::BG_ELEVATED);
        table.insert(QStringLiteral("@surfaceSunken@"), style::SURFACE_SUNKEN);
        table.insert(QStringLiteral("@border@"), style::BORDER);
        table.insert(QStringLiteral("@borderSubtle@"), style::BORDER_SUBTLE);
        table.insert(QStringLiteral("@borderStrong@"), style::BORDER_STRONG);
        table.insert(QStringLiteral("@text@"), style::TEXT_PRIMARY);
        table.insert(QStringLiteral("@secondary@"), style::TEXT_SECONDARY);
        table.insert(QStringLiteral("@muted@"), style::TEXT_MUTED);
        table.insert(QStringLiteral("@accent@"), style::ACCENT);
        table.insert(QStringLiteral("@accentHover@"), style::ACCENT_HOVER);
        table.insert(QStringLiteral("@accentSoft@"), style::ACCENT_SOFT);
        table.insert(QStringLiteral("@accentGradFrom@"), style::ACCENT_GRAD_FROM);
        table.insert(QStringLiteral("@accentGradTo@"), style::ACCENT_GRAD_TO);
        table.insert(QStringLiteral("@danger@"), style::DANGER);
        table.insert(QStringLiteral("@dangerHover@"), style::DANGER_HOVER);
        table.insert(QStringLiteral("@dangerSoft@"), style::DANGER_SOFT);
        table.insert(QStringLiteral("@success@"), style::SUCCESS);
        table.insert(QStringLiteral("@onFill@"), style::TEXT_ON_FILL);
        table.insert(QStringLiteral("@selectBg@"), style::SELECT_BG);
        table.insert(QStringLiteral("@bubbleUser@"), style::BUBBLE_USER);
        table.insert(QStringLiteral("@chipBg@"), style::CHIP_BG);
        table.insert(QStringLiteral("@chipHover@"), style::CHIP_HOVER);
        table.insert(QStringLiteral("@chipText@"), style::CHIP_TEXT);
        table.insert(QStringLiteral("@scrollHandle@"), style::SCROLL_HANDLE);
        table.insert(QStringLiteral("@scrollHandleHover@"), style::SCROLL_HANDLE_HOVER);
        table.insert(QStringLiteral("@radiusXs@"), QString::number(style::RADIUS_XS));
        table.insert(QStringLiteral("@radiusSm@"), QString::number(style::RADIUS_SM));
        table.insert(QStringLiteral("@radiusMd@"), QString::number(style::RADIUS_MD));
        table.insert(QStringLiteral("@radiusLg@"), QString::number(style::RADIUS_LG));
        table.insert(QStringLiteral("@radiusXl@"), QString::number(style::RADIUS_XL));
        table.insert(QStringLiteral("@radiusPill@"), QString::number(style::RADIUS_PILL));
        table.insert(QStringLiteral("@fontUi@"), style::uiFontFamily());
        return table;
    }();
    return vars;
}

// 单遍扫描替换 @name@ 占位符：整张表只过一遍，不再对每个变量都做一次全文 replace。
QString render(const char* source) {
    const QHash<QString, QString>& vars = varTable();
    const QString text = QString::fromUtf8(source);
    QString result;
    result.reserve(text.size() + 1024);

    int index = 0;
    while (index < text.size()) {
        const int open = text.indexOf(QLatin1Char('@'), index);
        if (open < 0) {
            result += text.mid(index);
            break;
        }
        const int close = text.indexOf(QLatin1Char('@'), open + 1);
        if (close < 0) {
            result += text.mid(index);
            break;
        }
        result += text.mid(index, open - index);
        const QString key = text.mid(open, close - open + 1);
        const auto it = vars.constFind(key);
        result += it == vars.constEnd() ? key : it.value();
        index = close + 1;
    }
    return result;
}

} // namespace

QColor resolveColor(const QString& color) {
    return QColor(color);
}

Palette markdownPalette() {
    return Palette{
        .text = style::TEXT_PRIMARY,
        .muted = style::TEXT_SECONDARY,
        .accent = style::ACCENT,
        .codeFg = style::CODE_FG,
        .codeBg = style::CODE_BG,
        .inlineCodeBg = style::INLINE_CODE_BG,
        .quoteBar = style::QUOTE_BAR,
        .quoteBg = style::QUOTE_BG,
        .rule = style::RULE,
        .tableBg = style::TABLE_BG,
        .fontMono = style::monoFontFamily(),
        .baseSize = style::FS_MD,
        .tableStripe = style::TABLE_STRIPE,
    };
}

QFont uiFont(int size, bool bold) {
    QFont font(style::uiFontFamily());
    font.setPixelSize(size);
    font.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return font;
}

QFont monoFont(int size, bool bold) {
    QFont font(style::monoFontFamily());
    font.setPixelSize(size);
    font.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return font;
}

QFont trackedFont(int size, qreal spacing, bool bold) {
    QFont font = uiFont(size, bold);
    font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
    return font;
}

QPalette applicationPalette() {
    QPalette palette;
    palette.setColor(QPalette::Window, resolveColor(style::BG_APP));
    palette.setColor(QPalette::WindowText, resolveColor(style::TEXT_PRIMARY));
    palette.setColor(QPalette::Base, resolveColor(style::BG_INPUT));
    palette.setColor(QPalette::AlternateBase, resolveColor(style::BG_SIDEBAR));
    palette.setColor(QPalette::Text, resolveColor(style::TEXT_PRIMARY));
    palette.setColor(QPalette::Button, resolveColor(style::CHIP_BG));
    palette.setColor(QPalette::ButtonText, resolveColor(style::TEXT_SECONDARY));
    palette.setColor(QPalette::BrightText, resolveColor(style::DANGER));
    palette.setColor(QPalette::Link, resolveColor(style::ACCENT));
    palette.setColor(QPalette::Highlight, resolveColor(style::ACCENT));
    palette.setColor(QPalette::HighlightedText, resolveColor(style::TEXT_ON_FILL));
    palette.setColor(QPalette::PlaceholderText, resolveColor(style::TEXT_MUTED));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, resolveColor(style::TEXT_MUTED));
    palette.setColor(QPalette::Disabled, QPalette::Text, resolveColor(style::TEXT_MUTED));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, resolveColor(style::TEXT_MUTED));
    return palette;
}

QString stylesheet() {
    return baseQss() + buttonQss() + scrollbarQss() + inputQss() + containerQss() +
           choiceQss() + drawerQss();
}

QString baseQss() {
    return render(R"QSS(
QWidget {
    color: @text@;
    font-family: "@fontUi@";
}
QWidget#appRoot { background-color: @bgApp@; border: 1px solid @borderSubtle@; }
QWidget#mainArea { background-color: @bgApp@; }
QWidget#header {
    background-color: @bgApp@;
    border: none;
    border-bottom: 1px solid @borderSubtle@;
}
QLabel { background: transparent; }
QScrollArea { background: transparent; border: none; }
QWidget#qt_scrollarea_viewport { background: transparent; }

QLabel#appTitle { color: @text@; font-size: 17px; font-weight: 600; }
QLabel#emptyTitle { color: @text@; }
QLabel#emptyHint, QLabel#muted,
QLabel#groupLabel, QLabel#backendLabel, QLabel#sectionTitle {
    color: @muted@;
}
QLabel#sectionTitle { font-size: 11px; font-weight: 600; }
QLabel#groupLabel { font-size: 11px; font-weight: 600; }
QLabel#brandName { color: @text@; font-size: 15px; font-weight: 600; }
QLabel#keyCap {
    background-color: @bgCard@;
    color: @secondary@;
    border: 1px solid @borderSubtle@;
    border-radius: @radiusXs@px;
    padding: 2px 6px;
    font-size: 11px;
}
QLabel#statusPill {
    background-color: transparent;
    color: @muted@;
    border: 1px solid transparent;
    border-radius: @radiusPill@px;
    padding: 3px 10px;
    font-size: 12px;
}
QLabel#statusPill[tone="accent"] {
    background-color: @accentSoft@;
    color: @accent@;
    border-color: @accentSoft@;
}
QLabel#statusPill[tone="muted"] { border-color: @borderSubtle@; }
)QSS");
}

QString buttonQss() {
    return render(R"QSS(
QPushButton {
    background-color: @chipBg@;
    color: @secondary@;
    border: 1px solid transparent;
    border-radius: @radiusSm@px;
    padding: 6px 12px;
}
QPushButton:hover { background-color: @chipHover@; color: @text@; }
QPushButton:pressed { background-color: @bgPressed@; }
QPushButton:disabled { color: @muted@; background-color: @chipBg@; }
QPushButton:focus { border: 1px solid @accent@; }

QPushButton#primary {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 @accentGradFrom@, stop:1 @accentGradTo@);
    color: @onFill@;
    font-weight: 600;
    border: 1px solid transparent;
    border-radius: @radiusSm@px;
    padding: 7px 16px;
}
QPushButton#primary:hover {
    background: @accentHover@;
}
QPushButton#primary:pressed { background: @accent@; }
QPushButton#primary:disabled {
    background: @chipBg@;
    color: @muted@;
}
QPushButton#danger {
    background-color: @danger@;
    color: @onFill@;
    border: none;
    border-radius: @radiusSm@px;
    padding: 6px 14px;
    font-weight: 600;
}
QPushButton#danger:hover { background-color: @dangerHover@; }
QPushButton#ghost {
    background-color: transparent;
    color: @secondary@;
    border: none;
    border-radius: @radiusSm@px;
    padding: 5px 9px;
}
QPushButton#ghost:hover { background-color: @bgHover@; color: @text@; }
QPushButton#ghost:pressed { background-color: @bgPressed@; }
QPushButton#ghost:disabled { background-color: transparent; color: @muted@; }
QPushButton#icon {
    background-color: transparent;
    border: none;
    border-radius: @radiusSm@px;
    padding: 0;
}
QPushButton#icon:hover {
    background-color: @bgHover@;
}
QPushButton#icon:pressed { background-color: @bgPressed@; }
QPushButton#rowAction, QPushButton#rowActionDanger {
    background-color: transparent;
    border: none;
    border-radius: @radiusXs@px;
    padding: 0;
}
QPushButton#rowAction:hover { background-color: @bgHover@; }
QPushButton#rowActionDanger:hover { background-color: @dangerSoft@; }

QPushButton#modelChip {
    background-color: transparent;
    color: @secondary@;
    border: 1px solid transparent;
    border-radius: @radiusSm@px;
    padding: 0 8px;
}
QPushButton#modelChip:hover { background-color: @bgHover@; color: @text@; }
QPushButton#modelChip:pressed { background-color: @bgPressed@; }

QPushButton#sample {
    background-color: @bgCard@;
    color: @secondary@;
    border: 1px solid @borderSubtle@;
    border-radius: @radiusMd@px;
    padding: 0 14px;
    text-align: left;
    font-size: 13px;
}
QPushButton#sample:hover {
    background-color: @bgCard@;
    border-color: @accent@;
    color: @text@;
}
QPushButton#sample:pressed { background-color: @accentSoft@; }

QPushButton#sendButton {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 @accentGradFrom@, stop:1 @accentGradTo@);
    border: none;
    /* 按钮 30x30：圆角写超过半高，Qt 会直接退化成直角，这里正好取 15。 */
    border-radius: 15px;
    padding: 0;
}
QPushButton#sendButton:hover { background: @accentHover@; }
QPushButton#sendButton:pressed { background: @accent@; }

QPushButton#jumpButton {
    background-color: @bgElevated@;
    color: @secondary@;
    border: 1px solid @border@;
    border-radius: @radiusPill@px;
    padding: 5px 12px;
}
QPushButton#jumpButton:hover { background-color: @bgHover@; color: @text@; }

QToolButton#windowButton, QToolButton#closeButton {
    background-color: transparent;
    border: none;
    border-radius: @radiusXs@px;
    padding: 0;
}
QToolButton#windowButton:hover { background-color: @bgHover@; }
QToolButton#closeButton:hover { background-color: @danger@; }
)QSS");
}

QString scrollbarQss() {
    return render(R"QSS(
QScrollBar:vertical { background: transparent; width: 10px; margin: 4px 2px; }
QScrollBar::handle:vertical {
    background: @scrollHandle@;
    border-radius: 3px;
    min-height: 36px;
}
QScrollBar::handle:vertical:hover { background: @scrollHandleHover@; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px 4px; }
QScrollBar::handle:horizontal {
    background: @scrollHandle@;
    border-radius: 3px;
    min-width: 36px;
}
QScrollBar::handle:horizontal:hover { background: @scrollHandleHover@; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; border: none; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)QSS");
}

QString inputQss() {
    return render(R"QSS(
QLineEdit, QTextEdit {
    background-color: @bgInput@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: @radiusSm@px;
    padding: 7px 10px;
    selection-background-color: @selectBg@;
    selection-color: @text@;
}
QLineEdit:hover, QTextEdit:hover { border-color: @borderStrong@; }
QLineEdit:focus, QTextEdit:focus { border-color: @accent@; }
QLineEdit:disabled, QTextEdit:disabled {
    background-color: @chipBg@;
    color: @muted@;
}
QTextEdit#composerEdit {
    background-color: @bgInput@;
    border: none;
    padding: 0;
}

QLineEdit#choiceCustom {
    background-color: @bgCard@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: @radiusMd@px;
    padding: 8px 12px;
}
QLineEdit#choiceCustom:hover, QLineEdit#choiceCustom:focus { border-color: @borderStrong@; }
)QSS");
}

QString containerQss() {
    return render(R"QSS(
QWidget#sidebar {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 @bgSidebar@, stop:1 @bgSidebarTo@);
    border: none;
    border-right: 1px solid @borderSubtle@;
}
QWidget#sidebarHead {
    background: transparent;
    border: none;
    border-bottom: 1px solid @borderSubtle@;
}
QWidget#popover { background: transparent; }
QFrame#popoverCard {
    background-color: @bgCard@;
    border: 1px solid @border@;
    border-radius: @radiusLg@px;
}
QFrame#divider { background-color: @borderSubtle@; border: none; max-height: 1px; }
QWidget#chatContent, QWidget#inputBar { background: transparent; }

QFrame#composerCard {
    background-color: @bgInput@;
    border: 1px solid @border@;
    border-radius: @radiusXl@px;
}
QFrame#composerCard:hover { border-color: @borderStrong@; }
QLabel#workspaceTag {
    background-color: @chipBg@;
    color: @chipText@;
    border-radius: @radiusXs@px;
    padding: 2px 8px;
    font-size: 12px;
}
QLineEdit#sessionRename {
    background-color: @bgInput@;
    border: 1px solid @accent@;
    border-radius: @radiusXs@px;
    padding: 2px 6px;
    font-size: 13px;
}
QLabel#noteStrong { color: @text@; font-weight: 600; }

QFrame#userBubble {
    background-color: @bubbleUser@;
    border: 1px solid @accentSoft@;
    border-radius: @radiusXl@px;
}
QLabel#userBubbleText { color: @text@; }
QTextBrowser#markdown { background: transparent; border: none; padding: 0; }

QFrame#modelRow {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: @radiusSm@px;
}
QFrame#modelRow:hover { background-color: @bgHover@; }
QFrame#modelRow[selected="true"] {
    background-color: @accentSoft@;
    border-color: @accentSoft@;
}
QLabel#modelName { color: @text@; }
QFrame#modelRow[selected="true"] QLabel#modelName { color: @accent@; }

QFrame#sessionRow {
    background-color: transparent;
    border: none;
    border-left: 2px solid transparent;
    border-radius: @radiusMd@px;
}
QFrame#sessionRow:hover { background-color: @bgHover@; }
QFrame#sessionRow[selected="true"] {
    background-color: @accentSoft@;
    border-left: 2px solid @accent@;
}
QLabel#sessionTitle { color: @secondary@; }
QFrame#sessionRow:hover QLabel#sessionTitle,
QFrame#sessionRow[selected="true"] QLabel#sessionTitle { color: @text@; }
QLabel#contextPercent { color: @text@; }
QLabel#contextLabel, QLabel#contextHint { color: @muted@; }
QLabel#contextValue { color: @text@; }
QProgressBar#contextBar {
    background-color: @bgHover@;
    border: none;
    border-radius: 3px;
}
QProgressBar#contextBar::chunk {
    background-color: @accent@;
    border-radius: 3px;
}
)QSS");
}

QString choiceQss() {
    return render(R"QSS(
QFrame#choicePanel {
    background-color: @bgCard@;
    border: 1px solid @border@;
    border-radius: @radiusLg@px;
}
QLabel#choiceQuestion { color: @text@; }
QPushButton#choice {
    background-color: @bgCard@;
    color: @secondary@;
    border: 1px solid @border@;
    border-radius: @radiusMd@px;
    padding: 8px 12px;
    text-align: left;
}
QPushButton#choice:hover {
    background-color: @bgHover@;
    color: @text@;
    border-color: @borderStrong@;
}
)QSS");
}

QString drawerQss() {
    return render(R"QSS(
QFrame#drawer {
    background-color: @bgCard@;
    border: none;
    border-left: 1px solid @border@;
    border-radius: 0;
}
QFrame#drawerHead {
    background-color: @bgCard@;
    border: none;
    border-bottom: 1px solid @borderSubtle@;
}
QLabel#drawerTitle { color: @text@; font-size: 15px; font-weight: 600; }
QLabel#drawerSubtitle { color: @muted@; }
QFrame#drawerRow {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: @radiusMd@px;
}
QFrame#drawerRow:hover { background-color: @surfaceSunken@; border-color: @borderSubtle@; }
QLabel#drawerRowTitle { color: @text@; }
QLabel#drawerRowSub, QLabel#drawerStatus { color: @muted@; }
QLabel#drawerStatus[tone="accent"] { color: @accent@; }
QLabel#drawerStatus[tone="ok"] { color: @success@; }
QLabel#drawerStatus[tone="fail"] { color: @danger@; }
)QSS");
}

} // namespace gui

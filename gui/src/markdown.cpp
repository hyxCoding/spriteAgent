#include "markdown.hpp"

#include "style_tokens.hpp"

#include <QAbstractTextDocumentLayout>
#include <QRegularExpression>
#include <QTextDocument>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace gui {
namespace {

constexpr int kCodeFontDelta = 2;

QString escapeHtml(const QString& text) {
    QString out = text;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    return out;
}

QString inlineFormat(const QString& raw) {
    QString text = escapeHtml(raw);

    // 先把行内代码抽出来，避免强调规则改写代码内容。
    static const QRegularExpression codePattern(QStringLiteral("`([^`]+)`"));
    QStringList codeSpans;
    QString protectedText;
    QRegularExpressionMatchIterator codeIt = codePattern.globalMatch(text);
    int last = 0;
    while (codeIt.hasNext()) {
        const auto match = codeIt.next();
        protectedText += text.mid(last, match.capturedStart() - last);
        protectedText += QStringLiteral("\x01%1\x01").arg(codeSpans.size());
        codeSpans.append(match.captured(1));
        last = match.capturedEnd();
    }
    protectedText += text.mid(last);
    text = protectedText;

    static const QRegularExpression linkPattern(
        QStringLiteral("\\[([^\\]]+)\\]\\(([^)\\s]+)\\)"));
    text.replace(linkPattern, QStringLiteral("<a href=\"\\2\">\\1</a>"));

    static const QRegularExpression boldPattern(QStringLiteral("\\*\\*([^*]+)\\*\\*"));
    text.replace(boldPattern, QStringLiteral("<b>\\1</b>"));
    static const QRegularExpression boldAltPattern(QStringLiteral("__([^_]+)__"));
    text.replace(boldAltPattern, QStringLiteral("<b>\\1</b>"));

    static const QRegularExpression strikePattern(QStringLiteral("~~([^~]+)~~"));
    text.replace(strikePattern, QStringLiteral("<s>\\1</s>"));

    static const QRegularExpression italicPattern(QStringLiteral("(?<!\\*)\\*([^*\\n]+)\\*(?!\\*)"));
    text.replace(italicPattern, QStringLiteral("<i>\\1</i>"));
    static const QRegularExpression italicAltPattern(
        QStringLiteral("(?<![\\w_])_([^_\\n]+)_(?!\\w)"));
    text.replace(italicAltPattern, QStringLiteral("<i>\\1</i>"));

    for (int i = 0; i < codeSpans.size(); ++i) {
        text.replace(QStringLiteral("\x01%1\x01").arg(i),
                     QStringLiteral("<code>%1</code>").arg(escapeHtml(codeSpans.at(i))));
    }
    return text;
}

bool isTableSeparator(const QString& line) {
    static const QRegularExpression pattern(
        QStringLiteral("^\\s*\\|?\\s*:?-{2,}:?\\s*(\\|\\s*:?-{2,}:?\\s*)+\\|?\\s*$"));
    return pattern.match(line).hasMatch();
}

QStringList splitCells(const QString& line) {
    QString text = line.trimmed();
    if (text.startsWith(QLatin1Char('|'))) text.remove(0, 1);
    if (text.endsWith(QLatin1Char('|'))) text.chop(1);
    QStringList cells = text.split(QLatin1Char('|'));
    for (auto& cell : cells) cell = cell.trimmed();
    return cells;
}

bool isFence(const QString& trimmed) {
    return trimmed.startsWith(QStringLiteral("```")) ||
           trimmed.startsWith(QStringLiteral("~~~"));
}

bool isHeading(const QString& trimmed) {
    static const QRegularExpression pattern(QStringLiteral("^#{1,6}\\s+"));
    return pattern.match(trimmed).hasMatch();
}

bool isRule(const QString& trimmed) {
    static const QRegularExpression pattern(QStringLiteral("^\\s*([-*_])(\\s*\\1){2,}\\s*$"));
    return pattern.match(trimmed).hasMatch();
}

bool isQuote(const QString& line) {
    static const QRegularExpression pattern(QStringLiteral("^\\s*>"));
    return pattern.match(line).hasMatch();
}

bool isListItem(const QString& line) {
    static const QRegularExpression unordered(QStringLiteral("^\\s*[-*+]\\s+"));
    static const QRegularExpression ordered(QStringLiteral("^\\s*\\d+[.)]\\s+"));
    return unordered.match(line).hasMatch() || ordered.match(line).hasMatch();
}

bool isBlockStart(const QString& line) {
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty()) return true;
    return isFence(trimmed) || isHeading(trimmed) || isListItem(line) || isQuote(line) ||
           isRule(trimmed);
}

} // namespace

QString markdownToHtml(const QString& markdown) {
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    QString html;
    html.reserve(markdown.size() * 2);
    int index = 0;

    auto flushParagraph = [&html](const QStringList& paragraph) {
        html += QStringLiteral("<p>%1</p>")
                    .arg(inlineFormat(paragraph.join(QLatin1Char(' '))));
    };

    while (index < lines.size()) {
        const QString line = lines.at(index);
        const QString trimmed = line.trimmed();

        if (trimmed.isEmpty()) {
            ++index;
            continue;
        }

        if (isFence(trimmed)) {
            const QString fence = trimmed.left(3);
            ++index;
            QStringList code;
            while (index < lines.size() && !lines.at(index).trimmed().startsWith(fence)) {
                code.append(lines.at(index));
                ++index;
            }
            if (index < lines.size()) ++index;
            // QTextDocument 不支持 block 级 padding，用单元格包一层才能有内边距。
            html += QStringLiteral("<table class=\"block\" width=\"100%\"><QString><td class=\"codeCell\">"
                                   "<pre class=\"code\">%1</pre></td></QString></table>")
                        .arg(escapeHtml(code.join(QLatin1Char('\n'))));
            continue;
        }

        static const QRegularExpression headingPattern(QStringLiteral("^(#{1,6})\\s+(.*)$"));
        if (const auto match = headingPattern.match(trimmed); match.hasMatch()) {
            const int level = static_cast<int>(match.captured(1).size());
            html += QStringLiteral("<h%1>%2</h%1>")
                        .arg(level)
                        .arg(inlineFormat(match.captured(2)));
            ++index;
            continue;
        }

        if (isRule(trimmed)) {
            html += QStringLiteral("<hr/>");
            ++index;
            continue;
        }

        if (line.contains(QLatin1Char('|')) && index + 1 < lines.size() &&
            isTableSeparator(lines.at(index + 1))) {
            const QStringList headers = splitCells(line);
            html += QStringLiteral("<table class=\"data\"><thead><QString>");
            for (const auto& cell : headers) {
                html += QStringLiteral("<th>%1</th>").arg(inlineFormat(cell));
            }
            html += QStringLiteral("</QString></thead><tbody>");
            index += 2;
            int row = 0;
            while (index < lines.size() && lines.at(index).contains(QLatin1Char('|')) &&
                   !lines.at(index).trimmed().isEmpty()) {
                const QStringList cells = splitCells(lines.at(index));
                html += QStringLiteral("<QString class=\"%1\">")
                            .arg(row % 2 == 0 ? QStringLiteral("even") : QStringLiteral("odd"));
                for (int i = 0; i < headers.size(); ++i) {
                    html += QStringLiteral("<td>%1</td>")
                                .arg(inlineFormat(i < cells.size() ? cells.at(i) : QString()));
                }
                html += QStringLiteral("</QString>");
                ++index;
                ++row;
            }
            html += QStringLiteral("</tbody></table>");
            continue;
        }

        static const QRegularExpression quotePattern(QStringLiteral("^\\s*>\\s?"));
        if (quotePattern.match(line).hasMatch()) {
            QStringList quoted;
            while (index < lines.size() && quotePattern.match(lines.at(index)).hasMatch()) {
                QString stripped = lines.at(index);
                stripped.remove(quotePattern);
                quoted.append(stripped);
                ++index;
            }
            html += QStringLiteral("<table class=\"block\" width=\"100%\"><QString>"
                                   "<td class=\"quoteBar\" width=\"4\"></td>"
                                   "<td class=\"quoteBody\" width=\"996\">%1</td></QString></table>")
                        .arg(inlineFormat(quoted.join(QLatin1Char('\n'))));
            continue;
        }

        static const QRegularExpression unorderedPattern(QStringLiteral("^\\s*[-*+]\\s+(.*)$"));
        static const QRegularExpression orderedPattern(QStringLiteral("^\\s*\\d+[.)]\\s+(.*)$"));
        const bool ordered = orderedPattern.match(line).hasMatch();
        if (ordered || unorderedPattern.match(line).hasMatch()) {
            html += ordered ? QStringLiteral("<ol>") : QStringLiteral("<ul>");
            while (index < lines.size()) {
                const QString current = lines.at(index);
                const auto match = ordered ? orderedPattern.match(current)
                                           : unorderedPattern.match(current);
                if (!match.hasMatch()) break;
                html += QStringLiteral("<li>%1</li>").arg(inlineFormat(match.captured(1)));
                ++index;
            }
            html += ordered ? QStringLiteral("</ol>") : QStringLiteral("</ul>");
            continue;
        }

        QStringList paragraph;
        paragraph.append(trimmed);
        ++index;
        while (index < lines.size()) {
            const QString current = lines.at(index);
            if (current.trimmed().isEmpty() || isBlockStart(current)) break;
            paragraph.append(current.trimmed());
            ++index;
        }
        flushParagraph(paragraph);
    }
    return html;
}

QString markdownDocumentCss(const Palette& palette) {
    // QTextDocument 只认 CSS 子集：不用变量表，直接按 token 替换，避免 %10 这类序号错位。
    QString css = QStringLiteral(R"CSS(
p { margin: 0 0 12px 0; line-height: 175%; }
p:last-child { margin-bottom: 0; }
li { margin: 5px 0; line-height: 175%; }
ul, ol { margin: 4px 0 12px 0; -qt-list-indent: 1; }
h1, h2, h3, h4, h5, h6 { color: %text%; margin: 20px 0 8px 0; line-height: 140%; }
h1 { font-size: 23px; } h2 { font-size: 19px; } h3 { font-size: 16px; }
h4 { font-size: 15px; } h5, h6 { font-size: 14px; }
code {
    background-color: %inlineCodeBg%;
    color: %codeFg%;
    font-family: "%fontMono%";
    font-size: %codeSize%px;
    padding: 1px 4px;
}
table.block { border: 0px; margin: 12px 0; }
td.codeCell, td.quoteBar, td.quoteBody { border: 0px; padding: 0px; }
td.codeCell {
    background-color: %codeBg%;
    border: 1px solid %rule%;
    padding: 10px 12px;
}
td.quoteBar { background-color: %quoteBar%; }
td.quoteBody {
    background-color: %quoteBg%;
    padding: 9px 12px;
    color: %secondary%;
}
pre.code {
    background-color: transparent;
    color: %codeFg%;
    font-family: "%fontMono%";
    font-size: %codeSize%px;
    margin: 0px;
    padding: 0px;
    white-space: pre-wrap;
}
a { color: %accent%; text-decoration: none; }
hr { border: none; border-top: 1px solid %rule%; margin: 16px 0; }
table.data { border-collapse: collapse; margin: 10px 0 14px 0; }
table.data th, table.data td { border: 1px solid %rule%; padding: 7px 11px; }
table.data th { background-color: %tableBg%; color: %text%; }
table.data QString.odd { background-color: %tableStripe%; }
)CSS");

    const QVector<QPair<QString, QString>> tokens{
        {QStringLiteral("%text%"), palette.text},
        {QStringLiteral("%accent%"), palette.accent},
        {QStringLiteral("%codeFg%"), palette.codeFg},
        {QStringLiteral("%codeBg%"), palette.codeBg},
        {QStringLiteral("%inlineCodeBg%"), palette.inlineCodeBg},
        {QStringLiteral("%quoteBar%"), palette.quoteBar},
        {QStringLiteral("%secondary%"), palette.muted},
        {QStringLiteral("%quoteBg%"), palette.quoteBg},
        {QStringLiteral("%rule%"), palette.rule},
        {QStringLiteral("%tableBg%"), palette.tableBg},
        {QStringLiteral("%tableStripe%"), palette.tableStripe},
        {QStringLiteral("%fontMono%"), palette.fontMono},
        {QStringLiteral("%codeSize%"), QString::number(palette.baseSize - kCodeFontDelta)},
    };
    for (const auto& token : tokens) css.replace(token.first, token.second);
    return css;
}

MarkdownView::MarkdownView(QWidget* parent) : QTextBrowser(parent) {
    // QTextDocument 没有 body 节点，CSS 的 body 规则匹配不到任何节点；
    // 正文基准字号只能走控件字体，QTextEdit 会把它同步为文档默认字体。
    setFont(uiFont(markdownPalette().baseSize));
    setObjectName(QStringLiteral("markdown"));
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setOpenExternalLinks(false);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setContentsMargins(0, 0, 0, 0);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);

    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
            this, [this](const QSizeF&) { adjustHeight(); });
}

void MarkdownView::setColumnWidth(int pixels) {
    columnWidth_ = qMax(1, pixels);
    if (qRound(document()->textWidth()) == columnWidth_) return;
    adjusting_ = true;
    document()->setTextWidth(columnWidth_);
    adjusting_ = false;
    adjustHeight();
}

void MarkdownView::setMarkdownText(const QString& text) {
    if (markdown_ == text) return;
    markdown_ = text;
    rerender();
}

void MarkdownView::rerender() {
    static const QString css =
        QStringLiteral("<style>%1</style>").arg(markdownDocumentCss(markdownPalette()));
    adjusting_ = true;
    setHtml(css + markdownToHtml(markdown_));
    // 控件尚未显示时视口还是默认尺寸，QTextEdit 会按默认宽度排版；
    // 必须按最终列宽重新排版后再量高度，否则高度会先偏大再被缩回。
    if (columnWidth_ > 0) document()->setTextWidth(columnWidth_);
    adjusting_ = false;
    adjustHeight();
}

void MarkdownView::adjustHeight() {
    if (adjusting_) return;
    adjusting_ = true;
    const int height = std::max(1, static_cast<int>(std::ceil(document()->size().height())) + 2);
    if (minimumHeight() != height || maximumHeight() != height) setFixedHeight(height);
    adjusting_ = false;
}

void MarkdownView::resizeEvent(QResizeEvent* event) {
    QTextBrowser::resizeEvent(event);
    if (event->oldSize().width() != event->size().width()) {
        columnWidth_ = qMax(1, event->size().width());
        if (qRound(document()->textWidth()) != columnWidth_) {
            adjusting_ = true;
            document()->setTextWidth(columnWidth_);
            adjusting_ = false;
        }
        adjustHeight();
    }
}

} // namespace gui

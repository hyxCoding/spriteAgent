#pragma once

// Markdown → HTML → QTextDocument。原 Project 用 markdown-it-py；这里自带一个
// CommonMark 子集渲染器（标题/段落/列表/引用/表格/围栏代码/强调/链接/删除线），
// 输出同样的 HTML，再交给 QTextDocument 的 CSS 子集。

#include "style.hpp"

#include <QTextBrowser>

namespace gui {

QString markdownToHtml(const QString& markdown);
QString markdownDocumentCss(const Palette& palette);

class MarkdownView : public QTextBrowser {
    Q_OBJECT
public:
    explicit MarkdownView(QWidget* parent = nullptr);

    void setColumnWidth(int pixels);
    void setMarkdownText(const QString& text);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void rerender();
    void adjustHeight();

    QString markdown_;
    int columnWidth_ = 0;
    bool adjusting_ = false;
};

} // namespace gui

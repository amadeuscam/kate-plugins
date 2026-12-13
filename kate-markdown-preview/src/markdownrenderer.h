/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include <KSyntaxHighlighting/Theme>

#include <QColor>
#include <QFont>
#include <QPalette>
#include <QString>
#include <QUrl>

class QTextDocument;

namespace KSyntaxHighlighting
{
class Repository;
}

namespace KateMarkdown
{

struct RenderPalette {
    QColor background;
    QColor foreground;
    QColor headingAccent;
    QColor linkColor;
    QColor quoteText;
    QColor quoteBackground;
    QColor codeBackground;
    QColor inlineCodeBackground;
    QColor tableHeaderBackground;
    QColor tableAltRowBackground;
    QColor borderColor;
    bool isDark = false;
};

struct RenderOptions {
    QUrl baseUrl;
    QFont uiFont;
    QFont monoFont;
    KSyntaxHighlighting::Theme theme;
    QPalette fallbackPalette;
    int zoomOffset = 0;
};

class MarkdownRenderer
{
public:
    explicit MarkdownRenderer(KSyntaxHighlighting::Repository &repository);

    static RenderPalette buildPalette(const KSyntaxHighlighting::Theme &theme, const QPalette &fallback);

    void renderInto(QTextDocument *document, const QString &markdown, const RenderOptions &options) const;

    QString exportHtml(const QString &markdown, const RenderOptions &options) const;

private:
    KSyntaxHighlighting::Repository &m_repository;
};

} // namespace KateMarkdown

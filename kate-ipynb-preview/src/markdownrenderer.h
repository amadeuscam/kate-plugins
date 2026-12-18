/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Theme>

#include <QColor>
#include <QFont>
#include <QPalette>
#include <QString>
#include <QUrl>

class QTextCursor;
class QTextDocument;

namespace KSyntaxHighlighting
{
class Format;
class Repository;
class State;
}

namespace KateNotebook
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
    QColor promptInColor;
    QColor promptOutColor;
    QColor successColor;
    QColor warningColor;
    QColor infoColor;
    QColor errorBackground;
    QColor errorForeground;
    QColor stderrBackground;
    QColor stderrForeground;
    QColor ansiColors[8];
    QColor ansiBrightColors[8];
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

class CodeBlockHighlighter final : public KSyntaxHighlighting::AbstractHighlighter
{
public:
    CodeBlockHighlighter(QTextCursor &cursor, const QColor &defaultFg);

    KSyntaxHighlighting::State highlightSegment(int blockPosition,
                                                  int lineOffsetInBlock,
                                                  QStringView lineText,
                                                  const KSyntaxHighlighting::State &state);

protected:
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override;

private:
    QTextCursor &m_cursor;
    QColor m_defaultFg;
    int m_segmentAbsPos = 0;
};

class MarkdownRenderer
{
public:
    explicit MarkdownRenderer(KSyntaxHighlighting::Repository &repository);

    static RenderPalette buildPalette(const KSyntaxHighlighting::Theme &theme, const QPalette &fallback);
    static KSyntaxHighlighting::Definition resolveDefinition(KSyntaxHighlighting::Repository &repo, const QString &rawLang);
    static void styleTablesRecursive(QTextDocument *document, const RenderPalette &pal);

    void renderInto(QTextDocument *document, const QString &markdown, const RenderOptions &options) const;

private:
    KSyntaxHighlighting::Repository &m_repository;
};

} // namespace KateNotebook

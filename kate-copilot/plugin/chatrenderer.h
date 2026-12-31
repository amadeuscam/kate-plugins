#pragma once

#include <KSyntaxHighlighting/Theme>
#include <QColor>
#include <QFont>
#include <QPalette>
#include <QString>
#include <QStringList>

namespace KateCopilotUI
{

struct EditorPalette {
    KSyntaxHighlighting::Theme theme;
    QString themeName;
    QFont monoFont;
    bool isDark = true;

    QColor editorBg;
    QColor editorFg;
    QColor panelBg;
    QColor cardBg;
    QColor inputBg;
    QColor codeBg;
    QColor codeHeaderBg;
    QColor border;
    QColor strongBorder;

    QColor accent;
    QColor accentHover;
    QColor accentSoftBg;
    QColor accentBorder;
    QColor accentText;
    QColor buttonFg;

    QColor userBg;
    QColor userBorder;
    QColor heading1;
    QColor heading2;
    QColor heading3;
    QColor inlineCodeBg;
    QColor inlineCodeFg;
    QColor mutedFg;
    QColor blockquoteBg;
    QColor tableHeaderBg;
    QColor tableStripeBg;

    QColor successFg;
    QColor successBg;
    QColor errorFg;
    QColor errorBg;
    QColor errorBorder;
    QColor scrollbarHandle;
    QColor scrollbarHover;

    static EditorPalette fromEditor(const QPalette &fallbackPalette);
};

QColor blendColors(const QColor &base, const QColor &overlay, qreal ratio);

QString highlightCodeToHtml(const QString &code,
                            const QString &languageHint,
                            const EditorPalette &pal,
                            const QString &fallbackMode = QString());

int findCommittedMarkdownEnd(const QString &markdown, int startOffset = 0);

QString stabilizeStreamingTail(const QString &tailMarkdown);

QString renderThinkingStatusHtml(const EditorPalette &pal,
                                 int animFrame,
                                 const QString &wordStats = QString(),
                                 int turnIndex = -1,
                                 bool expanded = false,
                                 const QString &expandedBody = QString());

QString renderMarkdownToHtml(const QString &markdown,
                             const EditorPalette &pal,
                             QStringList &extractedCodeBlocks,
                             int copiedBlockIndex = -1,
                             const QString &fallbackCodeLanguage = QString(),
                             int turnIndex = -1,
                             bool expandThinking = false,
                             bool isStreaming = false,
                             int animFrame = 0);

} // namespace KateCopilotUI

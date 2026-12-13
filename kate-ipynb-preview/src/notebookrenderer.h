/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "markdownrenderer.h"

#include <QString>

class QTextDocument;

namespace KSyntaxHighlighting
{
class Repository;
}

namespace KateNotebook
{

struct NotebookRenderOptions : public RenderOptions {
    bool showCode = true;
    bool showOutputs = true;
    bool interactiveLinks = true;
    int runningCellIndex = -1;
    int maxImageWidth = 760;
};

struct NotebookRenderResult {
    int cellCount = 0;
    QString language;
    bool validJson = true;
    QString parseError;
};

class NotebookRenderer
{
public:
    explicit NotebookRenderer(KSyntaxHighlighting::Repository &repository);

    NotebookRenderResult renderInto(QTextDocument *document,
                                    const QByteArray &ipynbBytes,
                                    const NotebookRenderOptions &options) const;

    QString exportHtml(const QByteArray &ipynbBytes, const NotebookRenderOptions &options) const;

private:
    KSyntaxHighlighting::Repository &m_repository;
    MarkdownRenderer m_markdownRenderer;
};

} // namespace KateNotebook

/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "cellcodeeditor.h"
#include "markdownrenderer.h"
#include "notebooklsp.h"

#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>

#include <QFont>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QPoint>
#include <QString>
#include <QStringList>

class QLabel;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace KateNotebook
{

class AutoSizedTextBrowser;

class CellCardWidget final : public QFrame
{
    Q_OBJECT

public:
    CellCardWidget(int index,
                   const QJsonObject &cellObj,
                   const QString &notebookLang,
                   KSyntaxHighlighting::Repository &repo,
                   MarkdownRenderer &mdRenderer,
                   const RenderPalette &pal,
                   const KSyntaxHighlighting::Theme &theme,
                   const QFont &uiFont,
                   const QFont &monoFont,
                   int zoomOffset,
                   QWidget *parent = nullptr);

    int index() const { return m_index; }
    void setIndex(int idx);
    QString cellId() const { return m_cellId; }
    QString cellType() const { return m_cellType; }
    QString source() const;
    QJsonObject toJsonObject() const;
    CellCodeEditor *editor() const { return m_editor; }

    void setOutputs(int executionCount, const QJsonArray &outputs, bool hadError = false, qint64 elapsedMs = -1);
    void setStreamingOutputs(const QJsonArray &outputs);
    void clearOutputs();
    void setQueued(bool queued);
    void setRunning(bool running);
    void setActive(bool active);
    void setReadOnly(bool readOnly);
    void setLineNumbersVisible(bool visible);
    void focusEditor();
    void enterMarkdownEditMode();
    void exitMarkdownEditMode();
    void applyTheme(const RenderPalette &pal,
                    const KSyntaxHighlighting::Theme &theme,
                    const QFont &uiFont,
                    const QFont &monoFont,
                    int zoomOffset);
    void showCompletions(const QString &expr, const QStringList &items);
    void showRichCompletions(const QString &expr, const QList<LspCompletionItem> &items);
    void setDiagnostics(const QList<LspDiagnostic> &diagnostics);
    void setSearchHighlights(const QList<QPair<int, int>> &ranges, int activeIndex = -1);
    void showHoverTooltip(const QPoint &globalPos, const QString &text);
    void showSignatureTooltip(const QPoint &globalPos, const QString &text);
    void applyFormattedSource(const QString &formatted);
    int lineCount() const;

Q_SIGNALS:
    void activated(int index);
    void escapePressed(int index);
    void sourceEdited(int index, const QString &newSource);
    void runRequested(int index, bool advanceNext);
    void runAboveRequested(int index);
    void runBelowRequested(int index);
    void clearOutputRequested(int index);
    void changeTypeRequested(int index, const QString &newType);
    void moveRequested(int index, int delta);
    void deleteRequested(int index);
    void addBelowRequested(int index, const QString &cellType);
    void completionRequested(int index, const QString &expr, int line, int column);
    void hoverRequested(int index, int line, int column, const QPoint &globalPos);
    void signatureHelpRequested(int index, int line, int column, const QPoint &globalPos);
    void formatRequested(int index);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void rebuildOutputs();
    void renderMarkdownPreview();
    void updateActiveStyle();
    QString collectPlainOutputText() const;

    enum class RunState {
        Idle,
        Queued,
        Running,
        Success,
        Error,
        Stale,
    };

    int m_index = 0;
    QString m_cellId;
    QString m_cellType;
    QString m_cellLang;
    QJsonObject m_cellObj;
    QString m_source;
    int m_executionCount = -1;
    QJsonArray m_outputs;
    RunState m_runState = RunState::Idle;
    qint64 m_elapsedMs = -1;
    bool m_running = false;
    bool m_active = false;
    bool m_markdownEditing = false;
    bool m_outputsCollapsed = false;

    KSyntaxHighlighting::Repository &m_repo;
    MarkdownRenderer &m_mdRenderer;
    RenderPalette m_pal;
    KSyntaxHighlighting::Theme m_theme;
    QFont m_uiFont;
    QFont m_monoFont;
    int m_zoomOffset = 0;

    QFrame *m_accentBar = nullptr;
    QPushButton *m_runBtn = nullptr;
    QLabel *m_promptLabel = nullptr;
    QLabel *m_execBadge = nullptr;
    QToolButton *m_typeBtn = nullptr;
    QWidget *m_actionsBar = nullptr;
    QToolButton *m_editMdBtn = nullptr;
    CellCodeEditor *m_editor = nullptr;
    KSyntaxHighlighting::SyntaxHighlighter *m_highlighter = nullptr;
    AutoSizedTextBrowser *m_mdPreview = nullptr;
    QWidget *m_outputContainer = nullptr;
    QVBoxLayout *m_outputLayout = nullptr;
};

} // namespace KateNotebook

#pragma once

#include <KTextEditor/Cursor>
#include <KTextEditor/Range>
#include <QFrame>
#include <QPointer>
#include <QString>
#include <QTimer>

class QLabel;
class QLineEdit;
class QPushButton;
class QTextBrowser;
class QToolButton;
class QWidget;

class CopilotClient;

namespace KTextEditor
{
class Document;
class MovingRange;
class View;
}

class InlineEditWidget : public QFrame
{
    Q_OBJECT

public:
    explicit InlineEditWidget(CopilotClient *client, QWidget *parent = nullptr);
    ~InlineEditWidget() override;

    void openForView(KTextEditor::View *view, const QString &workspaceDir = QString(), const QString &initialInstruction = QString());
    void closePanel(bool restoreFocus = true);
    void reposition();
    bool isActiveForView(KTextEditor::View *view) const;

    static QString renderUnifiedDiffHtml(const QString &originalText,
                                         const QString &proposedText,
                                         bool hasSelection,
                                         bool isDark,
                                         int &addedLines,
                                         int &removedLines,
                                         const QString &languageHint = QString(),
                                         int contextLines = -1);

Q_SIGNALS:
    void editAccepted();
    void panelClosed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private Q_SLOTS:
    void onSubmitOrStop();
    void onAcceptClicked();
    void onCopyClicked();
    void onRetryClicked();
    void onEditDelta(const QString &delta);
    void onEditFinished(const QString &cleanedCode);
    void onEditError(const QString &error);

private:
    void clearMovingRange();
    void setStreamingState(bool streaming);
    void updateDiffPreview(bool finalResult);
    void applyThemeStyle();
    static QString stripFencesQuick(const QString &raw);
    static QPair<int, int> effectiveOneBasedLines(const KTextEditor::Range &range);

    CopilotClient *m_client = nullptr;
    QPointer<KTextEditor::View> m_view;
    QPointer<KTextEditor::Document> m_doc;
    QMetaObject::Connection m_viewDestroyedConn;
    QMetaObject::Connection m_docDestroyedConn;
    KTextEditor::MovingRange *m_movingRange = nullptr;

    QString m_workspaceDir;
    QString m_originalText;
    QString m_rawStreamed;
    QString m_proposedCode;
    bool m_hasSelection = false;
    bool m_streaming = false;
    bool m_hasResult = false;
    int m_startLine = 1;
    int m_endLine = 1;

    QLabel *m_titleLabel = nullptr;
    QLabel *m_modelLabel = nullptr;
    QToolButton *m_closeBtn = nullptr;
    QLineEdit *m_instructionEdit = nullptr;
    QPushButton *m_runBtn = nullptr;
    QWidget *m_chipsRow = nullptr;
    QLabel *m_statusLabel = nullptr;
    QTextBrowser *m_diffView = nullptr;
    QWidget *m_actionRow = nullptr;
    QLabel *m_diffStatsLabel = nullptr;
    QPushButton *m_acceptBtn = nullptr;
    QPushButton *m_copyBtn = nullptr;
    QPushButton *m_retryBtn = nullptr;
    QPushButton *m_discardBtn = nullptr;
    QTimer m_previewTimer;
};

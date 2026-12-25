#pragma once

#include "signatureparser.h"

#include <KTextEditor/Cursor>
#include <QFrame>
#include <QPointer>

class QLabel;
class QTextBrowser;
class QToolButton;
class QWidget;

namespace KTextEditor
{
class View;
}

class SignaturePopupWidget : public QFrame
{
    Q_OBJECT

public:
    explicit SignaturePopupWidget(QWidget *parent = nullptr);

    void showSignature(KTextEditor::View *view, const KTextEditor::Cursor &cursor, const SignatureHelpData &data);
    void hidePopup();
    void nextSignature();
    void previousSignature();
    bool isShowingForView(KTextEditor::View *view) const;

private:
    void renderCurrentSignature();
    void reposition();
    void applyThemeStyle();

    QPointer<KTextEditor::View> m_view;
    KTextEditor::Cursor m_cursor = KTextEditor::Cursor::invalid();
    SignatureHelpData m_data;
    int m_sigIndex = 0;

    QWidget *m_overloadRow = nullptr;
    QToolButton *m_prevBtn = nullptr;
    QToolButton *m_nextBtn = nullptr;
    QLabel *m_overloadLabel = nullptr;
    QTextBrowser *m_sigView = nullptr;
    QFrame *m_divider = nullptr;
    QTextBrowser *m_docView = nullptr;
};

#pragma once

#include <KTextEditor/Cursor>
#include <KTextEditor/InlineNote>
#include <KTextEditor/InlineNoteProvider>
#include <KTextEditor/Range>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>

struct GhostSuggestion {
    QString text;
    KTextEditor::Range replaceRange = KTextEditor::Range::invalid();

    bool operator==(const GhostSuggestion &other) const
    {
        return text == other.text && replaceRange == other.replaceRange;
    }
};

class QLabel;

namespace KTextEditor
{
class View;
}

class GhostTextProvider : public KTextEditor::InlineNoteProvider
{
    Q_OBJECT

public:
    explicit GhostTextProvider(QObject *parent = nullptr);
    ~GhostTextProvider() override;

    void setSuggestion(KTextEditor::View *view, const KTextEditor::Cursor &pos, const QString &suggestion);
    void setSuggestion(KTextEditor::View *view, const KTextEditor::Cursor &pos, const GhostSuggestion &suggestion);
    void setSuggestions(KTextEditor::View *view, const KTextEditor::Cursor &pos, const QStringList &candidates);
    void setSuggestions(KTextEditor::View *view, const KTextEditor::Cursor &pos, const QList<GhostSuggestion> &candidates);
    bool advanceByTypedText(KTextEditor::View *view, const KTextEditor::Cursor &newCursor, const QString &typedText);
    void clear();
    void onViewScrolled(KTextEditor::View *view);

    bool nextSuggestion();
    bool previousSuggestion();
    int candidateCount() const { return static_cast<int>(m_candidates.size()); }
    int candidateIndex() const { return m_candidateIndex; }

    bool hasSuggestion() const { return !m_suggestion.isEmpty() && m_view != nullptr && m_pos.isValid(); }
    bool hasSuggestionAt(KTextEditor::View *view, const KTextEditor::Cursor &pos) const;
    bool isAccepting() const { return m_accepting; }
    QString suggestion() const { return m_suggestion; }
    KTextEditor::Range replaceRange() const { return m_replaceRange; }
    KTextEditor::Cursor position() const { return m_pos; }
    KTextEditor::View *targetView() const { return m_view.data(); }

    bool acceptFull();
    bool acceptNextWord();

    // KTextEditor::InlineNoteProvider interface
    QList<int> inlineNotes(int line) const override;
    QSize inlineNoteSize(const KTextEditor::InlineNote &note) const override;
    void paintInlineNote(const KTextEditor::InlineNote &note, QPainter &painter, Qt::LayoutDirection direction) const override;
    void inlineNoteActivated(const KTextEditor::InlineNote &note, Qt::MouseButtons buttons, const QPoint &globalPos) override;

Q_SIGNALS:
    void suggestionAccepted();

private:
    void applyCurrentCandidate();
    void updateDisplayStrings();
    void updateMultilinePopup();
    void hideMultilinePopup();
    void publishGhostState();
    void clearGhostState(KTextEditor::View *view);

    QPointer<KTextEditor::View> m_view;
    QPointer<KTextEditor::View> m_publishedView;
    KTextEditor::Cursor m_pos = KTextEditor::Cursor::invalid();
    QList<GhostSuggestion> m_candidates;
    int m_candidateIndex = 0;

    QString m_suggestion;
    KTextEditor::Range m_replaceRange = KTextEditor::Range::invalid();
    QString m_firstLine;
    QString m_badgeText;
    QString m_extraLinesPreview;
    int m_extraLines = 0;
    int m_popupLineCount = 0;
    bool m_accepting = false;

    QPointer<QLabel> m_popup;
};

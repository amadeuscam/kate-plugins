/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/
#include "keymap.h"

#include <KActionCollection>
#include <KLocalizedString>
#include <KSyntaxHighlighting/Definition>
#include <KTextEditor/Document>
#include <KTextEditor/Message>
#include <KTextEditor/View>

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QWidget>

namespace
{
QAction *terminalAction(QWidget *widget, const QString &name)
{
    for (QAction *action : widget->actions()) {
        if (action->objectName() == name && action->isEnabled()) {
            return action;
        }
    }
    return nullptr;
}

KTextEditor::View *editorView(QWidget *widget)
{
    bool isEditingArea = false;
    for (QWidget *p = widget; p; p = p->parentWidget()) {
        isEditingArea |= p->inherits("KateViewInternal");
        if (auto *view = qobject_cast<KTextEditor::View *>(p)) {
            return isEditingArea ? view : nullptr;
        }
    }
    return nullptr;
}

enum class Target { View, External, BlockComment, SelectLines };

struct Binding {
    Qt::KeyboardModifiers modifiers;
    int key;
    Target target;
    const char *action;
};

constexpr auto Ctrl = Qt::ControlModifier;
constexpr auto Shift = Qt::ShiftModifier;
constexpr auto Alt = Qt::AltModifier;

// Standard VS Code editor shortcuts plus the personal ones, mapped to native Kate actions.
constexpr Binding bindings[] = {
    {Ctrl, Qt::Key_J, Target::View, "edit_find_multicursor_next_occurrence"},
    {Ctrl | Shift, Qt::Key_L, Target::View, "edit_find_multicursor_all_occurrences"},
    {Ctrl, Qt::Key_8, Target::View, "tools_toggle_comment"},
    {Ctrl, Qt::Key_7, Target::BlockComment, nullptr},
    {Shift | Alt, Qt::Key_A, Target::BlockComment, nullptr},
    {Alt, Qt::Key_Up, Target::View, "tools_scripts_moveLinesUp"},
    {Alt, Qt::Key_Down, Target::View, "tools_scripts_moveLinesDown"},
    {Shift | Alt, Qt::Key_Up, Target::View, "tools_scripts_duplicateLinesUp"},
    {Shift | Alt, Qt::Key_Down, Target::View, "tools_scripts_duplicateLinesDown"},
    {Ctrl | Shift, Qt::Key_K, Target::View, "delete_line"},
    {Ctrl, Qt::Key_L, Target::SelectLines, nullptr},
    {Ctrl, Qt::Key_Return, Target::View, "newline_below"},
    {Ctrl, Qt::Key_Enter, Target::View, "newline_below"},
    {Ctrl | Shift, Qt::Key_Return, Target::View, "newline_above"},
    {Ctrl | Shift, Qt::Key_Enter, Target::View, "newline_above"},
    {Ctrl, Qt::Key_BracketRight, Target::View, "tools_indent"},
    {Ctrl, Qt::Key_BracketLeft, Target::View, "tools_unindent"},
    {Ctrl, Qt::Key_H, Target::View, "edit_replace"},
    {Ctrl, Qt::Key_Y, Target::View, "edit_redo"},
    {Alt, Qt::Key_Z, Target::View, "view_dynamic_word_wrap"},
    {Qt::NoModifier, Qt::Key_F12, Target::External, "lspclient_find_definition"},
    {Shift, Qt::Key_F12, Target::External, "lspclient_find_references"},
    {Qt::NoModifier, Qt::Key_F2, Target::External, "lspclient_rename"},
    {Shift | Alt, Qt::Key_F, Target::External, "lspclient_format"},
    {Ctrl, Qt::Key_Period, Target::External, "lspclient_code_action"},
    {Ctrl, Qt::Key_T, Target::External, "lspclient_goto_workspace_symbol"},
    {Ctrl | Shift, Qt::Key_Space, Target::External, "lspclient_signature_help"},
    {Ctrl, Qt::Key_P, Target::External, "view_quick_open"},
    {Ctrl | Shift, Qt::Key_P, Target::External, "open_kcommand_bar"},
};

void reportUnsupported(KTextEditor::Document *doc)
{
    auto *message = new KTextEditor::Message(i18n("This language does not define a block comment."), KTextEditor::Message::Warning);
    message->setAutoHide(5000);
    doc->postMessage(message);
}
}

KeymapFilter::KeymapFilter(QWidget *window, ActionLookup lookup, QObject *parent)
    : QObject(parent)
    , m_window(window)
    , m_lookup(std::move(lookup))
{
    qApp->installEventFilter(this);
}

KeymapFilter::~KeymapFilter()
{
    qApp->removeEventFilter(this);
}

bool KeymapFilter::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress) {
        return false;
    }
    auto *widget = qobject_cast<QWidget *>(watched);
    if (!widget || !m_window || widget->window() != m_window) {
        return false;
    }
    auto *key = static_cast<QKeyEvent *>(event);
    QAction *action = nullptr;
    KTextEditor::View *view = nullptr;
    bool blockComment = false;
    bool selectLines = false;

    if (widget->inherits("Konsole::TerminalDisplay") && key->modifiers() == Qt::ControlModifier) {
        if (key->key() == Qt::Key_C) {
            action = terminalAction(widget, QStringLiteral("edit_copy"));
            if (!action) {
                if (event->type() == QEvent::ShortcutOverride) {
                    key->accept();
                    return true;
                }
                return false;
            }
        } else if (key->key() == Qt::Key_V) {
            action = terminalAction(widget, QStringLiteral("edit_paste"));
        }
    } else if ((view = editorView(widget))) {
        const auto modifiers = key->modifiers() & ~Qt::KeypadModifier;
        const Binding *match = nullptr;
        for (const Binding &binding : bindings) {
            if (binding.modifiers == modifiers && binding.key == key->key()) {
                match = &binding;
                break;
            }
        }
        if (match) {
            switch (match->target) {
            case Target::View:
                action = view->actionCollection()->action(QString::fromLatin1(match->action));
                break;
            case Target::External:
                action = m_lookup ? m_lookup(QString::fromLatin1(match->action)) : nullptr;
                break;
            case Target::BlockComment:
                blockComment = view->document()->isReadWrite();
                break;
            case Target::SelectLines:
                selectLines = true;
                break;
            }
        } else if (key->key() == Qt::Key_R && modifiers == (Ctrl | Shift | Alt)
                   && view->document()->highlightingMode().contains(QStringLiteral("TypeScript"), Qt::CaseInsensitive) && m_lookup) {
            action = m_lookup(QStringLiteral("lspclient_restart_server"));
        }
    }

    if (!blockComment && !selectLines && (!action || !action->isEnabled())) {
        return false;
    }
    key->accept();
    if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) {
        if (blockComment) {
            toggleBlockComment(view);
        } else if (selectLines) {
            this->selectLines(view);
        } else {
            action->trigger();
        }
    }
    return true;
}

void KeymapFilter::toggleBlockComment(KTextEditor::View *view)
{
    auto *doc = view->document();
    const auto position = view->cursorPosition();
    const QString mode = doc->highlightingModeAt(position);
    auto markers = m_repository.definitionForName(mode).multiLineCommentMarker();
    if (mode.compare(QStringLiteral("Python"), Qt::CaseInsensitive) == 0) {
        markers = {QStringLiteral("\"\"\""), QStringLiteral("\"\"\"")};
    }
    if (markers.first.isEmpty() || markers.second.isEmpty()) {
        reportUnsupported(doc);
        return;
    }
    KTextEditor::Range range = view->selectionRange();
    if (!range.isValid() || range.isEmpty()) {
        const QString line = doc->line(position.line());
        int indentation = 0;
        while (indentation < line.size() && line.at(indentation).isSpace()) {
            ++indentation;
        }
        range = KTextEditor::Range(position.line(), indentation, position.line(), line.size());
    }
    const QString selected = doc->text(range);
    QString replacement;
    if (selected.size() >= markers.first.size() + markers.second.size()
        && selected.startsWith(markers.first) && selected.endsWith(markers.second)) {
        replacement = selected.mid(markers.first.size(), selected.size() - markers.first.size() - markers.second.size());
    } else {
        replacement = markers.first + selected + markers.second;
    }

    KTextEditor::Document::EditingTransaction transaction(doc);
    const bool success = doc->replaceText(range, replacement);
    transaction.finish();
    if (!success) {
        auto *message = new KTextEditor::Message(i18n("Could not change the block comment."), KTextEditor::Message::Error);
        doc->postMessage(message);
        return;
    }
    const QStringList lines = replacement.split(QLatin1Char('\n'));
    const auto start = range.start();
    const KTextEditor::Cursor end(start.line() + lines.size() - 1,
                                  lines.size() == 1 ? start.column() + lines.last().size() : lines.last().size());
    view->setSelection(KTextEditor::Range(start, end));
}

void KeymapFilter::selectLines(KTextEditor::View *view)
{
    auto *doc = view->document();
    KTextEditor::Range range = view->selectionRange();
    const auto cursor = view->cursorPosition();
    // A selection ending at a line start is extended through that line, so repeating the shortcut grows it.
    const int first = range.isValid() ? range.start().line() : cursor.line();
    const int last = range.isValid() ? range.end().line() : cursor.line();
    const KTextEditor::Cursor end = last + 1 < doc->lines() ? KTextEditor::Cursor(last + 1, 0)
                                                           : KTextEditor::Cursor(last, doc->lineLength(last));
    view->setSelection(KTextEditor::Range(KTextEditor::Cursor(first, 0), end));
    view->setCursorPosition(end);
}

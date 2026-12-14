/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/
#pragma once

#include <KSyntaxHighlighting/Repository>
#include <QObject>
#include <QPointer>
#include <functional>

class QAction;
class QWidget;
namespace KTextEditor { class View; }

class KeymapFilter final : public QObject
{
public:
    // Finds actions outside the editor view (LSP client, main window) by name.
    using ActionLookup = std::function<QAction *(const QString &)>;
    explicit KeymapFilter(QWidget *window, ActionLookup lookup = {}, QObject *parent = nullptr);
    ~KeymapFilter() override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void toggleBlockComment(KTextEditor::View *view);
    void selectLines(KTextEditor::View *view);

    QPointer<QWidget> m_window;
    ActionLookup m_lookup;
    KSyntaxHighlighting::Repository m_repository;
};

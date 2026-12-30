#pragma once

#include "blameparser.h"

#include <KTextEditor/AbstractAnnotationItemDelegate>
#include <KTextEditor/AnnotationInterface>
#include <QVector>

class BlameAnnotationModel : public KTextEditor::AnnotationModel {
    Q_OBJECT
public:
    explicit BlameAnnotationModel(QObject *parent = nullptr);

    void setLines(const QVector<BlameLine> &lines);
    const BlameLine *lineAt(int line) const;
    int lineCount() const { return m_lines.size(); }

    QVariant data(int line, Qt::ItemDataRole role) const override;

private:
    QVector<BlameLine> m_lines;
};

class BlameHeatmapDelegate : public KTextEditor::AbstractAnnotationItemDelegate {
    Q_OBJECT
public:
    explicit BlameHeatmapDelegate(QObject *parent = nullptr);

    void paint(QPainter *painter,
               const KTextEditor::StyleOptionAnnotationItem &option,
               KTextEditor::AnnotationModel *model,
               int line) const override;

    QSize sizeHint(const KTextEditor::StyleOptionAnnotationItem &option,
                   KTextEditor::AnnotationModel *model,
                   int line) const override;

    bool helpEvent(QHelpEvent *event,
                   KTextEditor::View *view,
                   const KTextEditor::StyleOptionAnnotationItem &option,
                   KTextEditor::AnnotationModel *model,
                   int line) override;

    void hideTooltip(KTextEditor::View *view) override;
};

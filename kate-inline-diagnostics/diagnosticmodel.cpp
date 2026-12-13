#include "diagnosticmodel.h"

#include <KTextEditor/Range>
#include <QAbstractItemModel>
#include <QVariant>

QHash<int, InlineDiagnostic> readDiagnostics(QAbstractItemModel *model, const QUrl &url)
{
    QHash<int, InlineDiagnostic> result;
    if (!model || url.isEmpty()) {
        return result;
    }
    constexpr int rangeRole = Qt::UserRole + 2;
    constexpr int severityRole = Qt::UserRole + 3;
    for (int fileRow = 0; fileRow < model->rowCount(); ++fileRow) {
        const QModelIndex file = model->index(fileRow, 0);
        if (file.data(Qt::UserRole).toUrl() != url) {
            continue;
        }
        for (int row = 0; row < model->rowCount(file); ++row) {
            const QModelIndex index = model->index(row, 0, file);
            if (!(model->flags(index) & Qt::ItemIsEnabled)) {
                continue;
            }
            bool validSeverity = false;
            const int severity = index.data(severityRole).toInt(&validSeverity);
            const auto range = index.data(rangeRole).value<KTextEditor::Range>();
            const QString fullMessage = index.data(Qt::DisplayRole).toString().trimmed();
            const QString message = fullMessage.simplified();
            if (!validSeverity || (severity != 1 && severity != 2) || !range.isValid() || message.isEmpty()) {
                continue;
            }
            QString details = fullMessage;
            for (int childRow = 0; childRow < model->rowCount(index); ++childRow) {
                const QModelIndex child = model->index(childRow, 0, index);
                const QString text = child.data(Qt::DisplayRole).toString().trimmed();
                if (!text.isEmpty()) {
                    details += QLatin1Char('\n') + text;
                }
            }
            auto &item = result[range.start().line()];
            ++item.count;
            if (item.severity == 0 || severity < item.severity) {
                item.severity = severity;
                item.message = message;
                item.details.prepend({details, severity});
            } else {
                item.details.append({details, severity});
            }
        }
    }
    return result;
}

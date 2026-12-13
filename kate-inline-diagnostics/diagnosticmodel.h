#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QUrl>

class QAbstractItemModel;

struct DiagnosticDetail {
    QString message;
    int severity = 0;

    bool operator==(const DiagnosticDetail &other) const
    {
        return message == other.message && severity == other.severity;
    }
};

struct InlineDiagnostic {
    QString message;
    int severity = 0;
    int count = 0;
    QList<DiagnosticDetail> details;

    bool operator==(const InlineDiagnostic &other) const
    {
        return message == other.message && severity == other.severity && count == other.count && details == other.details;
    }
};

QHash<int, InlineDiagnostic> readDiagnostics(QAbstractItemModel *model, const QUrl &url);

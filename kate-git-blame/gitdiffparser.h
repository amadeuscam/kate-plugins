#pragma once

#include <QList>
#include <QString>

struct DiffHighlightSpan {
    int start = 0;
    int length = 0;
};

enum class DiffLineKind {
    Context = 0,
    Added = 1,
    Removed = 2,
};

struct DiffLine {
    DiffLineKind kind = DiffLineKind::Context;
    int oldLine = -1;
    int newLine = -1;
    QString text; // Line content without leading ' ', '+', '-'
    QList<DiffHighlightSpan> wordHighlights;
};

struct DiffHunk {
    int oldStart = 0;
    int oldCount = 0;
    int newStart = 0;
    int newCount = 0;
    QString headerText; // e.g. "class TestProductos:"
    QList<DiffLine> lines;
};

struct DiffFile {
    QString oldPath;
    QString newPath;
    QString displayPath;
    int insertions = 0;
    int deletions = 0;
    bool isBinary = false;
    bool isNewFile = false;
    bool isDeletedFile = false;
    QList<DiffHunk> hunks;
};

struct SplitDiffRow {
    bool hasLeft = false;
    bool hasRight = false;
    DiffLine left;
    DiffLine right;
};

class GitDiffParser {
public:
    static QList<DiffFile> parse(const QString &rawUnifiedDiff);

    // Pair removed/added lines within a hunk into Side-by-Side (Split) rows.
    static QList<SplitDiffRow> buildSplitRows(const DiffHunk &hunk);

    // Compute intra-line changed spans between a removed line and an added line.
    static void computeWordDiff(const QString &oldText,
                                const QString &newText,
                                QList<DiffHighlightSpan> &oldSpans,
                                QList<DiffHighlightSpan> &newSpans);
};

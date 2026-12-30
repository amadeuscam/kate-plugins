#include "gitdiffparser.h"

#include <QRegularExpression>
#include <algorithm>
#include <vector>

namespace {

QString stripDiffPrefix(const QString &p)
{
    if (p == QLatin1String("/dev/null")) {
        return {};
    }
    if (p.startsWith(QLatin1String("a/")) || p.startsWith(QLatin1String("b/"))) {
        return p.mid(2);
    }
    return p;
}

struct Token {
    int start = 0;
    int length = 0;
    QStringView text;
};

QList<Token> tokenizeForWordDiff(const QString &s)
{
    QList<Token> tokens;
    const int n = s.size();
    int i = 0;
    while (i < n) {
        const int start = i;
        const QChar c = s.at(i);
        if (c.isLetterOrNumber() || c == QLatin1Char('_')) {
            while (i < n && (s.at(i).isLetterOrNumber() || s.at(i) == QLatin1Char('_'))) {
                ++i;
            }
        } else if (c.isSpace()) {
            while (i < n && s.at(i).isSpace()) {
                ++i;
            }
        } else {
            ++i;
        }
        tokens.append({start, i - start, QStringView(s).sliced(start, i - start)});
    }
    return tokens;
}

void mergeAdjacentSpans(QList<DiffHighlightSpan> &spans)
{
    if (spans.size() <= 1) {
        return;
    }
    QList<DiffHighlightSpan> merged;
    merged.reserve(spans.size());
    merged.append(spans.first());
    for (int i = 1; i < spans.size(); ++i) {
        auto &last = merged.back();
        if (last.start + last.length == spans.at(i).start) {
            last.length += spans.at(i).length;
        } else {
            merged.append(spans.at(i));
        }
    }
    spans = std::move(merged);
}

void annotateHunkWordDiffs(DiffHunk &hunk)
{
    const int n = hunk.lines.size();
    int i = 0;
    while (i < n) {
        if (hunk.lines.at(i).kind != DiffLineKind::Removed) {
            ++i;
            continue;
        }
        const int remStart = i;
        while (i < n && hunk.lines.at(i).kind == DiffLineKind::Removed) {
            ++i;
        }
        const int remCount = i - remStart;
        const int addStart = i;
        while (i < n && hunk.lines.at(i).kind == DiffLineKind::Added) {
            ++i;
        }
        const int addCount = i - addStart;
        const int paired = std::min(remCount, addCount);
        for (int k = 0; k < paired; ++k) {
            DiffLine &oldL = hunk.lines[remStart + k];
            DiffLine &newL = hunk.lines[addStart + k];
            GitDiffParser::computeWordDiff(oldL.text, newL.text, oldL.wordHighlights, newL.wordHighlights);
        }
    }
}

} // namespace

void GitDiffParser::computeWordDiff(const QString &oldText,
                                    const QString &newText,
                                    QList<DiffHighlightSpan> &oldSpans,
                                    QList<DiffHighlightSpan> &newSpans)
{
    oldSpans.clear();
    newSpans.clear();
    if (oldText == newText || oldText.isEmpty() || newText.isEmpty()) {
        return;
    }

    const QList<Token> a = tokenizeForWordDiff(oldText);
    const QList<Token> b = tokenizeForWordDiff(newText);

    // Trim common prefix and suffix tokens first for O(N) fast path
    int prefix = 0;
    const int minLen = std::min(a.size(), b.size());
    while (prefix < minLen && a.at(prefix).text == b.at(prefix).text) {
        ++prefix;
    }
    int suffix = 0;
    while (suffix < minLen - prefix && a.at(a.size() - 1 - suffix).text == b.at(b.size() - 1 - suffix).text) {
        ++suffix;
    }

    const int aMid = a.size() - prefix - suffix;
    const int bMid = b.size() - prefix - suffix;
    if (aMid <= 0 && bMid <= 0) {
        return;
    }

    // For very long lines, fall back to clean prefix/suffix span highlight
    if (aMid * bMid > 16000) {
        if (aMid > 0) {
            const int s = a.at(prefix).start;
            const int e = a.at(prefix + aMid - 1).start + a.at(prefix + aMid - 1).length;
            oldSpans.append({s, e - s});
        }
        if (bMid > 0) {
            const int s = b.at(prefix).start;
            const int e = b.at(prefix + bMid - 1).start + b.at(prefix + bMid - 1).length;
            newSpans.append({s, e - s});
        }
        return;
    }

    // Standard LCS DP over middle tokens
    std::vector<int> dp((aMid + 1) * (bMid + 1), 0);
    auto at = [&](int r, int c) -> int & { return dp[r * (bMid + 1) + c]; };
    for (int r = aMid - 1; r >= 0; --r) {
        for (int c = bMid - 1; c >= 0; --c) {
            if (a.at(prefix + r).text == b.at(prefix + c).text) {
                at(r, c) = at(r + 1, c + 1) + 1;
            } else {
                at(r, c) = std::max(at(r + 1, c), at(r, c + 1));
            }
        }
    }

    int matchedChars = 0;
    for (int k = 0; k < prefix; ++k) {
        matchedChars += a.at(k).length;
    }
    for (int k = 0; k < suffix; ++k) {
        matchedChars += a.at(a.size() - 1 - k).length;
    }

    int r = 0, c = 0;
    while (r < aMid && c < bMid) {
        if (a.at(prefix + r).text == b.at(prefix + c).text) {
            matchedChars += a.at(prefix + r).length;
            ++r;
            ++c;
        } else if (at(r + 1, c) >= at(r, c + 1)) {
            oldSpans.append({a.at(prefix + r).start, a.at(prefix + r).length});
            ++r;
        } else {
            newSpans.append({b.at(prefix + c).start, b.at(prefix + c).length});
            ++c;
        }
    }
    while (r < aMid) {
        oldSpans.append({a.at(prefix + r).start, a.at(prefix + r).length});
        ++r;
    }
    while (c < bMid) {
        newSpans.append({b.at(prefix + c).start, b.at(prefix + c).length});
        ++c;
    }

    // If lines are almost completely unrelated (<25% shared characters), skip noisy whole-line word highlights
    const int maxChars = std::max(oldText.size(), newText.size());
    if (maxChars > 0 && static_cast<double>(matchedChars) / static_cast<double>(maxChars) < 0.25) {
        oldSpans.clear();
        newSpans.clear();
        return;
    }

    mergeAdjacentSpans(oldSpans);
    mergeAdjacentSpans(newSpans);
}

QList<DiffFile> GitDiffParser::parse(const QString &rawUnifiedDiff)
{
    QList<DiffFile> files;
    if (rawUnifiedDiff.isEmpty()) {
        return files;
    }

    static const QRegularExpression reDiffGit(QStringLiteral(R"(^diff --git a/(.+) b/(.+)$)"));
    static const QRegularExpression reHunk(QStringLiteral(R"(^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@(.*)$)"));

    DiffFile currentFile;
    bool hasFile = false;
    DiffHunk currentHunk;
    bool hasHunk = false;
    int oldLn = 0;
    int newLn = 0;

    auto flushHunk = [&]() {
        if (hasHunk && hasFile) {
            annotateHunkWordDiffs(currentHunk);
            currentFile.hunks.append(std::move(currentHunk));
            currentHunk = DiffHunk{};
            hasHunk = false;
        }
    };
    auto flushFile = [&]() {
        flushHunk();
        if (hasFile) {
            if (currentFile.displayPath.isEmpty()) {
                currentFile.displayPath = !currentFile.newPath.isEmpty() ? currentFile.newPath : currentFile.oldPath;
            }
            files.append(std::move(currentFile));
            currentFile = DiffFile{};
            hasFile = false;
        }
    };

    const QStringList lines = rawUnifiedDiff.split(QLatin1Char('\n'));
    for (int idx = 0; idx < lines.size(); ++idx) {
        QString line = lines.at(idx);
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }

        if (line.startsWith(QLatin1String("diff --git "))) {
            flushFile();
            hasFile = true;
            const auto m = reDiffGit.match(line);
            if (m.hasMatch()) {
                currentFile.oldPath = m.captured(1);
                currentFile.newPath = m.captured(2);
                currentFile.displayPath = currentFile.newPath;
            }
            continue;
        }

        if (line.startsWith(QLatin1String("new file"))) {
            if (hasFile) {
                currentFile.isNewFile = true;
            }
            continue;
        }
        if (line.startsWith(QLatin1String("deleted file"))) {
            if (hasFile) {
                currentFile.isDeletedFile = true;
            }
            continue;
        }
        if (line.startsWith(QLatin1String("Binary files ")) || line.startsWith(QLatin1String("GIT binary patch"))) {
            if (hasFile) {
                currentFile.isBinary = true;
            }
            continue;
        }
        if (line.startsWith(QLatin1String("index ")) || line.startsWith(QLatin1String("old mode "))
            || line.startsWith(QLatin1String("new mode ")) || line.startsWith(QLatin1String("similarity index "))
            || line.startsWith(QLatin1String("rename from ")) || line.startsWith(QLatin1String("rename to "))) {
            continue;
        }

        if (!hasHunk && line.startsWith(QLatin1String("--- "))) {
            if (!hasFile) {
                hasFile = true;
            }
            currentFile.oldPath = stripDiffPrefix(line.mid(4).trimmed());
            continue;
        }
        if (!hasHunk && line.startsWith(QLatin1String("+++ "))) {
            if (!hasFile) {
                hasFile = true;
            }
            currentFile.newPath = stripDiffPrefix(line.mid(4).trimmed());
            currentFile.displayPath = !currentFile.newPath.isEmpty() ? currentFile.newPath : currentFile.oldPath;
            continue;
        }

        if (line.startsWith(QLatin1String("@@ "))) {
            if (!hasFile) {
                hasFile = true;
            }
            flushHunk();
            const auto m = reHunk.match(line);
            if (m.hasMatch()) {
                hasHunk = true;
                currentHunk.oldStart = m.captured(1).toInt();
                currentHunk.oldCount = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
                currentHunk.newStart = m.captured(3).toInt();
                currentHunk.newCount = m.captured(4).isEmpty() ? 1 : m.captured(4).toInt();
                currentHunk.headerText = m.captured(5).trimmed();
                oldLn = currentHunk.oldStart;
                newLn = currentHunk.newStart;
            }
            continue;
        }

        if (!hasHunk) {
            continue;
        }

        if (line.startsWith(QLatin1String("\\ No newline at end of file"))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('+'))) {
            DiffLine dl;
            dl.kind = DiffLineKind::Added;
            dl.oldLine = -1;
            dl.newLine = newLn++;
            dl.text = line.mid(1);
            currentHunk.lines.append(std::move(dl));
            ++currentFile.insertions;
        } else if (line.startsWith(QLatin1Char('-'))) {
            DiffLine dl;
            dl.kind = DiffLineKind::Removed;
            dl.oldLine = oldLn++;
            dl.newLine = -1;
            dl.text = line.mid(1);
            currentHunk.lines.append(std::move(dl));
            ++currentFile.deletions;
        } else if (line.startsWith(QLatin1Char(' '))) {
            DiffLine dl;
            dl.kind = DiffLineKind::Context;
            dl.oldLine = oldLn++;
            dl.newLine = newLn++;
            dl.text = line.mid(1);
            currentHunk.lines.append(std::move(dl));
        } else if (line.isEmpty() && idx + 1 < lines.size()) {
            // Empty context line inside a hunk
            DiffLine dl;
            dl.kind = DiffLineKind::Context;
            dl.oldLine = oldLn++;
            dl.newLine = newLn++;
            currentHunk.lines.append(std::move(dl));
        }
    }

    flushFile();
    return files;
}

QList<SplitDiffRow> GitDiffParser::buildSplitRows(const DiffHunk &hunk)
{
    QList<SplitDiffRow> rows;
    const int n = hunk.lines.size();
    int i = 0;
    while (i < n) {
        if (hunk.lines.at(i).kind == DiffLineKind::Context) {
            SplitDiffRow r;
            r.hasLeft = true;
            r.hasRight = true;
            r.left = hunk.lines.at(i);
            r.right = hunk.lines.at(i);
            rows.append(std::move(r));
            ++i;
            continue;
        }

        QList<DiffLine> removed;
        QList<DiffLine> added;
        while (i < n && hunk.lines.at(i).kind == DiffLineKind::Removed) {
            removed.append(hunk.lines.at(i));
            ++i;
        }
        while (i < n && hunk.lines.at(i).kind == DiffLineKind::Added) {
            added.append(hunk.lines.at(i));
            ++i;
        }
        const int maxBlock = std::max(removed.size(), added.size());
        for (int k = 0; k < maxBlock; ++k) {
            SplitDiffRow r;
            if (k < removed.size()) {
                r.hasLeft = true;
                r.left = removed.at(k);
            }
            if (k < added.size()) {
                r.hasRight = true;
                r.right = added.at(k);
            }
            rows.append(std::move(r));
        }
    }
    return rows;
}

#include "pdfbackend.h"

#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTransform>
#include <QXmlStreamReader>
#include <algorithm>
#include <cmath>

namespace {

bool runProcess(const QString &program,
                const QStringList &args,
                QByteArray *stdoutOut,
                QString *errorOut,
                int timeoutMs = 20000)
{
    QProcess proc;
    proc.start(program, args);
    if (!proc.waitForStarted(4000)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to launch %1 (is poppler-utils installed?)").arg(program);
        }
        return false;
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(1000);
        if (errorOut) {
            *errorOut = QStringLiteral("%1 timed out").arg(program);
        }
        return false;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorOut) {
            const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            *errorOut = err.isEmpty() ? QStringLiteral("%1 failed with exit code %2").arg(program).arg(proc.exitCode()) : err;
        }
        return false;
    }
    if (stdoutOut) {
        *stdoutOut = proc.readAllStandardOutput();
    }
    return true;
}

QSizeF applyRotationToSize(const QSizeF &sz, int rotDeg)
{
    const int r = ((rotDeg % 360) + 360) % 360;
    if (r == 90 || r == 270) {
        return QSizeF(sz.height(), sz.width());
    }
    return sz;
}

} // namespace

bool PdfBackend::isAvailable(QString *missingTool)
{
    for (const char *tool : {"pdfinfo", "pdftoppm", "pdftotext"}) {
        const QString name = QString::fromLatin1(tool);
        if (QStandardPaths::findExecutable(name).isEmpty()) {
            if (missingTool) {
                *missingTool = name;
            }
            return false;
        }
    }
    return true;
}

PdfMetadata PdfBackend::parsePdfInfoOutput(const QString &output, const QString &filePath)
{
    PdfMetadata meta;
    meta.filePath = filePath;
    const QFileInfo fi(filePath);
    if (fi.exists()) {
        meta.fileSizeBytes = fi.size();
    }

    QSizeF defaultSize(595.0, 842.0); // A4 fallback
    QHash<int, QSizeF> perPageSize;
    QHash<int, int> perPageRot;

    static const QRegularExpression reDefaultSize(QStringLiteral(R"(^Page size:\s*([0-9]+(?:\.[0-9]+)?)\s*x\s*([0-9]+(?:\.[0-9]+)?)\s*pts)"),
                                                  QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression rePageSize(QStringLiteral(R"(^Page\s+(\d+)\s+size:\s*([0-9]+(?:\.[0-9]+)?)\s*x\s*([0-9]+(?:\.[0-9]+)?)\s*pts)"),
                                               QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression rePageRot(QStringLiteral(R"(^Page\s+(\d+)\s+rot:\s*(-?\d+))"),
                                              QRegularExpression::CaseInsensitiveOption);

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        if (line.startsWith(QLatin1String("Pages:"))) {
            meta.pageCount = line.mid(6).trimmed().toInt();
        } else if (line.startsWith(QLatin1String("Title:"))) {
            meta.title = line.mid(6).trimmed();
        } else if (line.startsWith(QLatin1String("Author:"))) {
            meta.author = line.mid(7).trimmed();
        } else if (line.startsWith(QLatin1String("Subject:"))) {
            meta.subject = line.mid(8).trimmed();
        } else if (line.startsWith(QLatin1String("Creator:"))) {
            meta.creator = line.mid(8).trimmed();
        } else {
            const auto mPage = rePageSize.match(line);
            if (mPage.hasMatch()) {
                const int p = mPage.captured(1).toInt();
                const double w = mPage.captured(2).toDouble();
                const double h = mPage.captured(3).toDouble();
                if (p >= 1 && w > 1.0 && h > 1.0) {
                    perPageSize.insert(p, QSizeF(w, h));
                }
                continue;
            }
            const auto mRot = rePageRot.match(line);
            if (mRot.hasMatch()) {
                const int p = mRot.captured(1).toInt();
                const int rot = mRot.captured(2).toInt();
                if (p >= 1) {
                    perPageRot.insert(p, rot);
                }
                continue;
            }
            const auto mDef = reDefaultSize.match(line);
            if (mDef.hasMatch()) {
                const double w = mDef.captured(1).toDouble();
                const double h = mDef.captured(2).toDouble();
                if (w > 1.0 && h > 1.0) {
                    defaultSize = QSizeF(w, h);
                }
            }
        }
    }

    if (meta.pageCount <= 0) {
        meta.valid = false;
        meta.error = QStringLiteral("PDF contains no readable pages.");
        return meta;
    }

    meta.pageSizesPts.reserve(meta.pageCount);
    for (int p = 1; p <= meta.pageCount; ++p) {
        QSizeF sz = perPageSize.value(p, defaultSize);
        const int rot = perPageRot.value(p, 0);
        // pdfinfo reports unrotated MediaBox width x height; pdftoppm outputs rotated dimensions.
        sz = applyRotationToSize(sz, rot);
        meta.pageSizesPts.append(sz);
    }

    meta.valid = true;
    return meta;
}

PdfMetadata PdfBackend::loadMetadata(const QString &filePath)
{
    PdfMetadata meta;
    meta.filePath = filePath;

    if (!QFileInfo::exists(filePath)) {
        meta.error = QStringLiteral("File not found: %1").arg(filePath);
        return meta;
    }

    QString missing;
    if (!isAvailable(&missing)) {
        meta.error = QStringLiteral("Missing required tool '%1'. Install 'poppler-utils'.").arg(missing);
        return meta;
    }

    QByteArray out;
    QString err;
    // Query first pass for page count + metadata
    if (!runProcess(QStringLiteral("pdfinfo"), {filePath}, &out, &err, 10000)) {
        meta.error = err;
        return meta;
    }
    meta = parsePdfInfoOutput(QString::fromUtf8(out), filePath);
    if (!meta.valid) {
        return meta;
    }

    // For multi-page PDFs (up to 400 pages), query per-page sizes & rotations in one fast call
    if (meta.pageCount > 1 && meta.pageCount <= 400) {
        QByteArray detailOut;
        QString detailErr;
        if (runProcess(QStringLiteral("pdfinfo"),
                       {QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"), QString::number(meta.pageCount), filePath},
                       &detailOut,
                       &detailErr,
                       15000)) {
            PdfMetadata detailed = parsePdfInfoOutput(QString::fromUtf8(detailOut), filePath);
            if (detailed.valid) {
                meta = detailed;
            }
        }
    }
    return meta;
}

void PdfBackend::applyDarkReadingFilter(QImage &image)
{
    if (image.isNull()) {
        return;
    }
    if (image.format() != QImage::Format_ARGB32 && image.format() != QImage::Format_RGB32) {
        image = image.convertToFormat(QImage::Format_ARGB32);
    }
    // Soft dark-mode inversion: white (#ffffff) -> deep slate (#161b22), black (#000000) -> soft off-white (#e6edf3)
    const int h = image.height();
    const int w = image.width();
    for (int y = 0; y < h; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb px = row[x];
            const int a = qAlpha(px);
            const int r = 255 - qRed(px);
            const int g = 255 - qGreen(px);
            const int b = 255 - qBlue(px);
            // Remap [0..255] -> [20..234] with a subtle cool slate tint on near-black background
            const int nr = 20 + (r * 212) / 255;
            const int ng = 24 + (g * 211) / 255;
            const int nb = 30 + (b * 209) / 255;
            row[x] = qRgba(nr, ng, nb, a);
        }
    }
}

QImage PdfBackend::renderPage(const QString &filePath,
                              int pageIndex,
                              double dpi,
                              int rotationDeg,
                              bool darkInvert,
                              QString *errorOut)
{
    const int oneBased = pageIndex + 1;
    const double clampedDpi = qBound(36.0, dpi, 400.0);

    QByteArray pngBytes;
    const QStringList args = {
        QStringLiteral("-png"),
        QStringLiteral("-r"),
        QString::number(clampedDpi, 'f', 1),
        QStringLiteral("-f"),
        QString::number(oneBased),
        QStringLiteral("-l"),
        QString::number(oneBased),
        QStringLiteral("-singlefile"),
        filePath,
    };
    if (!runProcess(QStringLiteral("pdftoppm"), args, &pngBytes, errorOut, 25000)) {
        return {};
    }

    QImage img;
    if (!img.loadFromData(pngBytes, "PNG")) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to decode PNG output for page %1").arg(oneBased);
        }
        return {};
    }

    const int rot = ((rotationDeg % 360) + 360) % 360;
    if (rot != 0) {
        QTransform tf;
        tf.rotate(rot);
        img = img.transformed(tf, Qt::SmoothTransformation);
    }

    if (darkInvert) {
        applyDarkReadingFilter(img);
    }
    return img;
}

QImage PdfBackend::renderThumbnail(const QString &filePath, int pageIndex, int maxDimPx, int rotationDeg)
{
    const int oneBased = pageIndex + 1;
    const int scaleTo = qBound(64, maxDimPx, 320);

    QByteArray pngBytes;
    const QStringList args = {
        QStringLiteral("-png"),
        QStringLiteral("-scale-to"),
        QString::number(scaleTo),
        QStringLiteral("-f"),
        QString::number(oneBased),
        QStringLiteral("-l"),
        QString::number(oneBased),
        QStringLiteral("-singlefile"),
        filePath,
    };
    if (!runProcess(QStringLiteral("pdftoppm"), args, &pngBytes, nullptr, 15000)) {
        return {};
    }

    QImage img;
    if (!img.loadFromData(pngBytes, "PNG")) {
        return {};
    }
    const int rot = ((rotationDeg % 360) + 360) % 360;
    if (rot != 0) {
        QTransform tf;
        tf.rotate(rot);
        img = img.transformed(tf, Qt::SmoothTransformation);
    }
    return img;
}

QList<PdfPageText> PdfBackend::parseBBoxXml(const QByteArray &xmlData)
{
    QList<PdfPageText> pages;
    if (xmlData.isEmpty()) {
        return pages;
    }

    QXmlStreamReader xml(xmlData);
    PdfPageText currentPage;
    bool inPage = false;

    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const QStringView name = xml.name();
            if (name == QLatin1String("page")) {
                currentPage = PdfPageText{};
                const auto attrs = xml.attributes();
                currentPage.pageSizePts = QSizeF(attrs.value(QLatin1String("width")).toDouble(),
                                                 attrs.value(QLatin1String("height")).toDouble());
                inPage = true;
            } else if (inPage && name == QLatin1String("word")) {
                const auto attrs = xml.attributes();
                const double xMin = attrs.value(QLatin1String("xMin")).toDouble();
                const double yMin = attrs.value(QLatin1String("yMin")).toDouble();
                const double xMax = attrs.value(QLatin1String("xMax")).toDouble();
                const double yMax = attrs.value(QLatin1String("yMax")).toDouble();
                const QString wordText = xml.readElementText();
                if (!wordText.isEmpty() && xMax > xMin && yMax > yMin) {
                    currentPage.words.append({wordText, QRectF(xMin, yMin, xMax - xMin, yMax - yMin)});
                }
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("page") && inPage) {
            pages.append(std::move(currentPage));
            inPage = false;
        }
    }
    return pages;
}

QList<PdfPageText> PdfBackend::extractWordBoxes(const QString &filePath)
{
    QByteArray xmlOut;
    if (!runProcess(QStringLiteral("pdftotext"), {QStringLiteral("-bbox"), filePath, QStringLiteral("-")}, &xmlOut, nullptr, 30000)) {
        return {};
    }
    return parseBBoxXml(xmlOut);
}

QList<PdfSearchMatch> PdfBackend::searchMatches(const QList<PdfPageText> &pages, const QString &query)
{
    QList<PdfSearchMatch> matches;
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        return matches;
    }

    const QStringList tokens = trimmed.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tokens.isEmpty()) {
        return matches;
    }

    for (int pageIdx = 0; pageIdx < pages.size(); ++pageIdx) {
        const auto &words = pages.at(pageIdx).words;
        if (tokens.size() == 1) {
            const QString needle = tokens.first();
            for (const PdfWordBox &wb : words) {
                if (wb.text.contains(needle, Qt::CaseInsensitive)) {
                    PdfSearchMatch m;
                    m.pageIndex = pageIdx;
                    m.rectsPts.append(wb.rectPts);
                    matches.append(m);
                }
            }
        } else {
            const int n = tokens.size();
            for (int i = 0; i + n <= words.size(); ++i) {
                bool ok = true;
                for (int j = 0; j < n; ++j) {
                    const QString &w = words.at(i + j).text;
                    const QString &t = tokens.at(j);
                    if (j == 0) {
                        if (!w.endsWith(t, Qt::CaseInsensitive) && !w.contains(t, Qt::CaseInsensitive)) {
                            ok = false;
                            break;
                        }
                    } else if (j == n - 1) {
                        if (!w.startsWith(t, Qt::CaseInsensitive) && !w.contains(t, Qt::CaseInsensitive)) {
                            ok = false;
                            break;
                        }
                    } else {
                        if (w.compare(t, Qt::CaseInsensitive) != 0) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok) {
                    PdfSearchMatch m;
                    m.pageIndex = pageIdx;
                    for (int j = 0; j < n; ++j) {
                        m.rectsPts.append(words.at(i + j).rectPts);
                    }
                    matches.append(m);
                }
            }
        }
    }
    return matches;
}

QString PdfBackend::pagePlainText(const PdfPageText &page)
{
    if (page.words.isEmpty()) {
        return {};
    }
    QString out;
    double lastMidY = page.words.first().rectPts.center().y();
    double lastLineH = std::max(8.0, page.words.first().rectPts.height());
    for (int i = 0; i < page.words.size(); ++i) {
        const PdfWordBox &wb = page.words.at(i);
        const double midY = wb.rectPts.center().y();
        if (i > 0) {
            if (std::abs(midY - lastMidY) > lastLineH * 0.65) {
                out.append(QLatin1Char('\n'));
            } else {
                out.append(QLatin1Char(' '));
            }
        }
        out.append(wb.text);
        lastMidY = midY;
        lastLineH = std::max(8.0, wb.rectPts.height());
    }
    return out;
}

QString PdfBackend::selectedPlainText(const PdfPageText &page, const QRectF &selectionPts)
{
    if (!selectionPts.isValid() || page.words.isEmpty()) {
        return {};
    }
    PdfPageText subset;
    subset.pageSizePts = page.pageSizePts;
    for (const PdfWordBox &wb : page.words) {
        if (wb.rectPts.intersects(selectionPts)) {
            subset.words.append(wb);
        }
    }
    return pagePlainText(subset);
}

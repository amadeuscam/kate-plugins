#pragma once

#include <QImage>
#include <QList>
#include <QRectF>
#include <QSizeF>
#include <QString>

struct PdfWordBox {
    QString text;
    QRectF rectPts; // Bounding box in PDF points (72 DPI), origin top-left
};

struct PdfPageText {
    QSizeF pageSizePts;
    QList<PdfWordBox> words;
};

struct PdfSearchMatch {
    int pageIndex = 0; // 0-based
    QList<QRectF> rectsPts;
};

struct PdfMetadata {
    bool valid = false;
    QString error;
    QString filePath;
    QString title;
    QString author;
    QString subject;
    QString creator;
    int pageCount = 0;
    QList<QSizeF> pageSizesPts; // 0-based index, dimensions in PDF points (72 DPI)
    qint64 fileSizeBytes = 0;
};

class PdfBackend {
public:
    static bool isAvailable(QString *missingTool = nullptr);

    // Synchronous helpers (designed to be called from worker threads via QtConcurrent / QThreadPool).
    static PdfMetadata loadMetadata(const QString &filePath);
    static PdfMetadata parsePdfInfoOutput(const QString &output, const QString &filePath);

    static QImage renderPage(const QString &filePath,
                             int pageIndex,
                             double dpi,
                             int rotationDeg = 0,
                             bool darkInvert = false,
                             QString *errorOut = nullptr);

    static QImage renderThumbnail(const QString &filePath,
                                  int pageIndex,
                                  int maxDimPx = 150,
                                  int rotationDeg = 0);

    static QList<PdfPageText> extractWordBoxes(const QString &filePath);
    static QList<PdfPageText> parseBBoxXml(const QByteArray &xmlData);

    static QList<PdfSearchMatch> searchMatches(const QList<PdfPageText> &pages, const QString &query);
    static QString pagePlainText(const PdfPageText &page);
    static QString selectedPlainText(const PdfPageText &page, const QRectF &selectionPts);

    // Apply dark reading mode transformation (invert luminance while preserving hue reasonably).
    static void applyDarkReadingFilter(QImage &image);
};

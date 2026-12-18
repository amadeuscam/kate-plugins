/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "markdownrenderer.h"

#include <QColor>
#include <QImage>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>

class QTextCharFormat;
class QTextCursor;

namespace KateNotebook
{

QString joinJsonText(const QJsonValue &val, const QString &lineSeparator = QString());
QJsonArray splitToJsonLines(const QString &source);
QString normalizeCarriageReturns(const QString &input);
QColor ansiStandardColor(int code, bool bright, const RenderPalette &pal);

void insertAnsiText(QTextCursor &cursor,
                    const QString &rawText,
                    const QTextCharFormat &baseFmt,
                    const RenderPalette &pal);

QString ansiToHtml(const QString &raw, const QColor &defaultFg, const RenderPalette &pal);

QImage decodeMimeImage(const QString &mime, const QJsonValue &val);
QString sanitizeOutputHtml(QString html, const RenderPalette &pal);

} // namespace KateNotebook

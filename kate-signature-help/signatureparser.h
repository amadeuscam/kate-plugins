#pragma once

#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>

struct ParamInfo {
    int labelStart = -1;
    int labelEnd = -1;
    QString labelText;
    QString name;
    QString doc;
};

struct SignatureInfo {
    QString label;
    QString doc;
    QString summaryDoc;
    QMap<QString, QString> parsedParamDocs;
    QList<ParamInfo> params;
    int activeParam = -1;
};

struct SignatureHelpData {
    QList<SignatureInfo> signatures;
    int activeSignature = 0;
    int activeParameter = 0;

    bool isEmpty() const { return signatures.isEmpty(); }
};

namespace SignatureParser
{

SignatureHelpData parseJson(const QJsonObject &result);
void parsePythonDocstring(const QString &rawDoc, QString *summaryOut, QMap<QString, QString> *paramDocsOut);
QString extractParamName(const QString &paramLabel);
QString renderSignatureHtml(const SignatureInfo &sig, int activeParamIndex, bool isDarkTheme);
QString formatDocHtml(const QString &text);
bool isInsideFunctionCall(const QString &prefixBeforeCursor);
bool shouldTriggerPythonMultiImport(const QString &linePrefixBeforeCursor,
                                    const QString &recentLinesBeforeCursor,
                                    const QString &insertedText);
bool shouldTriggerMultiImport(const QString &languageMode,
                              const QString &fileName,
                              const QString &linePrefixBeforeCursor,
                              const QString &recentLinesBeforeCursor,
                              const QString &insertedText);

} // namespace SignatureParser

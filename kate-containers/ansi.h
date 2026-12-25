#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QTextCharFormat>

// Stateful ANSI/VT parser: converts SGR colour/style escape sequences into QTextCharFormat spans and
// silently drops every other CSI/OSC sequence. Incomplete sequences are kept until the next chunk.
class AnsiParser
{
public:
    struct Span {
        QString text;
        QTextCharFormat format;
    };

    QList<Span> parse(const QString &chunk);
    void reset();

    static QColor paletteColor(int index); // xterm 0..255

private:
    void applySgr(const QList<int> &params);

    QTextCharFormat m_format;
    QString m_pending;
};

// Docker / Podman multiplexed log stream demuxer (8-byte frame header: type, 0, 0, 0, size[BE32]).
// Falls back to raw mode for TTY containers (no framing).
class LogDemuxer
{
public:
    struct Frame {
        int stream = 0; // 0 = raw (tty), 1 = stdout, 2 = stderr
        QByteArray data;
    };

    QList<Frame> feed(const QByteArray &bytes);
    QList<Frame> flush(); // emits whatever is still buffered as raw

private:
    enum class Mode { Unknown, Mux, Raw };
    Mode m_mode = Mode::Unknown;
    QByteArray m_buffer;
};

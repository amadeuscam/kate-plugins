#include "ansi.h"

#include <QColor>
#include <QFont>

namespace
{
constexpr char16_t kEsc = 0x1b;
constexpr char16_t kBel = 0x07;
constexpr int kMaxPending = 4096;
} // namespace

QColor AnsiParser::paletteColor(int index)
{
    static const char *base[16] = {
        "#6e7681", "#ff7b72", "#3fb950", "#d29922", "#58a6ff", "#bc8cff", "#39c5cf", "#c9d1d9",
        "#8b949e", "#ffa198", "#56d364", "#e3b341", "#79c0ff", "#d2a8ff", "#56d4dd", "#f0f6fc",
    };
    if (index < 0) {
        return QColor();
    }
    if (index < 16) {
        return QColor(QLatin1String(base[index]));
    }
    if (index < 232) {
        static const int lv[6] = {0, 95, 135, 175, 215, 255};
        const int n = index - 16;
        return QColor(lv[(n / 36) % 6], lv[(n / 6) % 6], lv[n % 6]);
    }
    if (index < 256) {
        const int g = 8 + 10 * (index - 232);
        return QColor(g, g, g);
    }
    return QColor();
}

void AnsiParser::reset()
{
    m_format = QTextCharFormat();
    m_pending.clear();
}

void AnsiParser::applySgr(const QList<int> &params)
{
    for (int k = 0; k < params.size(); ++k) {
        const int p = params.at(k);
        if (p == 0) {
            m_format = QTextCharFormat();
        } else if (p == 1) {
            m_format.setFontWeight(QFont::Bold);
        } else if (p == 3) {
            m_format.setFontItalic(true);
        } else if (p == 4) {
            m_format.setFontUnderline(true);
        } else if (p == 9) {
            m_format.setFontStrikeOut(true);
        } else if (p == 22) {
            m_format.setFontWeight(QFont::Normal);
        } else if (p == 23) {
            m_format.setFontItalic(false);
        } else if (p == 24) {
            m_format.setFontUnderline(false);
        } else if (p == 29) {
            m_format.setFontStrikeOut(false);
        } else if (p >= 30 && p <= 37) {
            m_format.setForeground(paletteColor(p - 30));
        } else if (p >= 90 && p <= 97) {
            m_format.setForeground(paletteColor(p - 90 + 8));
        } else if (p == 39) {
            m_format.clearForeground();
        } else if (p >= 40 && p <= 47) {
            m_format.setBackground(paletteColor(p - 40));
        } else if (p >= 100 && p <= 107) {
            m_format.setBackground(paletteColor(p - 100 + 8));
        } else if (p == 49) {
            m_format.clearBackground();
        } else if (p == 38 || p == 48) {
            QColor color;
            if (k + 1 < params.size() && params.at(k + 1) == 5 && k + 2 < params.size()) {
                color = paletteColor(params.at(k + 2));
                k += 2;
            } else if (k + 1 < params.size() && params.at(k + 1) == 2 && k + 4 < params.size()) {
                color = QColor(qBound(0, params.at(k + 2), 255), qBound(0, params.at(k + 3), 255), qBound(0, params.at(k + 4), 255));
                k += 4;
            } else {
                k = params.size();
            }
            if (color.isValid()) {
                if (p == 38) {
                    m_format.setForeground(color);
                } else {
                    m_format.setBackground(color);
                }
            }
        }
    }
}

QList<AnsiParser::Span> AnsiParser::parse(const QString &chunk)
{
    QList<Span> spans;
    const QString data = m_pending + chunk;
    m_pending.clear();

    QString cur;
    auto flush = [&]() {
        if (!cur.isEmpty()) {
            spans.append({cur, m_format});
            cur.clear();
        }
    };

    const int n = data.size();
    int i = 0;
    while (i < n) {
        const QChar ch = data.at(i);
        if (ch.unicode() != kEsc) {
            cur.append(ch);
            ++i;
            continue;
        }
        if (i + 1 >= n) {
            m_pending = data.mid(i);
            break;
        }
        const QChar nx = data.at(i + 1);
        if (nx == QLatin1Char('[')) {
            int j = i + 2;
            while (j < n && data.at(j).unicode() >= 0x20 && data.at(j).unicode() <= 0x3F) {
                ++j;
            }
            if (j >= n) {
                m_pending = data.mid(i);
                break;
            }
            if (data.at(j) == QLatin1Char('m')) {
                flush();
                QString body = data.mid(i + 2, j - (i + 2));
                body.replace(QLatin1Char(':'), QLatin1Char(';'));
                QList<int> params;
                if (body.isEmpty()) {
                    params << 0;
                } else {
                    const QStringList parts = body.split(QLatin1Char(';'));
                    for (const QString &part : parts) {
                        params << part.toInt();
                    }
                }
                applySgr(params);
            }
            i = j + 1;
            continue;
        }
        if (nx == QLatin1Char(']')) {
            int j = i + 2;
            int end = -1;
            while (j < n) {
                if (data.at(j).unicode() == kBel) {
                    end = j + 1;
                    break;
                }
                if (data.at(j).unicode() == kEsc) {
                    if (j + 1 >= n) {
                        break;
                    }
                    if (data.at(j + 1) == QLatin1Char('\\')) {
                        end = j + 2;
                        break;
                    }
                }
                ++j;
            }
            if (end < 0) {
                m_pending = data.mid(i);
                break;
            }
            i = end;
            continue;
        }
        i += 2; // other two-character escape: drop
    }
    flush();
    if (m_pending.size() > kMaxPending) {
        m_pending.clear();
    }
    return spans;
}

QList<LogDemuxer::Frame> LogDemuxer::feed(const QByteArray &bytes)
{
    QList<Frame> out;
    m_buffer.append(bytes);

    while (!m_buffer.isEmpty()) {
        if (m_mode == Mode::Raw) {
            out.append({0, m_buffer});
            m_buffer.clear();
            break;
        }
        if (m_buffer.size() < 8) {
            // Not enough to decide / complete a header yet.
            if (m_mode == Mode::Unknown) {
                const unsigned char b0 = static_cast<unsigned char>(m_buffer.at(0));
                if (b0 > 2) {
                    m_mode = Mode::Raw;
                    continue;
                }
            }
            break;
        }
        const auto b = [this](int i) { return static_cast<unsigned char>(m_buffer.at(i)); };
        const bool validHeader = b(0) <= 2 && b(1) == 0 && b(2) == 0 && b(3) == 0;
        if (!validHeader) {
            m_mode = Mode::Raw;
            continue;
        }
        m_mode = Mode::Mux;
        const quint32 size = (quint32(b(4)) << 24) | (quint32(b(5)) << 16) | (quint32(b(6)) << 8) | quint32(b(7));
        if (static_cast<quint64>(m_buffer.size()) < 8ull + size) {
            break;
        }
        out.append({b(0) == 0 ? 1 : int(b(0)), m_buffer.mid(8, static_cast<int>(size))});
        m_buffer.remove(0, 8 + static_cast<int>(size));
    }
    return out;
}

QList<LogDemuxer::Frame> LogDemuxer::flush()
{
    QList<Frame> out;
    if (!m_buffer.isEmpty()) {
        out.append({0, m_buffer});
        m_buffer.clear();
    }
    return out;
}

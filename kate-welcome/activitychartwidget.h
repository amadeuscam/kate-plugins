#pragma once

#include "welcomestorage.h"

#include <QColor>
#include <QList>
#include <QWidget>

class ActivityChartWidget : public QWidget {
    Q_OBJECT
public:
    explicit ActivityChartWidget(QWidget *parent = nullptr);

    void setData(const QList<DailyActivity> &days, const QList<LanguageActivity> &languages);
    void setPaletteColors(const QColor &fg, const QColor &bg, const QColor &border, const QColor &accent, bool isDark);

    static QColor colorForLanguage(const QString &language, int fallbackIndex = 0);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QList<DailyActivity> m_days;
    QList<LanguageActivity> m_languages;
    QList<QRectF> m_barRects;
    int m_hoveredBar = -1;

    QColor m_fg = QColor(QStringLiteral("#eff0f1"));
    QColor m_bg = QColor(QStringLiteral("#1b1e20"));
    QColor m_border = QColor(QStringLiteral("#3b4045"));
    QColor m_accent = QColor(QStringLiteral("#3daee9"));
    bool m_isDark = true;
};

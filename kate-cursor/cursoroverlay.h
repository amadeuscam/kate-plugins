#pragma once

#include "cursoranimator.h"
#include "cursorsettings.h"

#include <KTextEditor/Cursor>
#include <KTextEditor/View>
#include <QElapsedTimer>
#include <QPointer>
#include <QRect>
#include <QTimer>
#include <QWidget>

class CursorOverlay : public QWidget {
    Q_OBJECT
public:
    explicit CursorOverlay(KTextEditor::View *view);
    ~CursorOverlay() override;

    void applySettings(const CursorSettings &settings);
    const CursorSettings &settings() const { return m_settings; }

    // Exposed for unit testing and diagnostics.
    BlinkFrame currentBlinkFrame() const;
    int estimatedLineHeight() const;
    QRect primaryCursorRect() const;
    bool isEffectivelyActive() const;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private Q_SLOTS:
    void onCursorActivity();
    void onScrollOrLayoutChanged();
    void onFocusChanged();
    void onAnimationTick();

private:
    struct CaretTarget {
        KTextEditor::Cursor cursor;
        QPoint pos; // In overlay (viewport) coordinates
        bool isPrimary = false;
    };

    void syncGeometry();
    void updateTimerState();
    void scheduleDirtyRepaint();
    QList<CaretTarget> collectCarets() const;
    QColor backgroundForCursor(const KTextEditor::Cursor &cursor, int primaryLine) const;
    QRect caretBoundingRect(const QPointF &pos, int lineHeight, qreal charWidth) const;
    qreal charWidthAt(const KTextEditor::Cursor &cursor, const QFontMetricsF &fm) const;
    QFont viewFont() const;

    QPointer<KTextEditor::View> m_view;
    QPointer<QWidget> m_viewport;
    CursorSettings m_settings;

    QTimer m_timer;
    QElapsedTimer m_blinkClock;
    QElapsedTimer m_frameClock;

    bool m_hasFocus = false;
    bool m_hasGlidePos = false;
    QPointF m_glidePos;
    QRect m_lastDirtyRect;
};

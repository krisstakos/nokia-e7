#ifndef TERMINALITEM_H
#define TERMINALITEM_H

// Draws a Session's screen. Glyphs come from the Spleen bitmap fonts; box
// drawing, blocks, braille and powerline symbols are drawn procedurally, and
// anything else falls back to the system font. Each row has its own image
// so an echoed character only repaints the affected rows.
#include <QDeclarativeItem>
#include <QImage>
#include <QPointer>
#include <QHash>
#include <QVector>
#include <QElapsedTimer>

class Session;
class QTimer;

class TerminalItem : public QDeclarativeItem
{
    Q_OBJECT
    Q_PROPERTY(QObject *session READ session WRITE setSession NOTIFY sessionChanged)
    Q_PROPERTY(int fontIndex READ fontIndex WRITE setFontIndex NOTIFY fontChanged)   // 0 5x8, 1 6x12, 2 8x16
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(int cols READ cols NOTIFY gridChanged)
    Q_PROPERTY(int rows READ rows NOTIFY gridChanged)
    Q_PROPERTY(int scrollback READ scrollback NOTIFY scrollChanged)

public:
    explicit TerminalItem(QDeclarativeItem *parent = 0);
    ~TerminalItem();

    QObject *session() const;
    void setSession(QObject *s);
    int fontIndex() const { return m_font; }
    void setFontIndex(int f);
    bool active() const { return m_active; }
    void setActive(bool a);
    int cols() const { return m_cols; }
    int rows() const { return m_rows; }
    int scrollback() const;

    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *);

signals:
    void sessionChanged();
    void fontChanged();
    void activeChanged();
    void gridChanged();
    void scrollChanged();
    void tapped();
    void longPressed();

protected:
    void geometryChanged(const QRectF &n, const QRectF &o);
    void mousePressEvent(QGraphicsSceneMouseEvent *e);
    void mouseMoveEvent(QGraphicsSceneMouseEvent *e);
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *e);

private slots:
    void onScreenChanged();
    void refresh();
    void onLongPress();
    void onSessionGone();

private:
    void relayout();
    void render();
    void renderRow(int y);
    bool rowChanged(int y, int cursorX, int cursorY) const;
    const uchar *glyph(uint ch, bool wide);
    void attach(bool on);

    QPointer<Session> m_session;
    int m_font, m_cw, m_ch;
    bool m_active;
    int m_cols, m_rows, m_ox, m_oy;
    QVector<QImage> m_rowImages;
    int m_lastScroll;
    bool m_full, m_pending;
    QElapsedTimer m_drawClock;    // screen change -> painted
    int m_curX, m_curY;           // where the cursor was drawn
    QTimer *m_press;
    qreal m_pressY, m_lastY;
    bool m_moved;
    QHash<quint32, QByteArray> m_glyphs;   // alpha masks, per font
};

#endif

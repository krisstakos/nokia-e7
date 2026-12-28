// Fullscreen native window for a stream. Its pixels stay transparent so the
// decoder's GCE surface (set as the window background) shows through; on top
// it draws a status line, the on-screen gamepad and the stream menu, and turns
// touch/keys into GameStream input.
#ifndef STREAMVIEW_H
#define STREAMVIEW_H

#include <QList>
#include <QRectF>
#include <QWidget>

class Session;
class GamepadOverlay;
struct PadState;

class StreamView : public QWidget
{
    Q_OBJECT
public:
    explicit StreamView(QWidget *parent = 0);
    void setSession(Session *s) { m_session = s; }
    void setStreamSize(int w, int h) { m_streamW = w; m_streamH = h; }
    void setOverlay(const QString &text);
    GamepadOverlay *gamepad() const { return m_pad; }
    // Live inside the app's main window, covering it (a native child window:
    // the video surface goes on it). present() shows it on top.
    void attachTo(QWidget *host);
    void present();
    // A stream needs its own window (RWindow) for the video surface. Made on
    // first use only: the layout editor draws into the main window instead.
    void makeNative();
    bool editing() const { return m_editing; }

public slots:
    void setVideoShown(bool shown);
    void editControls();          // layout editor (also works without a stream)
    void closeMenu();

signals:
    void exitRequested();         // leave the stream, game keeps running
    void quitRequested();         // leave and quit the game on the PC
    void editFinished();

protected:
    bool event(QEvent *e);
    void paintEvent(QPaintEvent *);
    void mousePressEvent(QMouseEvent *);
    void mouseMoveEvent(QMouseEvent *);
    void mouseReleaseEvent(QMouseEvent *);
    void keyPressEvent(QKeyEvent *);
    void keyReleaseEvent(QKeyEvent *);
    bool eventFilter(QObject *o, QEvent *e);

private slots:
    void padStateChanged();
    void openMenu();

private:
    void pointerDown(int id, const QPointF &p);
    void pointerMove(int id, const QPointF &p);
    void pointerUp(int id, const QPointF &p);
    void sendKey(QKeyEvent *e, bool down);
    void movePointer(const QPoint &p);
    QList<QRectF> menuRects() const;
    bool rotated() const;
    QSize logicalSize() const;
    QPointF toLogical(const QPointF &windowPos) const;
    QStringList menuItems() const;

    Session *m_session;
    GamepadOverlay *m_pad;
    int m_streamW, m_streamH;
    QString m_overlay;
    bool m_videoShown;
    bool m_editing;
    bool m_menuOpen;
    bool m_sawTouch;      // real touch events arrive: ignore synthesized mouse
    int m_mouseTouch;     // touch id driving the remote mouse, -2 = none
};

#endif

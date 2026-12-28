// On-screen gamepad drawn over the stream: sticks, D-pad, buttons, triggers.
// Multi-touch; the layout (position, size, visibility of each control and the
// overall opacity) is user-editable and kept in QSettings.
#ifndef GAMEPADOVERLAY_H
#define GAMEPADOVERLAY_H

#include <QList>
#include <QMap>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>

class QPainter;

struct PadControl {
    enum Kind { Stick, DPad, Button, Trigger, Menu };
    QString id;       // stable key used in settings ("ls", "a", "lt", ...)
    QString label;
    int kind;
    int flag;         // Button: GameStream button flag. Stick/Trigger: 0 = left, 1 = right
    double cx, cy;    // centre, as a fraction of the screen width / height
    double size;      // diameter (height for pills), as a fraction of the screen height
    bool visible;
    // shoulders, triggers and the small text buttons are pills
    double wide() const {
        if (kind == Trigger || kind == Menu)
            return 1.6;
        if (kind == Button && (flag == 0x0100 || flag == 0x0200 || flag == 0x0010 || flag == 0x0020 || flag == 0x0400))
            return 1.6;
        return 1.0;
    }
};

struct PadState {
    quint16 buttons;
    quint8 lt, rt;
    short lx, ly, rx, ry;
    PadState() : buttons(0), lt(0), rt(0), lx(0), ly(0), rx(0), ry(0) {}
    bool operator!=(const PadState &o) const {
        return buttons != o.buttons || lt != o.lt || rt != o.rt || lx != o.lx || ly != o.ly || rx != o.rx || ry != o.ry;
    }
};

class GamepadOverlay : public QObject
{
    Q_OBJECT
public:
    explicit GamepadOverlay(QObject *parent = 0);

    // Settings
    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    double opacity() const { return m_opacity; }
    void setOpacity(double o);
    void load();
    void save() const;
    void resetLayout();

    // Drawing; `editing` shows hidden controls, the selection and the editor bar.
    void paint(QPainter &p, const QSize &screen, bool editing) const;

    // Touch input in play mode. touchDown returns false if the point hit no
    // control (the caller then treats it as a mouse touch).
    bool touchDown(int touchId, const QPointF &pos, const QSize &screen);
    void touchMove(int touchId, const QPointF &pos, const QSize &screen);
    void touchUp(int touchId);
    void releaseAll();
    PadState state() const { return m_state; }

    // Editor (single pointer). Returns true when the editor should close.
    bool editDown(const QPointF &pos, const QSize &screen);
    void editMove(const QPointF &pos, const QSize &screen);
    void editUp();

    static quint32 supportedButtons();

signals:
    void stateChanged();
    void menuRequested();
    void changed();          // needs a repaint

private:
    QRectF rectOf(const PadControl &c, const QSize &s) const;
    int hit(const QPointF &pos, const QSize &s, bool includeHidden) const;
    void updateControl(int index, const QPointF &pos, const QSize &s, bool down);
    void recompute();
    QList<QRectF> editorButtons(const QSize &s) const;

    QList<PadControl> m_controls;
    bool m_enabled;
    double m_opacity;

    // play state
    QMap<int, int> m_touchControl;           // touch id -> control index
    QMap<int, QPointF> m_touchPos;           // touch id -> position
    QMap<int, QPointF> m_stickVec;           // control index -> stick vector (-1..1)
    QMap<int, quint16> m_dpadDir;            // control index -> direction flags
    PadState m_state;

    // editor state
    int m_selected;
    bool m_dragging;
    QPointF m_dragOffset;
};

#endif

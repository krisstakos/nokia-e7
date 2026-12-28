// The whole interface: a map with the stops, a sheet (portrait) or side panel
// (landscape) with Nearby / Favourites / Search, and the page of one stop.
// Drawn anew by the GPU each frame, but only while something changes.
#ifndef UI_H
#define UI_H

#include <QElapsedTimer>
#include <QGLWidget>
#include <QHash>
#include <QPointF>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include "gfx.h"
#include "live.h"
#include "locator.h"
#include "map.h"
#include "transit.h"

class JobQueue;

class Ui : public QGLWidget
{
    Q_OBJECT
public:
    explicit Ui(const QGLFormat &format, const QString &dataDir);
    ~Ui();

protected:
    void initializeGL();
    void resizeGL(int w, int h);
    void paintGL();
    bool event(QEvent *e);
    void mousePressEvent(QMouseEvent *e);
    void mouseMoveEvent(QMouseEvent *e);
    void mouseReleaseEvent(QMouseEvent *e);
    void mouseDoubleClickEvent(QMouseEvent *e) { mousePressEvent(e); }
    void keyPressEvent(QKeyEvent *e);
    void inputMethodEvent(QInputMethodEvent *e);
    QVariant inputMethodQuery(Qt::InputMethodQuery q) const;

private slots:
    void begin();               // after the first frame
    void nextFrame();
    void second();              // once a second while in front
    void diskDone();
    void netDone();
    void moved();               // a new position

private:
    enum Tab { NearTab, FavTab, SearchTab };
    enum Action { NoAction, OpenStop, ToggleStar, OpenTab, GoBack, Quit, Locate, SetWindow,
                  FilterLine, ClearSearch, MapTap, MapStop };
    struct Hit { QRectF r; Action action; int arg; };
    struct Scroll {
        Scroll() : pos(0), vel(0), content(0), view(0) {}
        float pos, vel, content, view;
        float max() const { return qMax(0.0f, content - view); }
        bool step(float dt, bool held);     // true: still moving
    };
    enum DragKind { NoDrag, Undecided, MapDrag, SheetDrag, ListDrag, ChipDrag, Dead };
    struct Times {
        Times() : stamp(-1), searched(false) {}
        int stamp;
        QVector<Departure> list;        // the next two hours
        QVector<Departure> later;       // the next one after them, if any
        bool searched;
    };

    // time
    struct Now { int secs; int day; qint64 midnightUtc; };
    class LiveJob;
    static Now nowAt(const Transit &t, qint64 clockOffset);
    void refreshNow();

    // data
    void loadTimetable();
    void fetchLive(bool force);
    const QVector<Departure> &times(int stop);
    // "Next: N1 at 00:31", for a stop with nothing until then
    QString laterText(int stop);
    void updateNear(bool force);
    void resolveFavourites();
    void runSearch();
    bool isFavourite(int stop) const;
    void toggleStar(int stop);
    void openStop(int stop);
    void closeStop();
    void setTab(int tab);
    void act(const Hit &h);
    void setActive(bool on);
    void saveState();
    void toast(const QString &t);
    void type(const QString &text);
    void select(int step);

    // drawing
    void need();                // a frame
    bool landscape() const { return m_w > m_h; }
    QRectF panel() const;
    float sheetSnap(int which) const;
    void addHit(const QRectF &r, Action a, int arg = 0);
    bool pressed(Action a, int arg = 0) const { return m_pressed.action == a && m_pressed.arg == arg && m_drag == Undecided; }
    void drawMapStops();
    void drawHome(const QRectF &p);
    void drawStopRow(int stop, float x, float y, float w, float h);
    void drawStopPage(const QRectF &p);
    void drawDeparture(const Departure &d, float x, float y, float w, float h);
    void drawTabs(const QRectF &p, float h);
    void message(const QRectF &r, const QString &text);
    int chip(float x, float y, const QString &line, Color bg, Color fg, int h, int minW);
    QString distance(int metres) const;
    QString positionText() const;
    QString stopPlace(int stop) const;

    Gfx m_g;
    JobQueue *m_disk, *m_net;
    Map *m_map;
    Locator *m_loc;
    QString m_dir;
    QSettings m_set;

    Transit *m_t;               // 0 until loaded
    QString m_loadError;
    LiveData m_live;
    bool m_hasLive, m_fetching, m_offline;
    qint64 m_liveAt, m_askedAt; // m_clock ms
    qint64 m_clockOffset;       // server UTC - phone UTC, s
    Now m_now;
    int m_stamp, m_stampMinute;
    QHash<int, Times> m_times;

    QStringList m_favKeys;
    QSet<int> m_favSet;
    QVector<int> m_rows[3];     // per tab
    QString m_query;
    QString m_preedit;          // of the input method, not in m_query yet
    int m_sel;                  // the row the arrow keys are on; -1: none
    int m_anchorLat, m_anchorLon;
    bool m_follow;

    int m_tab, m_stop;          // m_stop -1: no stop page
    int m_shownStop;            // stays during the slide out
    int m_hours;
    QString m_line;             // filter, empty: all
    float m_pageT, m_sheet, m_sheetTo;
    Scroll m_list[3], m_deps, m_chips;

    int m_w, m_h;
    bool m_ready, m_active, m_begun;
    QTimer m_frame, m_second;
    QElapsedTimer m_clock;
    qint64 m_lastFrame;
    QString m_toast;
    qint64 m_toastUntil;

    QVector<Hit> m_hits;
    Hit m_pressed;
    DragKind m_drag;
    QPointF m_downAt, m_lastAt;
    float m_sheetDown;
    qint64 m_downTime, m_lastTap;
    QPointF m_lastTapAt;
    struct Sample { QPointF p; qint64 t; };
    QVector<Sample> m_trail;
    bool m_pinch;
    double m_pinchDist;
    QPointF m_pinchMid;

};

#endif

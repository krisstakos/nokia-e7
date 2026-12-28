#include "ui.h"
#include "jobs.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QMouseEvent>
#include <QTouchEvent>
#include <math.h>
#include "e7input.h"


// ---- look --------------------------------------------------------------------------------
static const Color kBack = rgb(0x11161b);
static const Color kHead = rgb(0x182027);
static const Color kLine = rgb(0x28323b);
static const Color kPress = rgb(0x26313b);
static const Color kText = rgb(0xf2f5f7);
static const Color kDim = rgb(0x9caab6);
static const Color kAccent = rgb(0x35c9ac);
static const Color kLive = rgb(0x55dd86);
static const Color kLate = rgb(0xffb454);
static const Color kStar = rgb(0xffc93c);
static const Color kMe = rgb(0x3d9bff);

static const float kTabH = 54, kRowH = 94, kDepH = 60;
static const float kPanelW = 344;

static quint32 kindColor(int kind)
{
    static const quint32 c[KindCount] = { 0xd5303e, 0x27aae1, 0xf7941d, 0x2f7de0, 0x7d8b96, 0x7d8b96 };
    return c[kind];
}
static Icon kindIcon(int kind)
{
    static const Icon i[KindCount] = { IconBus, IconTrolley, IconTram, IconMetro, IconTrain, IconBus };
    return i[kind];
}
static QString clockText(int secs)
{
    secs = ((secs % 86400) + 86400) % 86400;
    return QString("%1:%2").arg(secs / 3600, 2, 10, QLatin1Char('0')).arg(secs / 60 % 60, 2, 10, QLatin1Char('0'));
}
static int minutesTo(int at, int now) { return qMax(0, at - now) / 60; }
static QString minutesText(int m) { return m <= 0 ? QString("now") : QString("%1 min").arg(m); }

// ---- jobs --------------------------------------------------------------------------------
namespace {

enum { LoadKind = 1, TrimKind = 2, LiveKind = 30 };

// Keeps the map folder at a few thousand tiles: the oldest go
class TrimJob : public Job
{
public:
    explicit TrimJob(const QString &dir) : Job(TrimKind, -10), dir(dir) {}
    void run(HttpsClient *)
    {
        QList<QPair<uint, QString> > files;
        QDirIterator it(dir, QStringList("*.png"), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            files.append(qMakePair(it.fileInfo().lastModified().toTime_t(), it.filePath()));
        }
        if (files.size() <= 5000)
            return;
        qSort(files);
        for (int i = 0; i < files.size() - 4000; ++i)
            QFile::remove(files.at(i).second);
    }
    const QString dir;
};

class LoadJob : public Job
{
public:
    explicit LoadJob(const QStringList &dirs) : Job(LoadKind, 100), dirs(dirs), transit(0) {}
    ~LoadJob() { delete transit; }
    void run(HttpsClient *)
    {
        // the newest timetable of all folders
        QString best;
        int day = 0;
        foreach (const QString &d, dirs)
            foreach (const QString &f, QDir(d).entryList(QStringList("*.trn"), QDir::Files)) {
                const int b = Transit::peekBaseDay(d + "/" + f);
                if (b > day) {
                    day = b;
                    best = d + "/" + f;
                }
            }
        if (best.isEmpty()) {
            error = "No timetable file (bulgaria.trn)";
            return;
        }
        transit = new Transit;
        if (!transit->load(best, &error)) {
            delete transit;
            transit = 0;
        }
    }
    const QStringList dirs;
    Transit *transit;
    QString error;
};

} // namespace

// Bulgarian time whatever the phone's zone is: the timetable is in it.
// offset: how far the server's UTC is ahead of the phone's.
static int bulgarianOffset(qint64 utc)
{
    // EU summer time: from the last Sunday of March to that of October, 01:00 UTC
    QDateTime t;
    t.setTimeSpec(Qt::UTC);
    t.setTime_t(uint(utc));
    const int y = t.date().year();
    const QDate mar(y, 3, 31), oct(y, 10, 31);
    const QDateTime from(mar.addDays(-(mar.dayOfWeek() % 7)), QTime(1, 0), Qt::UTC);
    const QDateTime to(oct.addDays(-(oct.dayOfWeek() % 7)), QTime(1, 0), Qt::UTC);
    return t >= from && t < to ? 3 * 3600 : 2 * 3600;
}

Ui::Now Ui::nowAt(const Transit &t, qint64 offset)
{
    const qint64 utc = qint64(QDateTime::currentDateTime().toTime_t()) + offset;
    const qint64 local = utc + bulgarianOffset(utc);
    Now n;
    n.secs = int(local % 86400);
    n.day = t.dayIndex(QDate(1970, 1, 1).addDays(int(local / 86400)));
    n.midnightUtc = utc - n.secs;
    return n;
}

// The vehicles of the city; read in the network thread
class Ui::LiveJob : public HttpJob
{
public:
    LiveJob(const Transit *t, const QByteArray &url, qint64 offset)
        : HttpJob(LiveKind, 10, url), transit(t), ok(false), offset(offset) {}
    void answered()
    {
        if (status != 200)
            return;
        if (serverTime)
            offset = serverTime - qint64(QDateTime::currentDateTime().toTime_t());
        const Now n = nowAt(*transit, offset);
        ok = live.parse(body, *transit, n.secs, n.midnightUtc, n.day);
        body.clear();
    }
    const Transit *transit;
    LiveData live;
    bool ok;
    qint64 offset;
};

// ---- life --------------------------------------------------------------------------------
Ui::Ui(const QGLFormat &format, const QString &dataDir)
    : QGLWidget(format), m_dir(dataDir), m_set(dataDir + "/stops.ini", QSettings::IniFormat),
      m_t(0), m_hasLive(false), m_fetching(false), m_offline(false), m_liveAt(0), m_askedAt(-1000000), m_clockOffset(0),
      m_stamp(0), m_stampMinute(-1), m_sel(-1), m_anchorLat(0), m_anchorLon(0), m_follow(true),
      m_tab(NearTab), m_stop(-1), m_shownStop(-1), m_hours(1), m_pageT(0), m_sheet(-1), m_sheetTo(-1),
      m_w(360), m_h(640), m_ready(false), m_active(true), m_begun(false), m_lastFrame(0), m_toastUntil(0),
      m_drag(NoDrag), m_sheetDown(0), m_downTime(0), m_lastTap(-1000), m_pinch(false), m_pinchDist(0)
{
    setAttribute(Qt::WA_AcceptTouchEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAutoFillBackground(false);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    setInputMethodHints(Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    m_pressed.action = NoAction;
    m_now.secs = m_now.day = 0;
    m_now.midnightUtc = 0;
    m_clock.start();

    m_favKeys = m_set.value("favourites").toStringList();
    m_hours = qBound(1, m_set.value("hours", 2).toInt(), 2);
    m_clockOffset = m_set.value("clockOffset", 0).toLongLong();
    m_tab = m_set.value("tab", 0).toInt() == FavTab ? FavTab : NearTab;

    m_disk = new JobQueue(false, this);
    m_net = new JobQueue(true, this);
    connect(m_disk, SIGNAL(done()), this, SLOT(diskDone()), Qt::QueuedConnection);
    connect(m_net, SIGNAL(done()), this, SLOT(netDone()), Qt::QueuedConnection);
    m_map = new Map(m_disk, m_net, dataDir + "/tiles");
    m_loc = new Locator(m_net, dataDir + "/places.dat", this);
    connect(m_loc, SIGNAL(changed()), this, SLOT(moved()));
    if (m_set.contains("lat")) {
        m_loc->setSaved(m_set.value("lat").toDouble(), m_set.value("lon").toDouble());
        m_map->setCentre(m_set.value("lat").toDouble(), m_set.value("lon").toDouble());
    }
    m_frame.setSingleShot(true);
    connect(&m_frame, SIGNAL(timeout()), this, SLOT(nextFrame()));
    connect(&m_second, SIGNAL(timeout()), this, SLOT(second()));
    m_disk->start();
    loadTimetable();
}

Ui::~Ui()
{
    saveState();
    m_loc->stop();
    delete m_net;               // waits for the threads: they use m_t
    delete m_disk;
    makeCurrent();
    delete m_map;
    delete m_t;
}

void Ui::begin()
{
    if (m_begun)
        return;
    m_begun = true;
    m_net->start();             // (connects with its first job)
    m_loc->start();
    m_second.start(1000);
    const int starts = m_set.value("starts", 0).toInt() + 1;
    m_set.setValue("starts", starts);
    if (starts % 10 == 0)
        m_disk->add(new TrimJob(m_dir + "/tiles"));
    fetchLive(true);
}

void Ui::saveState()
{
    const Fix f = m_loc->fix();
    if (f.source >= Fix::Cell) {
        m_set.setValue("lat", f.lat);
        m_set.setValue("lon", f.lon);
    }
    m_set.setValue("hours", m_hours);
    m_set.setValue("clockOffset", m_clockOffset);
    m_set.setValue("tab", m_tab);
    m_set.sync();
}

void Ui::setActive(bool on)
{
    if (on == m_active)
        return;
    m_active = on;
    if (!on) {                  // in the background: no GPS, no network, no frames
        m_second.stop();
        m_frame.stop();
        m_loc->stop();
        saveState();
        m_drag = NoDrag;
        m_pressed.action = NoAction;
    } else {
        if (m_begun) {
            m_loc->start();
            m_second.start(1000);
            fetchLive(false);
        }
        m_follow = m_follow || m_stop < 0;
        need();
    }
}

// ---- data --------------------------------------------------------------------------------
void Ui::loadTimetable()
{
    m_disk->add(new LoadJob(QStringList() << m_dir << "E:/data/Stops" << "C:/data/Stops" << "E:/data/S60Maps/transit"));
}

void Ui::diskDone()
{
    QList<Job *> done = m_disk->takeDone();
    foreach (Job *j, done) {
        if (j->kind == LoadKind) {
            LoadJob *l = static_cast<LoadJob *>(j);
            m_t = l->transit;
            l->transit = 0;
            m_loadError = l->error;
            if (m_t) {
                refreshNow();
                resolveFavourites();
                updateNear(true);
                fetchLive(true);
            }
        } else if (j->kind == Map::DiskJob) {
            makeCurrent();
            m_map->answer(j);
        }
    }
    qDeleteAll(done);
    need();
}

void Ui::fetchLive(bool force)
{
    if (!m_t || m_fetching || !m_active || !m_net->isRunning())
        return;
    const QByteArray url = m_t->realtimeUrl();
    if (!url.startsWith("https://"))
        return;
    const int every = m_offline ? 20000 : 60000;
    if (!force && m_clock.elapsed() - m_askedAt < every)
        return;
    m_askedAt = m_clock.elapsed();
    m_fetching = true;
    m_net->add(new LiveJob(m_t, url, m_clockOffset));
}

void Ui::netDone()
{
    QList<Job *> done = m_net->takeDone();
    foreach (Job *j, done) {
        if (j->kind == LiveKind) {
            LiveJob *l = static_cast<LiveJob *>(j);
            m_fetching = false;
            m_offline = !l->ok;
            if (l->ok) {
                m_live = l->live;
                m_hasLive = true;
                m_liveAt = m_clock.elapsed();
                // a second or two is the request's own time
                if (qAbs(l->offset - m_clockOffset) > 3)
                    m_clockOffset = qAbs(l->offset) > 3 ? l->offset : 0;
                refreshNow();
                ++m_stamp;
            }
        } else if (j->kind == Locator::JobKind) {
            m_loc->answer(static_cast<HttpJob *>(j));
        } else {
            makeCurrent();
            m_map->answer(j);
        }
    }
    qDeleteAll(done);
    need();
}

void Ui::refreshNow()
{
    if (!m_t)
        return;
    m_now = nowAt(*m_t, m_clockOffset);
    if (m_now.secs / 60 != m_stampMinute) {     // departures leave the lists
        m_stampMinute = m_now.secs / 60;
        ++m_stamp;
    }
}

void Ui::second()
{
    const int before = m_stamp;
    refreshNow();
    if (m_hasLive && m_clock.elapsed() - m_liveAt > 4 * 60000) {
        m_hasLive = false;      // too old to be called live
        m_live = LiveData();
        ++m_stamp;
    }
    fetchLive(false);
    if (m_stamp != before)
        need();
}

const QVector<Departure> &Ui::times(int stop)
{
    Times &t = m_times[stop];
    if (t.stamp != m_stamp) {
        if (m_times.size() > 200) {             // stops of elsewhere
            m_times.clear();
            return times(stop);
        }
        m_live.departures(*m_t, stop, m_now.day, m_now.secs, 7200, t.list);
        t.stamp = m_stamp;
        t.searched = false;
    }
    return t.list;
}

QString Ui::laterText(int stop)
{
    times(stop);
    Times &t = m_times[stop];
    if (!t.searched) {
        t.searched = true;
        t.later.clear();
        QVector<Departure> day;
        m_t->departures(stop, m_now.day, m_now.secs + 7200, m_now.secs + 86400, day);
        int best = -1;
        for (int i = 0; i < day.size(); ++i)
            if (best < 0 || day.at(i).sched < day.at(best).sched)
                best = i;
        if (best >= 0)
            t.later.append(day.at(best));
    }
    if (t.later.isEmpty())
        return "Nothing in the next 24 hours";
    const Departure &d = t.later.first();
    return QString("Next: %1 at %2").arg(m_t->line(m_t->route(d.pattern)), clockText(d.sched));
}

void Ui::updateNear(bool force)
{
    if (!m_t)
        return;
    const Fix f = m_loc->fix();
    int la, lo;
    if (m_follow && f.isValid()) {
        la = qRound(f.lat * 1e5);
        lo = qRound(f.lon * 1e5);
    } else {
        la = qRound(m_map->lat() * 1e5);
        lo = qRound(m_map->lon() * 1e5);
    }
    if (!force && Transit::dist(la, lo, m_anchorLat, m_anchorLon) < 12)
        return;
    m_anchorLat = la;
    m_anchorLon = lo;
    QVector<NearStop> n = m_t->nearest(la, lo, 1200, 40);
    if (n.isEmpty())
        n = m_t->nearest(la, lo, 10000, 10);
    // stops with nothing to catch (night buses by day) come after the others
    QVector<int> idle;
    m_rows[NearTab].clear();
    for (int i = 0; i < n.size(); ++i) {
        const int s = n.at(i).stop;
        (m_t->hasTimetable(s) && times(s).isEmpty() ? idle : m_rows[NearTab]).append(s);
    }
    m_rows[NearTab] += idle;
    resolveFavourites();
    need();
}

void Ui::resolveFavourites()
{
    if (!m_t)
        return;
    QVector<NearStop> v;
    m_favSet.clear();
    foreach (const QString &k, m_favKeys) {
        NearStop n;
        n.stop = m_t->findKey(k);
        if (n.stop < 0 || m_favSet.contains(n.stop))
            continue;
        n.dist = int(Transit::dist(m_anchorLat, m_anchorLon, m_t->lat(n.stop), m_t->lon(n.stop)));
        m_favSet.insert(n.stop);
        int at = 0;                 // nearest first: the one needed now is on top
        while (at < v.size() && v.at(at).dist <= n.dist)
            ++at;
        v.insert(at, n);
    }
    m_rows[FavTab].clear();
    for (int i = 0; i < v.size(); ++i)
        m_rows[FavTab].append(v.at(i).stop);
}

bool Ui::isFavourite(int stop) const { return m_favSet.contains(stop); }

void Ui::toggleStar(int stop)
{
    if (isFavourite(stop)) {
        for (int i = m_favKeys.size() - 1; i >= 0; --i)
            if (m_t->findKey(m_favKeys.at(i)) == stop)
                m_favKeys.removeAt(i);
        toast("Removed from favourites");
    } else {
        m_favKeys.append(m_t->key(stop));
        toast("Added to favourites");
    }
    m_set.setValue("favourites", m_favKeys);
    m_set.sync();
    resolveFavourites();
}

void Ui::runSearch()
{
    m_rows[SearchTab].clear();
    if (m_t)
        m_rows[SearchTab] = m_t->search(m_query, m_anchorLat, m_anchorLon, 40);
    // The E7's digits are the top letter row with Fn: a stop number typed
    // without it ("QEPI" for 1308) is found too
    if (m_t && m_rows[SearchTab].isEmpty() && m_query.size() >= 2) {
        static const QString top = "QWERTYUIOP";
        QString digits;
        foreach (const QChar c, m_query.toUpper()) {
            const int at = top.indexOf(c);
            if (at < 0 && !c.isDigit())
                break;
            digits += at < 0 ? c : QChar('0' + (at + 1) % 10);
        }
        if (digits.size() == m_query.size())
            m_rows[SearchTab] = m_t->search(digits, m_anchorLat, m_anchorLon, 40);
    }
    m_sel = -1;
    m_list[SearchTab].pos = m_list[SearchTab].vel = 0;
    need();
}

void Ui::moved()
{
    const Fix f = m_loc->fix();
    if (m_follow && m_stop < 0 && f.isValid() && m_drag != MapDrag && !m_pinch) {
        const QPointF p = m_map->toScreen(f.lat, f.lon), c = m_map->toScreen(m_map->lat(), m_map->lon());
        if (qAbs(p.x() - c.x()) + qAbs(p.y() - c.y()) > 2)
            m_map->flyTo(f.lat, f.lon, m_map->zoom());
    }
    if (m_follow && m_drag == NoDrag)
        updateNear(false);
    need();
}

void Ui::openStop(int stop)
{
    m_stop = m_shownStop = stop;
    m_line.clear();
    m_deps = Scroll();
    m_chips = Scroll();
    m_map->flyTo(m_t->lat(stop) * 1e-5, m_t->lon(stop) * 1e-5, qMax(16.0, m_map->zoom()));
    if (!landscape() && m_sheetTo > sheetSnap(1))
        m_sheetTo = sheetSnap(1);
    fetchLive(false);
    need();
}

void Ui::closeStop()
{
    m_stop = -1;
    const Fix f = m_loc->fix();
    if (m_follow && f.isValid())
        m_map->flyTo(f.lat, f.lon, m_map->zoom());
    need();
}

void Ui::setTab(int tab)
{
    if (tab == m_tab)
        m_list[tab].pos = m_list[tab].vel = 0;      // again: back to the top
    m_tab = tab;
    m_sel = -1;
    // Typing is done on the slide keyboard, so in landscape (as S60Maps does)
    if (tab == SearchTab)
        setAttribute(Qt::WA_LockLandscapeOrientation);
    else
        setAttribute(Qt::WA_AutoOrientation);
    if (tab == SearchTab) {
        m_sheetTo = sheetSnap(0);
    } else if (m_sheetTo < sheetSnap(1) || m_sheetTo > sheetSnap(1)) {
        m_sheetTo = sheetSnap(1);
    }
    need();
}

void Ui::toast(const QString &t)
{
    m_toast = t;
    m_toastUntil = m_clock.elapsed() + 1800;
    need();
}

void Ui::type(const QString &text)
{
    if (m_tab != SearchTab) {       // just type: the search opens by itself
        m_query.clear();
        setTab(SearchTab);
    }
    for (int i = 0; i < text.size() && m_query.size() < 40; ++i) {
        const QChar c = text.at(i);
        if (c.isPrint() && !(c.isSpace() && m_query.isEmpty()))
            m_query += m_query.isEmpty() ? c.toUpper() : c;
    }
    runSearch();
}

// ---- input -------------------------------------------------------------------------------
void Ui::addHit(const QRectF &r, Action a, int arg)
{
    Hit h;
    h.r = r;
    h.action = a;
    h.arg = arg;
    m_hits.append(h);
}

void Ui::act(const Hit &h)
{
    switch (h.action) {
    case OpenStop: case MapStop: openStop(h.arg); break;
    case ToggleStar: toggleStar(h.arg); break;
    case OpenTab: setTab(h.arg); break;
    case GoBack: closeStop(); break;
    case Quit: close(); QApplication::quit(); break;
    case Locate: {
        m_follow = true;
        const Fix f = m_loc->fix();
        if (f.isValid())
            m_map->flyTo(f.lat, f.lon, qMax(16.0, m_map->zoom()));
        else
            toast("Still looking for your position");
        updateNear(true);
        m_list[NearTab].pos = 0;
        break;
    }
    case SetWindow:
        m_hours = h.arg;
        m_deps.pos = m_deps.vel = 0;
        break;
    case FilterLine: {
        // arg: a route, -1: all
        const QString l = h.arg < 0 ? QString() : m_t->line(h.arg);
        m_line = l == m_line ? QString() : l;
        m_deps.pos = m_deps.vel = 0;
        break;
    }
    case ClearSearch: m_query.clear(); m_preedit.clear(); runSearch(); break;
    default: break;
    }
    need();
}

float Ui::sheetSnap(int which) const
{
    return which == 0 ? 0 : which == 1 ? floorf(m_h * 0.40f) : float(m_h - 176);
}

QRectF Ui::panel() const
{
    if (landscape())
        return QRectF(m_w - kPanelW, 0, kPanelW, m_h);
    return QRectF(0, floorf(m_sheet), m_w, m_h - floorf(m_sheet));
}

void Ui::mousePressEvent(QMouseEvent *e)
{
    if (m_pinch || !m_ready)
        return;
    m_sel = -1;
    m_downAt = m_lastAt = e->pos();
    m_downTime = m_clock.elapsed();
    m_drag = Undecided;
    m_sheetDown = m_sheet;
    m_trail.clear();
    m_pressed.action = NoAction;
    m_pressed.arg = 0;
    for (int i = m_hits.size() - 1; i >= 0; --i)
        if (m_hits.at(i).r.contains(m_downAt)) {
            m_pressed = m_hits.at(i);
            break;
        }
    // a finger on a moving list only stops it
    Scroll &s = m_stop >= 0 ? m_deps : m_list[m_tab];
    if (qAbs(s.vel) > 60 && panel().contains(m_downAt))
        m_pressed.action = NoAction;
    s.vel = 0;
    m_chips.vel = 0;
    m_map->stopFlying();
    need();
}

void Ui::mouseMoveEvent(QMouseEvent *e)
{
    if (m_pinch || m_drag == NoDrag || m_drag == Dead)
        return;
    const QPointF p = e->pos(), d = p - m_lastAt, all = p - m_downAt;
    Sample s;
    s.p = p;
    s.t = m_clock.elapsed();
    m_trail.append(s);
    if (m_trail.size() > 8)
        m_trail.remove(0);
    if (m_drag == Undecided) {
        if (qAbs(all.x()) + qAbs(all.y()) < 12)
            return;
        const QRectF pan = panel();
        const bool vertical = qAbs(all.y()) >= qAbs(all.x());
        if (!pan.contains(m_downAt)) {
            m_drag = MapDrag;
        } else {
            const Scroll &l = m_stop >= 0 ? m_deps : m_list[m_tab];
            const bool chips = m_stop >= 0 && m_chips.max() > 0 && m_downAt.y() > pan.y() + 124 && m_downAt.y() < pan.y() + 172;
            if (!vertical && chips)
                m_drag = ChipDrag;
            else if (!vertical && m_stop >= 0 && all.x() > 0 && qAbs(all.y()) < 30) {
                m_drag = Dead;          // swipe right: back
                closeStop();
                return;
            } else if (!vertical)
                m_drag = Dead;
            else if (!landscape() && (m_downAt.y() < pan.y() + 64
                                      || (all.y() < 0 && m_sheet > sheetSnap(0) + 1)
                                      || (all.y() > 0 && l.pos <= 0)))
                m_drag = SheetDrag;
            else
                m_drag = ListDrag;
        }
    } else if (m_drag == MapDrag) {
        m_map->pan(d);
        if (m_stop < 0)
            m_follow = false;
    } else if (m_drag == SheetDrag) {
        m_sheet = m_sheetTo = qBound(sheetSnap(0), m_sheetDown + float(all.y()), sheetSnap(2));
    } else if (m_drag == ChipDrag) {
        m_chips.pos = qBound(0.0f, m_chips.pos - float(d.x()), m_chips.max());
    } else if (m_drag == ListDrag) {
        Scroll &l = m_stop >= 0 ? m_deps : m_list[m_tab];
        const bool out = l.pos < 0 || l.pos > l.max();
        l.pos -= float(d.y()) * (out ? 0.4f : 1.0f);
    }
    m_lastAt = p;
    need();
}

void Ui::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_pinch)
        return;
    const DragKind drag = m_drag;
    m_drag = NoDrag;
    // speed over the last 100 ms
    QPointF v;
    const qint64 now = m_clock.elapsed();
    for (int i = 0; i < m_trail.size(); ++i)
        if (now - m_trail.at(i).t < 100) {
            const double dt = qMax<qint64>(16, now - m_trail.at(i).t) / 1000.0;
            v = (QPointF(e->pos()) - m_trail.at(i).p) / dt;
            break;
        }
    if (drag == Undecided) {
        const Hit h = m_pressed;
        m_pressed.action = NoAction;
        if (h.action == MapTap) {
            if (now - m_lastTap < 350 && qAbs(m_lastTapAt.x() - m_downAt.x()) + qAbs(m_lastTapAt.y() - m_downAt.y()) < 40) {
                m_map->zoomAt(1, m_downAt);         // double tap: closer
                m_lastTap = -1000;
            } else {
                m_lastTap = now;
                m_lastTapAt = m_downAt;
            }
            need();
            return;
        }
        if (h.action != NoAction && h.r.adjusted(-12, -12, 12, 12).contains(e->pos()))
            act(h);
    } else if (drag == SheetDrag) {
        const float at = m_sheet + float(v.y()) * 0.15f;
        int best = 0;
        for (int i = 1; i < 3; ++i)
            if (qAbs(sheetSnap(i) - at) < qAbs(sheetSnap(best) - at))
                best = i;
        m_sheetTo = sheetSnap(best);
    } else if (drag == ListDrag) {
        Scroll &l = m_stop >= 0 ? m_deps : m_list[m_tab];
        l.vel = qBound(-4000.0f, -float(v.y()), 4000.0f);
    } else if (drag == ChipDrag) {
        m_chips.vel = qBound(-3000.0f, -float(v.x()), 3000.0f);
    } else if (drag == MapDrag) {
        if (m_stop < 0)
            updateNear(false);
    }
    m_pressed.action = NoAction;
    need();
}

bool Ui::event(QEvent *e)
{
    switch (e->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd: {
        // two fingers on the map; a single one comes as mouse events
        const QList<QTouchEvent::TouchPoint> &p = static_cast<QTouchEvent *>(e)->touchPoints();
        const bool two = p.size() >= 2 && p.at(0).state() != Qt::TouchPointReleased && p.at(1).state() != Qt::TouchPointReleased;
        if (two) {
            const QPointF a = p.at(0).pos(), b = p.at(1).pos(), mid = (a + b) / 2, ab = a - b;
            const double dist = qMax(20.0, sqrt(double(ab.x() * ab.x() + ab.y() * ab.y())));
            if (!m_pinch) {
                m_pinch = !panel().contains(mid);
                m_drag = Dead;
                m_pressed.action = NoAction;
                m_map->stopFlying();
            } else {
                m_map->pan(mid - m_pinchMid);
                m_map->zoomAt(log(dist / m_pinchDist) / log(2.0), mid);
                if (m_stop < 0)
                    m_follow = false;
            }
            m_pinchDist = dist;
            m_pinchMid = mid;
            need();
        }
        if (e->type() == QEvent::TouchEnd && m_pinch) {
            m_pinch = false;
            m_drag = NoDrag;
            if (m_stop < 0)
                updateNear(false);
            need();
        }
        e->accept();
        return true;
    }
    case QEvent::WindowActivate: setActive(true); break;
    case QEvent::WindowDeactivate: setActive(false); break;
    default: break;
    }
    return QGLWidget::event(e);
}

// Text comes from the phone's input method (as in S60Maps' search field): it
// knows Fn, Shift and the writing language. Raw key events don't: on the E7
// they carry the Fn character of the key.
void Ui::inputMethodEvent(QInputMethodEvent *e)
{
    if (m_stop < 0 && m_t) {
        if (e->replacementLength() > 0) {
            const int from = qMax(0, m_query.size() + e->replacementStart());
            m_query.remove(from, e->replacementLength());
        }
        m_preedit = e->preeditString();
        if (!m_preedit.isEmpty() && m_tab != SearchTab) {
            m_query.clear();
            setTab(SearchTab);
        }
        if (!e->commitString().isEmpty())
            type(e->commitString());
        else if (e->replacementLength() > 0)
            runSearch();
    }
    e->accept();
    need();
}

QVariant Ui::inputMethodQuery(Qt::InputMethodQuery q) const
{
    switch (q) {
    case Qt::ImMicroFocus: return QRect(int(panel().x()) + 50, 12, 2, 24);
    case Qt::ImSurroundingText: return m_query;
    case Qt::ImCursorPosition: case Qt::ImAnchorPosition: return m_query.size();
    case Qt::ImCurrentSelection: return QString();
    case Qt::ImMaximumTextLength: return 40;
    default: return QVariant();
    }
}

void Ui::select(int step)
{
    const int n = m_rows[m_tab].size();
    if (!n)
        return;
    Scroll &l = m_list[m_tab];
    if (m_sel < 0)                  // from what is on the screen
        m_sel = qBound(0, int(ceilf(l.pos / kRowH - 0.3f)), n - 1);
    else
        m_sel = qBound(0, m_sel + step, n - 1);
    l.vel = 0;
    if (m_sel * kRowH < l.pos)
        l.pos = m_sel * kRowH;
    else if ((m_sel + 1) * kRowH > l.pos + l.view)
        l.pos = qMin(l.max(), (m_sel + 1) * kRowH - l.view);
}

void Ui::keyPressEvent(QKeyEvent *e)
{
    if (!m_ready)
        return;
    const quint32 scan = e->nativeScanCode();
    int k = 0;
#ifdef Q_OS_SYMBIAN
    k = e7input_scan_key(scan, true);
    if (scan == 0x88 || scan == 0xa7)       // EStdKeyNkpEnter, EStdKeyDevice3 (select)
        k = Qt::Key_Return;
#endif
    if (!k)
        k = e7input_key(e);
    const bool home = m_stop < 0;
    switch (k) {
    case Qt::Key_Up: case Qt::Key_Down:
        if (home)
            select(k == Qt::Key_Up ? -1 : 1);
        else
            m_deps.vel = k == Qt::Key_Up ? -500 : 500;
        break;
    case Qt::Key_Left: case Qt::Key_Right:
        if (!home) {
            if (k == Qt::Key_Left)
                closeStop();
        } else {
            const int to = m_tab + (k == Qt::Key_Left ? -1 : 1);
            if (to >= NearTab && to <= SearchTab)
                setTab(to);
        }
        break;
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select:
        if (home && !m_rows[m_tab].isEmpty())
            openStop(m_rows[m_tab].at(qMax(0, m_sel)));
        break;
    case Qt::Key_Backspace: case Qt::Key_Escape:
        if (!home) {
            closeStop();
        } else if (m_tab == SearchTab) {
            if (k == Qt::Key_Backspace && !m_query.isEmpty()) {
                m_query.chop(1);
                runSearch();
            } else {
                setTab(NearTab);
            }
        }
        break;
    default: {
        // the input method let a letter through: its place on the keyboard
        QString c;
        if (k >= Qt::Key_A && k <= Qt::Key_Z)
            c = QChar('a' + (k - Qt::Key_A));
        else if (k == Qt::Key_Space)
            c = " ";
        else if (k >= Qt::Key_0 && k <= Qt::Key_9)
            c = QChar('0' + (k - Qt::Key_0));
        if (!home || c.isEmpty() || (c == " " && m_tab != SearchTab)) {
            QGLWidget::keyPressEvent(e);
            return;
        }
        type(c);
    }
    }
    need();
}

// ---- frames ------------------------------------------------------------------------------
void Ui::need()
{
    if (m_ready && m_active && !m_frame.isActive())
        m_frame.start(1);
}

void Ui::nextFrame() { updateGL(); }

bool Ui::Scroll::step(float dt, bool held)
{
    if (held)
        return false;
    bool moving = false;
    const float m = max();
    if (pos < 0 || pos > m) {               // pulled over the end: back
        const float to = pos < 0 ? 0 : m;
        vel *= expf(-dt * 18);
        pos += vel * dt;
        pos += (to - pos) * (1 - expf(-dt * 14));
        if (qAbs(pos - to) < 0.6f && qAbs(vel) < 20) {
            pos = to;
            vel = 0;
        } else {
            moving = true;
        }
    } else if (vel != 0) {
        pos += vel * dt;
        vel *= expf(-dt * 2.6f);
        if (qAbs(vel) < 12)
            vel = 0;
        moving = true;
    }
    return moving;
}

void Ui::initializeGL()
{
    m_g.initialize();
    m_map->contextLost();
}

void Ui::resizeGL(int w, int h)
{
    const bool first = m_sheet < 0;
    const int snap = first || m_sheetTo > sheetSnap(1) - 1 ? 1 : 0;
    m_w = w;
    m_h = h;
    m_sheet = m_sheetTo = sheetSnap(snap);
    m_drag = NoDrag;
    m_ready = true;
}

void Ui::paintGL()
{
    const qint64 now = m_clock.elapsed();
    const float dt = qBound(0.001f, (now - m_lastFrame) / 1000.0f, 0.05f);
    m_lastFrame = now;
    bool again = false;

    // animations
    const float pageTo = m_stop >= 0 ? 1 : 0;
    if (m_pageT != pageTo) {
        m_pageT += (pageTo - m_pageT) * (1 - expf(-dt * 16));
        if (qAbs(m_pageT - pageTo) < 0.004f)
            m_pageT = pageTo;
        again = true;
    }
    if (m_drag != SheetDrag && m_sheet != m_sheetTo) {
        m_sheet += (m_sheetTo - m_sheet) * (1 - expf(-dt * 14));
        if (qAbs(m_sheet - m_sheetTo) < 0.6f)
            m_sheet = m_sheetTo;
        again = true;
    }
    for (int i = 0; i < 3; ++i)
        again |= m_list[i].step(dt, m_drag == ListDrag || m_drag == Undecided);
    again |= m_deps.step(dt, m_drag == ListDrag || m_drag == Undecided);
    again |= m_chips.step(dt, m_drag == ChipDrag || m_drag == Undecided);

    m_hits.resize(0);
    m_g.begin(m_w, m_h);
    glClearColor(0x1b / 255.0f, 0x20 / 255.0f, 0x25 / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    const QRectF p = panel();
    const QRect mapView = landscape() ? QRect(0, 0, int(p.x()), m_h) : QRect(0, 0, m_w, int(p.y()));
    m_map->setView(mapView, QPointF(mapView.center()));
    if (!mapView.isEmpty()) {
        again |= m_map->frame(m_g);
        addHit(mapView, MapTap);
        drawMapStops();
    }
    if (m_pageT < 1 || m_stop < 0)
        drawHome(p);
    if (m_pageT > 0 && m_shownStop >= 0 && m_t) {
        const int hits = m_hits.size();         // sliding out: the home page takes the taps
        drawStopPage(p.translated(floorf((1 - m_pageT) * p.width()), 0));
        if (m_stop < 0)
            m_hits.resize(hits);
    }

    if (now < m_toastUntil) {
        const float a = qMin(1.0f, (m_toastUntil - now) / 250.0f);
        m_g.alpha = a;
        const int tw = m_g.width(Body, m_toast) + 36;
        const float tx = p.x() + (p.width() - tw) / 2, ty = m_h - kTabH - 62;
        m_g.round(tx, ty, tw, 42, 21, rgb(0x3a4753, 245));
        m_g.text(Body, int(tx) + 18, int(ty) + (42 - m_g.height(Body)) / 2, m_toast, kText);
        m_g.alpha = 1;
        if (a < 1)
            again = true;
        else
            QTimer::singleShot(int(m_toastUntil - now - 240), &m_frame, SLOT(start()));
    }
    m_g.flush();

    if (!m_begun)
        QTimer::singleShot(50, this, SLOT(begin()));
    if (again)
        need();
}

// ---- drawing -----------------------------------------------------------------------------
QString Ui::distance(int m) const
{
    if (m < 1000)
        return QString("%1 m").arg((m + 5) / 10 * 10);
    return QString("%1 km").arg(m / 1000.0, 0, 'f', m < 10000 ? 1 : 0);
}

QString Ui::stopPlace(int stop) const
{
    const Fix f = m_loc->fix();
    if (f.source < Fix::Cell)
        return QString();
    const int d = int(Transit::dist(qRound(f.lat * 1e5), qRound(f.lon * 1e5), m_t->lat(stop), m_t->lon(stop)));
    return distance(d);
}

QString Ui::positionText() const
{
    const Fix f = m_loc->fix();
    static const char *const names[] = { "Finding you…", "Last known place", "Cell", "Wi-Fi", "GPS" };
    const QString n = QString::fromUtf8(names[f.source]);
    if (f.source == Fix::None)
        return m_loc->status();
    if (f.source < Fix::Cell)
        return n;
    return n + QString::fromUtf8(" ±") + distance(int(f.acc) + 4);
}

void Ui::message(const QRectF &r, const QString &text)
{
    const QStringList lines = text.split('\n');
    int y = int(r.y() + qMax(16.0, (double(r.height()) - lines.size() * 26) / 2));
    for (int i = 0; i < lines.size(); ++i, y += 26)
        m_g.textCenter(i ? Small : BodyBold, int(r.center().x()), y, lines.at(i), i ? kDim : kText);
}

int Ui::chip(float x, float y, const QString &line, Color bg, Color fg, int h, int minW)
{
    const TextStyle s = h >= 28 ? BodyBold : SmallBold;
    const int tw = m_g.width(s, line), w = qMax(minW, tw + 12);
    m_g.round(x, y, w, h, 6, bg);
    m_g.text(s, int(x) + (w - tw) / 2, int(y) + (h - m_g.height(s)) / 2, line, fg);
    return w;
}

void Ui::drawMapStops()
{
    const QRect v = landscape() ? QRect(0, 0, int(panel().x()), m_h) : QRect(0, 0, m_w, int(panel().y()));
    const Fix f = m_loc->fix();
    const double z = m_map->zoom();
    if (f.isValid()) {
        const QPointF c = m_map->toScreen(f.lat, f.lon);
        const double r = f.acc / m_map->metresPerPixel();
        if (f.source >= Fix::Cell && r > 14 && r < 2000)
            m_g.bigDisc(float(c.x()), float(c.y()), float(r), fade(kMe, 0.16f));
    }
    if (m_t && z >= 12) {
        // the stops in view; far out only the stations
        const int mask = z >= 14.4 ? 0xff : (1 << Metro) | (1 << Train);
        const int r = z >= 16 ? 11 : z >= 15 ? 8 : 5;
        const double mpp = m_map->metresPerPixel();
        const int cLat = qRound(m_map->lat() * 1e5), cLon = qRound(m_map->lon() * 1e5);
        const int dLat = int((v.height() / 2 + 20) * mpp / 1.11195) + 1;
        const int dLon = int((v.width() / 2 + 20) * mpp / (1.11195 * cos(m_map->lat() * 3.14159265 / 180))) + 1;
        for (int s = 0; s < m_t->stopCount(); ++s) {
            if (qAbs(m_t->lat(s) - cLat) > dLat || qAbs(m_t->lon(s) - cLon) > dLon || !m_t->isMarker(s)
                || !(m_t->kinds(s) & mask) || s == m_stop)
                continue;
            const QPointF c = m_map->toScreen(m_t->lat(s) * 1e-5, m_t->lon(s) * 1e-5);
            const int kind = m_t->mainKind(s);
            const float x = float(qRound(c.x())), y = float(qRound(c.y()));
            const bool fav = isFavourite(s);
            m_g.disc(x, y, r + 2, fav ? kStar : kText);
            m_g.disc(x, y, r, rgb(m_t->hasTimetable(s) ? kindColor(kind) : 0x7d8b96));
            if (r >= 11)
                m_g.icon(kindIcon(kind), x - 8, y - 8, 16, kText);
            if (r >= 8)
                addHit(QRectF(x - 20, y - 20, 40, 40).intersected(v), MapStop, s);
        }
    }
    if (m_t && m_stop >= 0) {
        const QPointF c = m_map->toScreen(m_t->lat(m_stop) * 1e-5, m_t->lon(m_stop) * 1e-5);
        const float x = float(qRound(c.x())), y = float(qRound(c.y()));
        const int kind = m_t->mainKind(m_stop);
        m_g.disc(x, y, 20, kText);
        m_g.disc(x, y, 17, rgb(kindColor(kind)));
        m_g.icon(kindIcon(kind), x - 12, y - 12, 24, kText);
        // the vehicles on their way here
        const QVector<Departure> &d = times(m_stop);
        for (int i = d.size() - 1; i >= 0; --i) {
            const LiveTrip *l = d.at(i).isLive() ? m_live.find(d.at(i).trip) : 0;
            if (!l || (!l->lat && !l->lon))
                continue;
            const int route = m_t->route(d.at(i).pattern);
            const QString line = m_t->line(route);
            if (!m_line.isEmpty() && line != m_line)
                continue;
            const QPointF b = m_map->toScreen(l->lat * 1e-5, l->lon * 1e-5);
            const int w = qMax(30, m_g.width(SmallBold, line) + 12);
            const float bx = float(qRound(b.x()) - w / 2), by = float(qRound(b.y()) - 12);
            m_g.round(bx - 2, by - 2, w + 4, 28, 8, kText);
            chip(bx, by, line, rgb(m_t->routeColor(route)), rgb(m_t->routeTextColor(route)), 24, 30);
        }
    }
    if (f.isValid()) {
        const QPointF c = m_map->toScreen(f.lat, f.lon);
        const float x = float(qRound(c.x())), y = float(qRound(c.y()));
        m_g.disc(x, y, 11, kText);
        m_g.disc(x, y, 8, f.source >= Fix::Cell ? kMe : rgb(0x7d8b96));
    }
    if (v.height() > 90) {
        const QString osm = QString::fromUtf8("© OpenStreetMap contributors");
        const int w = m_g.width(Tiny, osm);
        const float y = v.bottom() + 1 - m_g.height(Tiny) - 2;
        m_g.rect(0, y, w + 8, v.bottom() + 1 - y, rgb(0x11161b, 170));
        m_g.text(Tiny, 4, int(y) + 1, osm, kDim);
        const QRectF b(v.right() - 61, v.bottom() - 62, 52, 52);
        m_g.disc(float(b.center().x()), float(b.center().y()), 26, pressed(Locate) ? kPress : rgb(0x182027, 235));
        m_g.icon(IconLocate, float(b.x()) + 12, float(b.y()) + 12, 28, m_follow && m_stop < 0 ? kAccent : kText);
        addHit(b.adjusted(-6, -6, 6, 6), Locate);
    }
}

void Ui::drawHome(const QRectF &p)
{
    const bool open = !landscape();
    const float headH = open ? 58 : 50;
    const float x = float(p.x()), w = float(p.width());
    float top = float(p.y()) + headH;
    const float tabs = float(p.bottom()) - kTabH;
    m_g.rect(x, float(p.y()) + (open ? 14 : 0), w, float(p.height()), kBack);

    // the list, clipped by what is drawn over its ends
    const float bottom = tabs;
    const QVector<int> &rows = m_rows[m_tab];
    Scroll &l = m_list[m_tab];
    l.view = qMax(0.0f, bottom - top);
    l.content = rows.size() * kRowH + 6;
    const QRectF area(x, top, w, qMax(0.0f, bottom - top));
    if (!m_t) {
        if (m_loadError.isEmpty())
            message(area, QString::fromUtf8("Loading the timetable…"));
        else
            message(area, m_loadError + "\nCopy it to E:\\data\\Stops\nand start the app again");
    } else if (rows.isEmpty()) {
        if (m_tab == NearTab)
            message(area, "No stops around here");
        else if (m_tab == FavTab)
            message(area, "No favourites yet\nTap the star of a stop\nto keep it here");
        else if (m_query.isEmpty())
            message(area, "Slide out the keyboard\nand type a stop's name or number.\nLatin letters work too: orlov most");
        else
            message(area, "No such stop");
    } else {
        const float scroll = floorf(l.pos + 0.5f);
        const int first = qMax(0, int(floorf(scroll / kRowH)));
        for (int i = first; i < rows.size(); ++i) {
            const float y = top + i * kRowH - scroll;
            if (y >= bottom)
                break;
            const QRectF r = QRectF(x, y, w - 58, kRowH).intersected(area);
            const QRectF star = QRectF(x + w - 58, y, 58, kRowH).intersected(area);
            if (pressed(OpenStop, rows.at(i)) || i == m_sel)
                m_g.rect(x, y, w, kRowH, kPress);
            drawStopRow(rows.at(i), x, y, w, kRowH);
            if (!r.isEmpty())
                addHit(r, OpenStop, rows.at(i));
            if (!star.isEmpty())
                addHit(star, ToggleStar, rows.at(i));
        }
        if (l.max() > 0) {          // scroll bar
            const float len = qMax(24.0f, l.view * l.view / l.content);
            m_g.rect(x + w - 3, top + (l.view - len) * qBound(0.0f, l.pos / l.max(), 1.0f), 3, len, rgb(0xffffff, 70));
        }
    }

    // header
    const float hy = float(p.y());
    if (open) {
        m_g.round(x, hy, w, 40, 16, kHead);
        m_g.rect(x, hy + 20, w, headH - 20, kHead);
        m_g.round(x + w / 2 - 20, hy + 5, 40, 4, 2, rgb(0x52606c));
    } else {
        m_g.rect(x, hy, w, headH, kHead);
    }
    m_g.rect(x, hy + headH - 1, w, 1, kLine);
    const float ty = hy + (open ? 12 : 4);
    if (m_tab == SearchTab) {
        const QRectF field(x + 10, ty, w - 20, 40);
        m_g.round(float(field.x()), float(field.y()), float(field.width()), 40, 10, kBack);
        m_g.icon(IconSearch, x + 18, ty + 9, 22, kDim);
        const int ly = int(ty) + (40 - m_g.height(Body)) / 2;
        int tw = 0;
        if (m_query.isEmpty() && m_preedit.isEmpty())
            m_g.text(Body, int(x) + 52, ly, "Stop name or number", kDim);
        else
            tw = m_g.text(Body, int(x) + 50, ly, m_query, kText);
        if (!m_preedit.isEmpty())       // a letter the phone has not settled on yet
            tw += m_g.text(Body, int(x) + 50 + tw, ly, m_preedit, kAccent);
        m_g.rect(x + 50 + tw, ty + 9, 2, 22, kAccent);
        if (!m_query.isEmpty()) {
            m_g.icon(IconClose, x + w - 42, ty + 9, 22, kDim);
            addHit(QRectF(x + w - 60, hy, 60, headH), ClearSearch);
        }
    } else {
        const QString title = m_tab == FavTab ? "Favourites" : m_follow && m_loc->fix().isValid() ? "Nearby" : "This area";
        const int tw = m_g.text(Title, int(x) + 14, int(ty) + (40 - m_g.height(Title)) / 2, title, kText);
        const QString pos = m_g.elide(Small, positionText(), int(w) - tw - 44);
        m_g.textRight(Small, int(x + w) - 14, int(ty) + (40 - m_g.height(Small)) / 2 + 2, pos,
                      m_loc->fix().source >= Fix::Wifi ? kLive : kDim);
    }
    drawTabs(QRectF(x, tabs, w, kTabH), kTabH);
}

void Ui::drawStopRow(int s, float x, float y, float w, float h)
{
    const int kind = m_t->mainKind(s);
    const bool sched = m_t->hasTimetable(s);
    m_g.rect(x + 60, y + h - 1, w - 60, 1, kLine);
    m_g.disc(x + 31, y + 30, 19, rgb(sched ? kindColor(kind) : 0x56636e));
    m_g.icon(kindIcon(kind), x + 18, y + 17, 26, kText);
    const int tx = int(x) + 62, right = int(x + w) - 56;
    m_g.text(BodyBold, tx, int(y) + 7, m_g.elide(BodyBold, m_t->name(s), right - tx), kText);

    static const QVector<Departure> none;
    const QVector<Departure> &d = sched ? times(s) : none;
    QString sub = stopPlace(s);
    const QString code = m_t->code(s);
    if (!d.isEmpty())
        sub += (sub.isEmpty() ? "" : QString::fromUtf8(" · ")) + QString::fromUtf8("to ") + m_t->headsign(d.first().pattern);
    else if (!code.isEmpty())
        sub += (sub.isEmpty() ? "" : QString::fromUtf8(" · ")) + code;
    m_g.text(Small, tx, int(y) + 33, m_g.elide(Small, sub, right - tx + 40), kDim);

    const int cy = int(y) + 60, limit = int(x + w) - 12;
    if (!sched) {
        const QString lines = m_t->osmLines(s);
        m_g.text(Small, tx, cy, m_g.elide(Small, lines.isEmpty() ? QString("No timetable") : lines, limit - tx), kDim);
    } else if (d.isEmpty()) {
        m_g.text(Small, tx, cy, laterText(s), kDim);
    } else {
        // the next one of every line
        int cx = tx;
        QStringList seen;
        for (int i = 0; i < d.size(); ++i) {
            const int route = m_t->route(d.at(i).pattern);
            const QString line = m_t->line(route);
            if (seen.contains(line))
                continue;
            const QString t = minutesText(minutesTo(d.at(i).time(), m_now.secs));
            const int cw = qMax(34, m_g.width(SmallBold, line) + 12), need = cw + 6 + m_g.width(Small, t);
            if (cx + need > limit)
                break;
            seen.append(line);
            chip(cx, cy - 1, line, rgb(m_t->routeColor(route)), rgb(m_t->routeTextColor(route)), 24, 34);
            m_g.text(Small, cx + cw + 6, cy + (22 - m_g.height(Small)) / 2, t, d.at(i).isLive() ? kLive : kText);
            cx += need + 12;
        }
    }
    const bool fav = isFavourite(s);
    m_g.icon(fav ? IconStar : IconStarEmpty, x + w - 44, y + 10, 30, fav ? kStar : kDim);
}

void Ui::drawTabs(const QRectF &p, float h)
{
    static const Icon icons[4] = { IconPin, IconStar, IconSearch, IconClose };
    static const char *const names[4] = { "Nearby", "Favourites", "Search", "Exit" };
    const float y = float(p.y()), w = float(p.width()) / 4;
    m_g.rect(float(p.x()), y, float(p.width()), h, kHead);
    m_g.rect(float(p.x()), y, float(p.width()), 1, kLine);
    for (int i = 0; i < 4; ++i) {
        const float x = floorf(float(p.x()) + i * w);
        const bool down = i < 3 ? pressed(OpenTab, i) : pressed(Quit);
        if (down)
            m_g.round(x + 4, y + 4, w - 8, h - 8, 10, kPress);
        const Color c = i == m_tab ? kAccent : kDim;
        m_g.icon(icons[i], floorf(x + w / 2) - 13, y + 6, 26, c);
        m_g.textCenter(Tiny, int(x + w / 2), int(y + h) - m_g.height(Tiny) - 3, names[i], c);
        addHit(QRectF(x, y, w, h), i < 3 ? OpenTab : Quit, i < 3 ? i : 0);
    }
}

void Ui::drawStopPage(const QRectF &p)
{
    const int s = m_shownStop;
    const float x = float(p.x()), w = float(p.width()), y0 = float(p.y());
    const QVector<Departure> &all = times(s);
    const int limit = m_now.secs + m_hours * 3600;

    // the lines of the next two hours, for the filter
    QList<int> routes;
    QStringList lines;
    for (int i = 0; i < all.size(); ++i) {
        const int r = m_t->route(all.at(i).pattern);
        if (!lines.contains(m_t->line(r))) {
            lines.append(m_t->line(r));
            routes.append(r);
        }
    }
    const bool filter = lines.size() > 1;
    const float headH = filter ? 172 : 126;
    const float top = y0 + headH, bottom = float(p.bottom());
    m_g.rect(x, y0 + 14, w, float(p.height()), kBack);
    addHit(p, NoAction);

    QVector<int> show;
    for (int i = 0; i < all.size(); ++i)
        if (all.at(i).time() <= limit && (m_line.isEmpty() || m_t->line(m_t->route(all.at(i).pattern)) == m_line))
            show.append(i);
    m_deps.view = qMax(0.0f, bottom - top);
    m_deps.content = show.size() * kDepH + 8;
    const QRectF area(x, top, w, qMax(0.0f, bottom - top));
    if (!m_t->hasTimetable(s)) {
        const QString l = m_t->osmLines(s);
        message(area, "No timetable for this stop\nOnly Sofia publishes one" + (l.isEmpty() ? QString() : "\n" + m_g.elide(Small, l, int(w) - 24)));
    } else if (show.isEmpty()) {
        QString next;
        for (int i = 0; i < all.size() && next.isEmpty(); ++i)
            if (m_line.isEmpty() || m_t->line(m_t->route(all.at(i).pattern)) == m_line)
                next = QString("Next: %1 at %2").arg(m_t->line(m_t->route(all.at(i).pattern)), clockText(all.at(i).time()));
        if (next.isEmpty() && m_line.isEmpty())
            next = laterText(s);
        message(area, QString(m_hours == 1 ? "Nothing in the next hour" : "Nothing in the next 2 hours") + "\n" + next);
    } else {
        const float scroll = floorf(m_deps.pos + 0.5f);
        for (int i = qMax(0, int(floorf(scroll / kDepH))); i < show.size(); ++i) {
            const float y = top + i * kDepH - scroll;
            if (y >= bottom)
                break;
            drawDeparture(all.at(show.at(i)), x, y, w, kDepH);
        }
        if (m_deps.max() > 0) {
            const float len = qMax(24.0f, m_deps.view * m_deps.view / m_deps.content);
            m_g.rect(x + w - 3, top + (m_deps.view - len) * qBound(0.0f, m_deps.pos / m_deps.max(), 1.0f), 3, len, rgb(0xffffff, 70));
        }
    }

    // header
    if (landscape()) {
        m_g.rect(x, y0, w, headH, kHead);
    } else {
        m_g.round(x, y0, w, 40, 16, kHead);
        m_g.rect(x, y0 + 20, w, headH - 20, kHead);
        m_g.round(x + w / 2 - 20, y0 + 5, 40, 4, 2, rgb(0x52606c));
    }
    m_g.rect(x, top - 1, w, 1, kLine);
    if (pressed(GoBack))
        m_g.disc(x + 26, y0 + 40, 22, kPress);
    m_g.icon(IconBack, x + 12, y0 + 26, 28, kText);
    addHit(QRectF(x, y0, 54, 76), GoBack);
    const QString name = m_t->name(s);
    const int room = int(w) - 54 - 58;
    const TextStyle ns = m_g.width(Title, name) <= room ? Title : BodyBold;
    m_g.text(ns, int(x) + 54, int(y0) + 14 + (34 - m_g.height(ns)) / 2, m_g.elide(ns, name, room), kText);
    QStringList facts;
    if (!m_t->code(s).isEmpty())
        facts << "Stop " + m_t->code(s);
    const QString far = stopPlace(s);
    if (!far.isEmpty()) {
        const Fix f = m_loc->fix();
        const double d = Transit::dist(qRound(f.lat * 1e5), qRound(f.lon * 1e5), m_t->lat(s), m_t->lon(s));
        facts << far;
        if (d < 4000)
            facts << QString("%1 min walk").arg(qMax(1, int(d * 1.25 / 1.2 / 60 + 0.5)));
    }
    m_g.text(Small, int(x) + 54, int(y0) + 48, m_g.elide(Small, facts.join(QString::fromUtf8(" · ")), room + 40), kDim);
    const bool fav = isFavourite(s);
    m_g.icon(fav ? IconStar : IconStarEmpty, x + w - 46, y0 + 16, 34, fav ? kStar : kDim);
    addHit(QRectF(x + w - 60, y0, 60, 76), ToggleStar, s);

    // how far ahead
    const float sy = y0 + 78;
    m_g.round(x + 12, sy, 160, 38, 10, kBack);
    for (int i = 1; i <= 2; ++i) {
        const QRectF r(x + 12 + (i - 1) * 80, sy, 80, 38);
        if (m_hours == i || pressed(SetWindow, i))
            m_g.round(float(r.x()) + 2, sy + 2, 76, 34, 8, m_hours == i ? rgb(0x2c8f7c) : kPress);
        m_g.textCenter(SmallBold, int(r.center().x()), int(sy) + (38 - m_g.height(SmallBold)) / 2, i == 1 ? "1 hour" : "2 hours",
                       m_hours == i ? kText : kDim);
        addHit(r.adjusted(0, -4, 0, 6), SetWindow, i);
    }
    const int lx = int(x + w) - 14, ly = int(sy) + (38 - m_g.height(Small)) / 2;
    if (m_hasLive && m_t->hasTimetable(s)) {
        const int age = int((m_clock.elapsed() - m_liveAt) / 1000);
        const QString t = age < 90 ? QString("Live") : QString("Live, %1 min ago").arg(age / 60);
        const int tw = m_g.textRight(Small, lx, ly, t, m_offline ? kLate : kLive);
        m_g.icon(IconLive, lx - tw - 24, sy + 9, 18, m_offline ? kLate : kLive);
    } else {
        m_g.textRight(Small, lx, ly, m_fetching ? QString::fromUtf8("Getting live…") : QString("Timetable only"), kDim);
    }
    if (filter) {
        float cx = x + 12 - floorf(m_chips.pos);
        const float cy = sy + 46, start = cx;
        for (int i = 0; i < lines.size(); ++i) {
            const bool on = m_line.isEmpty() || m_line == lines.at(i);
            const int cw = chip(cx, cy + 3, lines.at(i), on ? rgb(m_t->routeColor(routes.at(i))) : rgb(0x2b3640),
                                on ? rgb(m_t->routeTextColor(routes.at(i))) : kDim, 34, 46);
            addHit(QRectF(cx - 4, cy - 4, cw + 8, 48), FilterLine, routes.at(i));
            cx += cw + 8;
        }
        m_chips.content = cx - start + 16;
        m_chips.view = w;
    } else {
        m_chips.content = 0;
    }
}

void Ui::drawDeparture(const Departure &d, float x, float y, float w, float h)
{
    const int route = m_t->route(d.pattern);
    m_g.rect(x + 78, y + h - 1, w - 78, 1, kLine);
    chip(x + 12, y + 14, m_t->line(route), rgb(m_t->routeColor(route)), rgb(m_t->routeTextColor(route)), 32, 54);
    const int min = minutesTo(d.time(), m_now.secs), right = int(x + w) - 14;
    const QString big = minutesText(min);
    const int bw = m_g.textRight(BodyBold, right, int(y) + 6, big, d.isLive() ? kLive : kText);
    m_g.textRight(Small, right, int(y) + 33, clockText(d.time()), kDim);
    const int tx = int(x) + 78, room = right - qMax(bw, 52) - 12 - tx;
    m_g.text(Body, tx, int(y) + 6, m_g.elide(Body, m_t->headsign(d.pattern), room), kText);
    QString sub = "Scheduled";
    Color c = kDim;
    if (d.isLive()) {
        const int late = int(floor((d.live - d.sched) / 60.0 + 0.5));
        c = late >= 3 ? kLate : kLive;
        sub = late > 0 ? QString("%1 min late").arg(late) : late < 0 ? QString("%1 min early").arg(-late) : QString("On time");
        m_g.icon(IconLive, tx, y + 36, 14, c);
        m_g.text(Small, tx + 20, int(y) + 33, sub, c);
    } else {
        m_g.text(Small, tx, int(y) + 33, sub, c);
    }
}

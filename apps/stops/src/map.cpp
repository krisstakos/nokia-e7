#include "map.h"
#include "jobs.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <math.h>

static const double kPi = 3.14159265358979;
static const int kMaxZoom = 18, kMinZoom = 5;
static const int kMaxTextures = 56;             // 128 KB each
static const int kFadeMs = 160, kFlyMs = 420;
static const int kStaleDays = 45;

// Day colours -> night: greys are turned over with their tint kept, strong
// colours only dimmed (as S60Maps' night shader)
static QRgb night(QRgb c)
{
    const int r = qRed(c), g = qGreen(c), b = qBlue(c);
    const int sat = qMax(r, qMax(g, b)) - qMin(r, qMin(g, b));
    const int w = qMax(0, 256 - sat * 680 / 256);           // 256: grey
    const int luma = (77 * r + 150 * g + 29 * b) >> 8;
    const int d = 226 - luma * 461 / 256;
    const int dr = r * 141 / 256, dg = g * 141 / 256, db = b * 141 / 256 + 6;
    const int nr = r + d - 5, ng = g + d - 1, nb = b + d + 10;
    return qRgb(qBound(0, (dr * (256 - w) + nr * w) >> 8, 255),
                qBound(0, (dg * (256 - w) + ng * w) >> 8, 255),
                qBound(0, (db * (256 - w) + nb * w) >> 8, 255));
}

static QImage decode(const QByteArray &png)
{
    QImage img = QImage::fromData(png);
    if (img.width() != 256 || img.height() != 256)
        return QImage();
    if (img.format() == QImage::Format_Indexed8) {          // OSM's usual ones
        QVector<QRgb> t = img.colorTable();
        for (int i = 0; i < t.size(); ++i)
            t[i] = night(t.at(i));
        img.setColorTable(t);
    } else {
        img = img.convertToFormat(QImage::Format_RGB32);
        for (int y = 0; y < 256; ++y) {
            QRgb *p = reinterpret_cast<QRgb *>(img.scanLine(y));
            for (int x = 0; x < 256; ++x)
                p[x] = night(p[x]);
        }
    }
    return img.convertToFormat(QImage::Format_RGB16);
}

namespace {

class DiskTile : public Job
{
public:
    DiskTile(quint64 k, const QString &path) : Job(Map::DiskJob, 0), path(path), stale(false) { key = k; }
    void run(HttpsClient *)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return;
        image = decode(f.readAll());
        stale = image.isNull()
            || QFileInfo(f).lastModified().daysTo(QDateTime::currentDateTime()) > kStaleDays;
    }
    const QString path;
    QImage image;
    bool stale;
};

class NetTile : public HttpJob
{
public:
    NetTile(quint64 k, const QByteArray &url, const QString &path) : HttpJob(Map::NetJob, 0, url), path(path) { key = k; }
    void answered()
    {
        if (status != 200)
            return;
        image = decode(body);
        if (image.isNull())
            return;
        QDir().mkpath(QFileInfo(path).path());
        QFile f(path + ".new");
        if (f.open(QIODevice::WriteOnly) && f.write(body) == body.size()) {
            f.close();
            QFile::remove(path);
            f.rename(path);
        }
        body.clear();
    }
    const QString path;
    QImage image;
};

} // namespace

Map::Map(JobQueue *disk, JobQueue *net, const QString &dir)
    : m_disk(disk), m_net(net), m_dir(dir), m_zoom(16), m_flying(false), m_fromX(0), m_fromY(0), m_fromZoom(0),
      m_toX(0), m_toY(0), m_toZoom(0), m_flyStart(0)
{
    m_clock.start();
    setCentre(42.6977, 23.3219);
}

void Map::contextLost()
{
    m_tiles.clear();
}

void Map::setCentre(double la, double lo)
{
    const double s = sin(la * kPi / 180);
    m_x = (lo + 180) / 360;
    m_y = 0.5 - log((1 + s) / (1 - s)) / (4 * kPi);
}

double Map::lon() const { return m_x * 360 - 180; }
double Map::lat() const { return atan(sinh(kPi * (1 - 2 * m_y))) * 180 / kPi; }
void Map::setZoom(double z) { m_zoom = qBound(double(kMinZoom), z, double(kMaxZoom)); }
double Map::metresPerPixel() const { return 40075017 * cos(lat() * kPi / 180) / (256 * pow(2.0, m_zoom)); }

void Map::setView(const QRect &view, QPointF focus)
{
    m_view = view;
    m_focus = focus;
}

void Map::pan(QPointF d)
{
    const double world = 256 * pow(2.0, m_zoom);
    m_x = qBound(0.0, m_x - d.x() / world, 1.0);
    m_y = qBound(0.0, m_y - d.y() / world, 1.0);
}

void Map::zoomAt(double dz, QPointF at)
{
    const double z0 = m_zoom;
    setZoom(m_zoom + dz);
    const double w0 = 256 * pow(2.0, z0), w1 = 256 * pow(2.0, m_zoom);
    m_x += (at.x() - m_focus.x()) * (1 / w0 - 1 / w1);
    m_y += (at.y() - m_focus.y()) * (1 / w0 - 1 / w1);
}

void Map::flyTo(double la, double lo, double zoom)
{
    m_fromX = m_x;
    m_fromY = m_y;
    m_fromZoom = m_zoom;
    const double x = m_x, y = m_y;
    setCentre(la, lo);
    m_toX = m_x;
    m_toY = m_y;
    m_x = x;
    m_y = y;
    m_toZoom = qBound(double(kMinZoom), zoom, double(kMaxZoom));
    m_flyStart = m_clock.elapsed();
    m_flying = true;
    const double far = qMax(qAbs(m_toX - m_x), qAbs(m_toY - m_y)) * 256 * pow(2.0, m_zoom);
    if (far > 3000) {                   // too far to glide: be there
        m_x = m_toX;
        m_y = m_toY;
        m_zoom = m_toZoom;
        m_flying = false;
    }
}

QPointF Map::toScreen(double la, double lo) const
{
    const double s = sin(la * kPi / 180), world = 256 * pow(2.0, m_zoom);
    const double x = (lo + 180) / 360, y = 0.5 - log((1 + s) / (1 - s)) / (4 * kPi);
    return QPointF((x - m_x) * world + m_focus.x(), (y - m_y) * world + m_focus.y());
}

Map::Tile &Map::want(int z, int x, int y)
{
    const quint64 k = key(z, x, y);
    Tile &t = m_tiles[k];
    t.used = m_clock.elapsed();
    m_wanted.append(k);
    if (t.state == Tile::Wanted) {
        t.state = Tile::Loading;
        m_disk->add(new DiskTile(k, QString("%1/%2/%3/%4.png").arg(m_dir).arg(z).arg(x).arg(y)));
    } else if (t.state == Tile::Failed && m_clock.elapsed() - t.shown > 20000) {
        t.state = Tile::Wanted;     // no network then: maybe now
    }
    return t;
}

void Map::answer(Job *job)
{
    QHash<quint64, Tile>::iterator it = m_tiles.find(job->key);
    QImage img;
    if (job->kind == DiskJob) {
        DiskTile *d = static_cast<DiskTile *>(job);
        img = d->image;
        if (img.isNull() || d->stale) {
            const quint64 k = job->key;
            if (img.isNull() && !m_wanted.contains(k)) {    // scrolled away meanwhile
                if (it != m_tiles.end())
                    m_tiles.erase(it);
                return;
            }
            const QByteArray url = "https://tile.openstreetmap.org/" + QByteArray::number(int(k >> 48)) + "/"
                + QByteArray::number(int((k >> 24) & 0xffffff)) + "/" + QByteArray::number(int(k & 0xffffff)) + ".png";
            m_net->add(new NetTile(k, url, d->path));
        }
    } else {
        img = static_cast<NetTile *>(job)->image;
    }
    if (it == m_tiles.end())
        return;
    Tile &t = it.value();
    if (!img.isNull()) {
        if (t.tex) {
            glDeleteTextures(1, &t.tex);
            t.tex = 0;
        }
        t.image = img;
        t.state = Tile::Decoded;
    } else if (job->kind == NetJob && !t.tex && t.image.isNull()) {
        t.state = Tile::Failed;
        t.shown = m_clock.elapsed();
    }
}

void Map::trim()
{
    // textures unused for longest go first
    while (m_tiles.size() > kMaxTextures) {
        QHash<quint64, Tile>::iterator old = m_tiles.end();
        for (QHash<quint64, Tile>::iterator i = m_tiles.begin(); i != m_tiles.end(); ++i)
            if (i.value().state != Tile::Loading && !m_wanted.contains(i.key())
                && (old == m_tiles.end() || i.value().used < old.value().used))
                old = i;
        if (old == m_tiles.end())
            break;
        if (old.value().tex)
            glDeleteTextures(1, &old.value().tex);
        m_tiles.erase(old);
    }
}

bool Map::frame(Gfx &g)
{
    bool again = false;
    const qint64 now = m_clock.elapsed();
    if (m_flying) {
        double t = double(now - m_flyStart) / kFlyMs;
        if (t >= 1) {
            t = 1;
            m_flying = false;
        }
        const double e = 1 - pow(1 - t, 3);
        m_x = m_fromX + (m_toX - m_fromX) * e;
        m_y = m_fromY + (m_toY - m_fromY) * e;
        m_zoom = m_fromZoom + (m_toZoom - m_fromZoom) * e;
        again = true;
    }
    if (m_view.isEmpty())
        return again;

    const int z = qBound(kMinZoom, int(floor(m_zoom + 0.5)), kMaxZoom);
    const int n = 1 << z;
    const double size = 256 * pow(2.0, m_zoom - z);
    const double ox = m_focus.x() - m_x * n * size, oy = m_focus.y() - m_y * n * size;  // of tile 0/0
    const int x0 = qMax(0, int(floor((m_view.left() - ox) / size)));
    const int x1 = qMin(n - 1, int(floor((m_view.right() - ox) / size)));
    const int y0 = qMax(0, int(floor((m_view.top() - oy) / size)));
    const int y1 = qMin(n - 1, int(floor((m_view.bottom() - oy) / size)));

    m_wanted.clear();
    int uploads = 0;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            Tile &t = want(z, x, y);
            if (t.state == Tile::Decoded) {
                if (uploads < 2) {          // a few per frame: no hitch
                    ++uploads;
                    t.tex = g.makeTile(t.image.constBits());
                    t.image = QImage();
                    t.shown = now;
                    t.state = Tile::Ready;
                }
                again = true;
            }
            const float px = float(ox + x * size), py = float(oy + y * size);
            const float a = t.tex ? qMin(1.0f, float(now - t.shown) / kFadeMs + 0.1f) : 0;
            if (a < 1) {                    // meanwhile a piece of a coarser tile
                for (int up = 1; up <= 4; ++up) {
                    QHash<quint64, Tile>::iterator p = m_tiles.find(key(z - up, x >> up, y >> up));
                    if (p == m_tiles.end() || !p.value().tex)
                        continue;
                    const float part = 1.0f / (1 << up);
                    p.value().used = now;
                    g.tile(p.value().tex, px, py, float(size), (x & ((1 << up) - 1)) * part,
                           (y & ((1 << up) - 1)) * part, part, 1);
                    break;
                }
                if (t.tex)
                    again = true;
            }
            if (a > 0)
                g.tile(t.tex, px, py, float(size), 0, 0, 1, a);
        }

    // what scrolled off before it was loaded need not be
    for (int q = 0; q < 2; ++q) {
        const QList<quint64> gone = (q ? m_net : m_disk)->prune(q ? NetJob : DiskJob, m_wanted);
        for (int i = 0; i < gone.size(); ++i) {
            QHash<quint64, Tile>::iterator t = m_tiles.find(gone.at(i));
            if (t != m_tiles.end() && t.value().state == Tile::Loading)
                m_tiles.erase(t);
        }
    }
    trim();
    return again;
}

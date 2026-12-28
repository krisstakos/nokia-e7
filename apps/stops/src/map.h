// The street map under the stops: OpenStreetMap tiles, darkened for the
// night look, kept on the phone once seen (<data dir>/tiles).
#ifndef MAP_H
#define MAP_H

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QPointF>
#include <QRect>
#include <QString>
#include "gfx.h"

class Job;
class JobQueue;

class Map
{
public:
    enum { DiskJob = 10, NetJob = 11 };
    Map(JobQueue *disk, JobQueue *net, const QString &dir);
    void contextLost();                     // the textures are gone
    // a finished job of ours (the caller deletes it)
    void answer(Job *job);

    void setCentre(double lat, double lon);
    double lat() const;
    double lon() const;
    double zoom() const { return m_zoom; }
    void setZoom(double z);
    // Zoom around a point of the view
    void zoomAt(double factorLog2, QPointF at);
    void pan(QPointF pixels);
    // Glide there; frame() moves on
    void flyTo(double lat, double lon, double zoom);
    void stopFlying() { m_flying = false; }
    bool isFlying() const { return m_flying; }

    void setView(const QRect &view, QPointF focus);     // focus: where the centre shows
    // Draws the tiles; true: call again soon (fading, uploading, flying)
    bool frame(Gfx &g);
    QPointF toScreen(double lat, double lon) const;
    double metresPerPixel() const;

private:
    struct Tile {
        Tile() : tex(0), state(Wanted), used(0), shown(0) {}
        enum State { Wanted, Loading, Decoded, Ready, Failed };
        GLuint tex;
        State state;
        QImage image;
        qint64 used, shown;
    };
    static quint64 key(int z, int x, int y)
        { return (quint64(z) << 48) | (quint64(x) << 24) | quint64(y); }
    Tile &want(int z, int x, int y);
    void trim();

    JobQueue *m_disk, *m_net;
    QString m_dir;
    QHash<quint64, Tile> m_tiles;
    double m_x, m_y, m_zoom;                // centre in 0..1 mercator
    QRect m_view;
    QPointF m_focus;
    bool m_flying;
    double m_fromX, m_fromY, m_fromZoom, m_toX, m_toY, m_toZoom;
    qint64 m_flyStart;
    QElapsedTimer m_clock;
    QList<quint64> m_wanted;
};

#endif

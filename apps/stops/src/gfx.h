// The GPU side of the interface. Everything but the map tiles is quads cut
// from one alpha texture (letters, icons, round corners, discs), coloured per
// vertex: a whole screen of text and shapes is one draw call. Sprites are
// drawn by QPainter once, on first use.
#ifndef GFX_H
#define GFX_H

#include <QFont>
#include <QGLWidget>
#include <QHash>
#include <QRect>
#include <QString>
#include <QVector>

class QFontMetrics;
class QGLShaderProgram;

typedef quint32 Color;      // bytes r, g, b, a in memory
inline Color rgb(quint32 hex, int a = 255)
{
    return ((hex >> 16) & 255) | (hex & 0xff00) | ((hex & 255) << 16) | (quint32(a) << 24);
}
inline Color fade(Color c, float f)
{
    return (c & 0xffffff) | (quint32(int((c >> 24) * f)) << 24);
}

enum TextStyle { Tiny, Small, SmallBold, Body, BodyBold, Title, Big, StyleCount };

enum Icon { IconStar, IconStarEmpty, IconPin, IconSearch, IconBack, IconClose, IconLocate,
            IconBus, IconTrolley, IconTram, IconMetro, IconTrain, IconLive, IconWalk };

class Gfx
{
public:
    Gfx();
    ~Gfx();
    void initialize();                  // GL context current; again after it was lost
    void begin(int w, int h);
    void flush();                       // what was added so far goes to the screen

    // Map tiles: opaque 256 x 256 RGB565 textures
    GLuint makeTile(const uchar *rgb565);
    void tile(GLuint tex, float x, float y, float size, float u, float v, float du, float alpha);

    void rect(float x, float y, float w, float h, Color c);
    void gradient(float x, float y, float w, float h, Color top, Color bottom);
    void round(float x, float y, float w, float h, int r, Color c);
    void disc(float cx, float cy, int r, Color c);
    void bigDisc(float cx, float cy, float r, Color c);     // any size, scaled
    void icon(Icon i, float x, float y, int size, Color c);

    // y is the top of the line; returns the width
    int text(TextStyle s, int x, int y, const QString &t, Color c);
    int textRight(TextStyle s, int right, int y, const QString &t, Color c);
    void textCenter(TextStyle s, int cx, int y, const QString &t, Color c);
    int width(TextStyle s, const QString &t);
    int height(TextStyle s) const { return m_height[s]; }
    QString elide(TextStyle s, const QString &t, int width);
    void warm();                        // the letters of both alphabets, at start

    float alpha;                        // for everything drawn; 1: solid

private:
    struct Sprite { short x, y, w, h, dx, dy, adv; };
    struct Vertex { float x, y, u, v; Color c; };
    const Sprite &glyph(TextStyle s, QChar c);
    const Sprite &shape(quint32 key);   // disc of a radius, icon of a size
    Sprite place(const QImage &img, int dx, int dy, int adv);
    void quad(float x, float y, float w, float h, float u, float v, float du, float dv, Color c, Color c2);
    void upload();

    QGLShaderProgram *m_prog, *m_tileProg;
    int m_scaleLoc, m_tileScaleLoc, m_tileAlphaLoc;
    GLuint m_tex;
    QImage m_atlas;                     // Indexed8: the alpha values
    int m_penX, m_penY, m_shelf;
    int m_dirtyTop, m_dirtyBottom;
    bool m_full;
    QHash<quint32, Sprite> m_sprites;
    QVector<Vertex> m_vertices;
    QVector<ushort> m_indices;
    int m_w, m_h;
    QFont m_font[StyleCount];
    QFontMetrics *m_metrics[StyleCount];
    int m_height[StyleCount];
};

#endif

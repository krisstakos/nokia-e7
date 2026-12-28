#include "gfx.h"

#include <QFontMetrics>
#include <QGLShaderProgram>
#include <QPainter>
#include <QPainterPath>
#include <math.h>

static const int kAtlas = 1024;

static const char kVs[] =
    "attribute highp vec2 aPos;\n"
    "attribute highp vec2 aUv;\n"
    "attribute lowp vec4 aColor;\n"
    "uniform highp vec2 uScale;\n"
    "varying highp vec2 vUv;\n"
    "varying lowp vec4 vColor;\n"
    "void main() {\n"
    "  gl_Position = vec4(aPos.x * uScale.x - 1.0, 1.0 - aPos.y * uScale.y, 0.0, 1.0);\n"
    "  vUv = aUv;\n"
    "  vColor = aColor;\n"
    "}\n";
static const char kFs[] =
    "varying highp vec2 vUv;\n"
    "varying lowp vec4 vColor;\n"
    "uniform sampler2D uTex;\n"
    "void main() { gl_FragColor = vec4(vColor.rgb, vColor.a * texture2D(uTex, vUv).a); }\n";
static const char kTileVs[] =
    "attribute highp vec2 aPos;\n"
    "attribute highp vec2 aUv;\n"
    "uniform highp vec2 uScale;\n"
    "varying highp vec2 vUv;\n"
    "void main() {\n"
    "  gl_Position = vec4(aPos.x * uScale.x - 1.0, 1.0 - aPos.y * uScale.y, 0.0, 1.0);\n"
    "  vUv = aUv;\n"
    "}\n";
static const char kTileFs[] =
    "varying highp vec2 vUv;\n"
    "uniform sampler2D uTex;\n"
    "uniform lowp float uAlpha;\n"
    "void main() { gl_FragColor = vec4(texture2D(uTex, vUv).rgb, uAlpha); }\n";

// sprite keys: glyphs are style << 16 | char, shapes have bit 31
static const quint32 kShape = 0x80000000u;
static const quint32 kIconBit = 0x40000000u;
static const quint32 kWhite = kShape;

Gfx::Gfx()
    : alpha(1), m_prog(0), m_tileProg(0), m_scaleLoc(-1), m_tileScaleLoc(-1), m_tileAlphaLoc(-1),
      m_tex(0), m_penX(0), m_penY(0), m_shelf(0), m_dirtyTop(0), m_dirtyBottom(0), m_full(false), m_w(1), m_h(1)
{
    static const struct { int px; bool bold; } look[StyleCount] = {
        { 14, false }, { 17, false }, { 17, true }, { 20, false }, { 20, true }, { 25, true }, { 30, true } };
    for (int i = 0; i < StyleCount; ++i) {
        m_font[i].setPixelSize(look[i].px);
        m_font[i].setBold(look[i].bold);
        m_metrics[i] = new QFontMetrics(m_font[i]);
        m_height[i] = m_metrics[i]->height();
    }
}

Gfx::~Gfx()
{
    for (int i = 0; i < StyleCount; ++i)
        delete m_metrics[i];
}

void Gfx::initialize()
{
    delete m_prog;
    delete m_tileProg;
    m_prog = new QGLShaderProgram;
    m_prog->addShaderFromSourceCode(QGLShader::Vertex, kVs);
    m_prog->addShaderFromSourceCode(QGLShader::Fragment, kFs);
    m_prog->bindAttributeLocation("aPos", 0);
    m_prog->bindAttributeLocation("aUv", 1);
    m_prog->bindAttributeLocation("aColor", 2);
    if (!m_prog->link())
        qWarning("ui shader: %s", qPrintable(m_prog->log()));
    m_scaleLoc = m_prog->uniformLocation("uScale");
    m_tileProg = new QGLShaderProgram;
    m_tileProg->addShaderFromSourceCode(QGLShader::Vertex, kTileVs);
    m_tileProg->addShaderFromSourceCode(QGLShader::Fragment, kTileFs);
    m_tileProg->bindAttributeLocation("aPos", 0);
    m_tileProg->bindAttributeLocation("aUv", 1);
    if (!m_tileProg->link())
        qWarning("tile shader: %s", qPrintable(m_tileProg->log()));
    m_tileScaleLoc = m_tileProg->uniformLocation("uScale");
    m_tileAlphaLoc = m_tileProg->uniformLocation("uAlpha");

    m_atlas = QImage(kAtlas, kAtlas, QImage::Format_Indexed8);
    m_atlas.fill(0);
    m_sprites.clear();
    m_penX = m_penY = m_shelf = 0;
    m_full = false;
    glGenTextures(1, &m_tex);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, kAtlas, kAtlas, 0, GL_ALPHA, GL_UNSIGNED_BYTE, m_atlas.constBits());
    m_dirtyTop = kAtlas;
    m_dirtyBottom = 0;
    QImage w(4, 4, QImage::Format_ARGB32_Premultiplied);
    w.fill(0xffffffffu);
    m_sprites.insert(kWhite, place(w, 0, 0, 0));
}

void Gfx::warm()
{
    static const TextStyle first[] = { Small, SmallBold, BodyBold, Title };
    for (int k = 0; k < 4; ++k) {
        for (ushort c = '0'; c <= 'z'; ++c)
            glyph(first[k], QChar(c));
        for (ushort c = 0x410; c <= 0x44f; ++c)
            glyph(first[k], QChar(c));
    }
}

void Gfx::begin(int w, int h)
{
    if (m_full) {           // start over with what is used now
        m_sprites.clear();
        m_atlas.fill(0);
        m_penX = m_penY = m_shelf = 0;
        m_full = false;
        QImage white(4, 4, QImage::Format_ARGB32_Premultiplied);
        white.fill(0xffffffffu);
        m_sprites.insert(kWhite, place(white, 0, 0, 0));
        m_dirtyTop = 0;
        m_dirtyBottom = kAtlas;
    }
    m_w = w;
    m_h = h;
    m_vertices.resize(0);
    alpha = 1;
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

Gfx::Sprite Gfx::place(const QImage &img, int dx, int dy, int adv)
{
    Sprite s = { 0, 0, short(img.width()), short(img.height()), short(dx), short(dy), short(adv) };
    if (m_penX + img.width() + 2 > kAtlas) {
        m_penX = 0;
        m_penY += m_shelf;
        m_shelf = 0;
    }
    if (m_penY + img.height() + 2 > kAtlas) {
        m_full = true;      // blank for this frame, a fresh atlas in the next
        s.w = s.h = 0;
        return s;
    }
    s.x = short(m_penX + 1);
    s.y = short(m_penY + 1);
    for (int y = 0; y < img.height(); ++y) {
        const QRgb *from = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        uchar *to = m_atlas.scanLine(s.y + y) + s.x;
        for (int x = 0; x < img.width(); ++x)
            to[x] = uchar(qAlpha(from[x]));
    }
    m_dirtyTop = qMin(m_dirtyTop, int(s.y));
    m_dirtyBottom = qMax(m_dirtyBottom, s.y + img.height());
    m_penX += img.width() + 2;
    m_shelf = qMax(m_shelf, img.height() + 2);
    return s;
}

void Gfx::upload()
{
    if (m_dirtyBottom <= m_dirtyTop)
        return;
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, m_dirtyTop, kAtlas, m_dirtyBottom - m_dirtyTop,
                    GL_ALPHA, GL_UNSIGNED_BYTE, m_atlas.constScanLine(m_dirtyTop));
    m_dirtyTop = kAtlas;
    m_dirtyBottom = 0;
}

void Gfx::flush()
{
    if (m_vertices.isEmpty())
        return;
    upload();
    const int quads = m_vertices.size() / 4;
    const int had = m_indices.size() / 6;
    if (had < quads) {
        m_indices.resize(quads * 6);
        for (int i = had; i < quads; ++i) {
            static const int corner[6] = { 0, 1, 2, 2, 1, 3 };
            for (int k = 0; k < 6; ++k)
                m_indices[i * 6 + k] = ushort(i * 4 + corner[k]);
        }
    }
    glEnable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    m_prog->bind();
    m_prog->setUniformValue("uTex", 0);
    m_prog->setUniformValue(m_scaleLoc, 2.0f / m_w, 2.0f / m_h);
    const Vertex *v = m_vertices.constData();
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &v->x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &v->u);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), &v->c);
    glDrawElements(GL_TRIANGLES, quads * 6, GL_UNSIGNED_SHORT, m_indices.constData());
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glDisable(GL_BLEND);
    m_vertices.resize(0);
}

GLuint Gfx::makeTile(const uchar *rgb565)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 256, 256, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, rgb565);
    return t;
}

void Gfx::tile(GLuint tex, float x, float y, float size, float u, float v, float du, float a)
{
    const GLfloat q[16] = { x, y, u, v,                      x + size, y, u + du, v,
                            x, y + size, u, v + du,          x + size, y + size, u + du, v + du };
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    m_tileProg->bind();
    m_tileProg->setUniformValue("uTex", 0);
    m_tileProg->setUniformValue(m_tileScaleLoc, 2.0f / m_w, 2.0f / m_h);
    m_tileProg->setUniformValue(m_tileAlphaLoc, a);
    if (a < 1)
        glEnable(GL_BLEND);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, q);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, q + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    if (a < 1)
        glDisable(GL_BLEND);
}

void Gfx::quad(float x, float y, float w, float h, float u, float v, float du, float dv, Color c, Color c2)
{
    // off the screen, or more than 16-bit indices reach
    if (x >= m_w || y >= m_h || x + w <= 0 || y + h <= 0 || m_vertices.size() > 65000)
        return;
    if (alpha < 1) {
        c = fade(c, alpha);
        c2 = fade(c2, alpha);
    }
    const float k = 1.0f / kAtlas;
    const int n = m_vertices.size();
    m_vertices.resize(n + 4);
    Vertex *p = m_vertices.data() + n;
    u *= k; v *= k; du *= k; dv *= k;
    const Vertex q[4] = { { x, y, u, v, c }, { x + w, y, u + du, v, c },
                          { x, y + h, u, v + dv, c2 }, { x + w, y + h, u + du, v + dv, c2 } };
    p[0] = q[0]; p[1] = q[1]; p[2] = q[2]; p[3] = q[3];
}

void Gfx::rect(float x, float y, float w, float h, Color c) { gradient(x, y, w, h, c, c); }

void Gfx::gradient(float x, float y, float w, float h, Color top, Color bottom)
{
    const Sprite &s = shape(kWhite);
    quad(x, y, w, h, s.x + 2, s.y + 2, 0, 0, top, bottom);
}

const Gfx::Sprite &Gfx::shape(quint32 key)
{
    QHash<quint32, Sprite>::const_iterator it = m_sprites.constFind(key);
    if (it != m_sprites.constEnd())
        return it.value();
    const int size = key & 0xff;
    const bool isIcon = key & kIconBit;
    const int px = isIcon ? size : 2 * size;
    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(0);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    if (!isIcon) {
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QRectF(0, 0, px, px));
    } else {
        p.scale(size / 24.0, size / 24.0);  // drawn on a 24 x 24 grid
        QPen pen(Qt::white, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const int icon = (key >> 8) & 0xff;
        switch (icon) {
        case IconStar: case IconStarEmpty: {
            QPolygonF s;
            for (int i = 0; i < 10; ++i) {
                const double r = i & 1 ? 4.3 : 9.8, a = (i * 36 - 90) * 3.14159265 / 180;
                s << QPointF(12 + r * cos(a), 12.7 + r * sin(a));
            }
            if (icon == IconStar)
                p.setBrush(Qt::white);
            pen.setWidthF(1.7);
            p.setPen(pen);
            p.drawPolygon(s);
            break;
        }
        case IconPin: {
            QPainterPath path;
            path.moveTo(12, 22);
            path.cubicTo(5, 14, 5, 12, 5, 9.5);
            path.arcTo(QRectF(5, 2.5, 14, 14), 180, -180);
            path.cubicTo(19, 12, 19, 14, 12, 22);
            p.drawPath(path);
            p.drawEllipse(QPointF(12, 9.5), 2.5, 2.5);
            break;
        }
        case IconSearch:
            p.drawEllipse(QPointF(10.5, 10.5), 6.5, 6.5);
            p.drawLine(QPointF(15.5, 15.5), QPointF(21, 21));
            break;
        case IconBack:
            p.drawPolyline(QPolygonF() << QPointF(14.5, 5) << QPointF(7.5, 12) << QPointF(14.5, 19));
            break;
        case IconClose:
            p.drawLine(QPointF(6, 6), QPointF(18, 18));
            p.drawLine(QPointF(18, 6), QPointF(6, 18));
            break;
        case IconLocate:
            p.drawEllipse(QPointF(12, 12), 6.5, 6.5);
            p.drawLine(QPointF(12, 1.5), QPointF(12, 5));
            p.drawLine(QPointF(12, 19), QPointF(12, 22.5));
            p.drawLine(QPointF(1.5, 12), QPointF(5, 12));
            p.drawLine(QPointF(19, 12), QPointF(22.5, 12));
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(12, 12), 1.6, 1.6);
            break;
        case IconLive:
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(6, 18), 1.6, 1.6);
            p.setBrush(Qt::NoBrush);
            pen.setWidthF(2.6);
            p.setPen(pen);
            p.drawArc(QRectF(-2, 10, 16, 16), 0, 90 * 16);
            p.drawArc(QRectF(-9, 3, 30, 30), 0, 90 * 16);
            break;
        case IconWalk:
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(13, 4), 1.6, 1.6);
            p.setBrush(Qt::NoBrush);
            p.drawPolyline(QPolygonF() << QPointF(8, 12) << QPointF(9.5, 9) << QPointF(13, 8.5) << QPointF(15, 12) << QPointF(18, 13));
            p.drawPolyline(QPolygonF() << QPointF(12.5, 9) << QPointF(11, 14) << QPointF(14, 17) << QPointF(15, 22));
            p.drawPolyline(QPolygonF() << QPointF(11, 14.5) << QPointF(9.5, 18.5) << QPointF(6.5, 22));
            break;
        default: {                          // vehicles, from the front
            const bool rail = icon == IconTram || icon == IconMetro || icon == IconTrain;
            p.drawRoundedRect(QRectF(5, icon == IconMetro ? 3 : 5, 14, 14), 3, 3);
            p.drawLine(QPointF(5, 12.5), QPointF(19, 12.5));
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(8.6, 15.8), 0.5, 0.5);
            p.drawEllipse(QPointF(15.4, 15.8), 0.5, 0.5);
            if (rail) {
                p.drawLine(QPointF(8, 19), QPointF(5.5, 22));
                p.drawLine(QPointF(16, 19), QPointF(18.5, 22));
            } else {
                p.drawLine(QPointF(8, 19.5), QPointF(8, 21));
                p.drawLine(QPointF(16, 19.5), QPointF(16, 21));
            }
            if (icon == IconTrolley) {
                p.drawLine(QPointF(9, 5), QPointF(6, 1.5));
                p.drawLine(QPointF(14, 5), QPointF(11, 1.5));
            } else if (icon == IconTram) {
                p.drawLine(QPointF(12, 5), QPointF(12, 2));
                p.drawLine(QPointF(8, 2), QPointF(16, 2));
            }
        }
        }
    }
    p.end();
    return m_sprites.insert(key, place(img, 0, 0, 0)).value();
}

const Gfx::Sprite &Gfx::glyph(TextStyle st, QChar c)
{
    const quint32 key = (quint32(st) << 16) | c.unicode();
    QHash<quint32, Sprite>::const_iterator it = m_sprites.constFind(key);
    if (it != m_sprites.constEnd())
        return it.value();
    const QFontMetrics &fm = *m_metrics[st];
    const int adv = fm.width(c);
    const int pad = 2;                      // slanted and overhanging parts
    QImage img(qMax(1, adv + 2 * pad), fm.height(), QImage::Format_ARGB32_Premultiplied);
    img.fill(0);
    if (!c.isSpace()) {
        QPainter p(&img);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(m_font[st]);
        p.setPen(Qt::white);
        p.drawText(pad, fm.ascent(), QString(c));
    } else {
        img = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
    }
    return m_sprites.insert(key, place(img, -pad, 0, adv)).value();
}

int Gfx::text(TextStyle s, int x, int y, const QString &t, Color c)
{
    int pen = x;
    for (int i = 0; i < t.size(); ++i) {
        const Sprite &g = glyph(s, t.at(i));
        if (!t.at(i).isSpace())
            quad(pen + g.dx, y, g.w, g.h, g.x, g.y, g.w, g.h, c, c);
        pen += g.adv;
    }
    return pen - x;
}

int Gfx::width(TextStyle s, const QString &t)
{
    int w = 0;
    for (int i = 0; i < t.size(); ++i)
        w += glyph(s, t.at(i)).adv;
    return w;
}

int Gfx::textRight(TextStyle s, int right, int y, const QString &t, Color c)
{
    const int w = width(s, t);
    text(s, right - w, y, t, c);
    return w;
}

void Gfx::textCenter(TextStyle s, int cx, int y, const QString &t, Color c)
{
    text(s, cx - width(s, t) / 2, y, t, c);
}

QString Gfx::elide(TextStyle s, const QString &t, int maxW)
{
    if (width(s, t) <= maxW)
        return t;
    const QChar dots(0x2026);
    int w = glyph(s, dots).adv, i = 0;
    while (i < t.size() && w + glyph(s, t.at(i)).adv <= maxW)
        w += glyph(s, t.at(i++)).adv;
    while (i > 0 && t.at(i - 1).isSpace())
        --i;
    return t.left(i) + dots;
}

void Gfx::round(float x, float y, float w, float h, int r, Color c)
{
    r = qMin(r, int(qMin(w, h) / 2));
    if (r < 1) {
        rect(x, y, w, h, c);
        return;
    }
    const Sprite s = shape(kShape | r);
    quad(x, y, r, r, s.x, s.y, r, r, c, c);
    quad(x + w - r, y, r, r, s.x + r, s.y, r, r, c, c);
    quad(x, y + h - r, r, r, s.x, s.y + r, r, r, c, c);
    quad(x + w - r, y + h - r, r, r, s.x + r, s.y + r, r, r, c, c);
    rect(x + r, y, w - 2 * r, r, c);
    rect(x + r, y + h - r, w - 2 * r, r, c);
    rect(x, y + r, w, h - 2 * r, c);
}

void Gfx::disc(float cx, float cy, int r, Color c)
{
    const Sprite s = shape(kShape | r);
    quad(cx - r, cy - r, 2 * r, 2 * r, s.x, s.y, 2 * r, 2 * r, c, c);
}

void Gfx::bigDisc(float cx, float cy, float r, Color c)
{
    const Sprite s = shape(kShape | 64);
    quad(cx - r, cy - r, 2 * r, 2 * r, s.x, s.y, 128, 128, c, c);
}

void Gfx::icon(Icon i, float x, float y, int size, Color c)
{
    const Sprite s = shape(kShape | kIconBit | (quint32(i) << 8) | size);
    quad(x, y, size, size, s.x, s.y, size, size, c, c);
}

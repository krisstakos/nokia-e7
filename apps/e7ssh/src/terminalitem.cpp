#include "terminalitem.h"
#include "session.h"
#include "fonts/spleen.h"
#include <QPainter>
#include <QTimer>
#include <QStyleOptionGraphicsItem>
#include <QGraphicsSceneMouseEvent>

// Box drawing U+2500..U+257F: arm weights "up right down left",
// 0 none, 1 light, 2 heavy, 3 double. "x" = diagonal, drawn separately.
static const char kBox[128][5] = {
    "0101","0202","1010","2020","0101","0202","1010","2020","0101","0202","1010","2020","0110","0210","0120","0220",
    "0011","0012","0021","0022","1100","1200","2100","2200","1001","1002","2001","2002","1110","1210","2110","1120",
    "2120","2210","1220","2220","1011","1012","2011","1021","2021","2012","1022","2022","0111","0112","0211","0212",
    "0121","0122","0221","0222","1101","1102","1201","1202","2101","2102","2201","2202","1111","1112","1211","1212",
    "2111","1121","2121","2112","2211","1122","1221","2212","1222","2122","2221","2222","0101","0202","1010","2020",
    "0303","3030","0310","0130","0330","0013","0031","0033","1300","3100","3300","1003","3001","3003","1310","3130",
    "3330","1013","3031","3033","0313","0131","0333","1303","3101","3303","1313","3131","3333","0110","0011","1001",
    "1100","xxxx","xxxx","xxxx","0001","1000","0100","0010","0002","2000","0200","0020","0201","1020","0102","2010"
};

static inline quint32 blend(quint32 bg, quint32 fg, int a)
{
    if (a >= 255) return fg;
    if (a <= 0) return bg;
    int r = int((bg >> 16) & 0xff), g = int((bg >> 8) & 0xff), b = int(bg & 0xff);
    r += ((int((fg >> 16) & 0xff) - r) * a) / 255;
    g += ((int((fg >> 8) & 0xff) - g) * a) / 255;
    b += ((int(fg & 0xff) - b) * a) / 255;
    return 0xff000000u | (quint32(r) << 16) | (quint32(g) << 8) | quint32(b);
}

TerminalItem::TerminalItem(QDeclarativeItem *parent)
    : QDeclarativeItem(parent), m_font(-1), m_cw(6), m_ch(12), m_active(false), m_cols(0), m_rows(0), m_ox(0), m_oy(0),
      m_lastScroll(0), m_full(true), m_pending(false), m_curX(-1), m_curY(-1), m_pressY(0), m_lastY(0), m_moved(false)
{
    setFlag(QGraphicsItem::ItemHasNoContents, false);
    setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
    setAcceptedMouseButtons(Qt::LeftButton);
    m_press = new QTimer(this);
    m_press->setSingleShot(true);
    m_press->setInterval(650);
    connect(m_press, SIGNAL(timeout()), this, SLOT(onLongPress()));
    setFontIndex(1);
}

TerminalItem::~TerminalItem() { attach(false); }

QObject *TerminalItem::session() const { return m_session.data(); }

void TerminalItem::attach(bool on)
{
    if (!m_session) return;
    if (on) {
        connect(m_session, SIGNAL(screenChanged()), this, SLOT(onScreenChanged()));
        connect(m_session, SIGNAL(destroyed()), this, SLOT(onSessionGone()));
        m_session->addViewer(1);
    } else {
        m_session->disconnect(this);
        m_session->addViewer(-1);
    }
}

void TerminalItem::setSession(QObject *o)
{
    Session *s = qobject_cast<Session *>(o);
    if (s == m_session.data()) return;
    attach(false);
    m_session = s;
    attach(true);
    m_full = true;
    relayout();
    emit sessionChanged();
    emit scrollChanged();
    update();
}

void TerminalItem::onSessionGone() { m_session = 0; m_full = true; emit sessionChanged(); update(); }

void TerminalItem::setFontIndex(int f)
{
    f = qBound(0, f, kFontCount - 1);
    if (f == m_font) return;
    m_font = f;
    m_cw = kFonts[f].w;
    m_ch = kFonts[f].h;
    m_glyphs.clear();
    m_full = true;
    relayout();
    emit fontChanged();
    update();
}

void TerminalItem::setActive(bool a)
{
    if (a == m_active) return;
    m_active = a;
    m_full = true;
    emit activeChanged();
    update();
}

int TerminalItem::scrollback() const { return m_session ? m_session->vt()->scrollOffset() : 0; }

void TerminalItem::geometryChanged(const QRectF &n, const QRectF &o)
{
    QDeclarativeItem::geometryChanged(n, o);
    if (n.size() != o.size()) { m_full = true; relayout(); }
}

void TerminalItem::relayout()
{
    const int w = int(width()), h = int(height());
    const int usableCols = (w - 4) / m_cw, usableRows = (h - 2) / m_ch;
    // The workspace or software keyboard can temporarily shrink a pane below
    // two cells. Keep the remote grid size and suspend drawing until it fits.
    if (usableCols < 2 || usableRows < 2) {
        m_ox = m_oy = 0;
        if (m_cols || m_rows) {
            m_cols = m_rows = 0;
            emit gridChanged();
        }
        return;
    }
    m_ox = (w - usableCols * m_cw) / 2;
    m_oy = qMin(2, (h - usableRows * m_ch) / 2);
    if (usableCols != m_cols || usableRows != m_rows) {
        m_cols = usableCols;
        m_rows = usableRows;
        emit gridChanged();
    }
    if (m_session) m_session->setTermSize(m_cols, m_rows);
}

void TerminalItem::onScreenChanged()
{
    if (m_pending) return;
    m_pending = true;
    if (!m_drawClock.isValid()) m_drawClock.start();
    QTimer::singleShot(0, this, SLOT(refresh()));
}

void TerminalItem::refresh()
{
    m_pending = false;
    const int scroll = scrollback();
    if (scroll != m_lastScroll) {
        m_lastScroll = scroll;
        emit scrollChanged();
        update();
    }
    if (!m_session || m_full || m_rowImages.size() != m_rows) {
        update();
        return;
    }
    const Vt *vt = m_session->vt();
    const int cursorY = vt->cursorVisible() ? vt->cursorY() : -1;
    for (int y = 0; y < m_rows; ++y) {
        if (rowChanged(y, vt->cursorX(), cursorY))
            update(QRectF(0, m_oy + y * m_ch, width(), m_ch));
    }
}

// ---------------------------------------------------------------- glyphs

const uchar *TerminalItem::glyph(uint ch, bool wide)
{
    quint32 key = ch | (wide ? 0x10000u : 0u);
    QHash<quint32, QByteArray>::const_iterator it = m_glyphs.constFind(key);
    if (it != m_glyphs.constEnd()) return reinterpret_cast<const uchar *>(it.value().constData());

    const int W = m_cw * (wide ? 2 : 1), H = m_ch;
    QByteArray m(W * H, 0);
    uchar *a = reinterpret_cast<uchar *>(m.data());
    const BitmapFontData &f = kFonts[m_font];
    bool done = false;

    // 1. the bitmap font
    if (!wide) {
        int lo = 0, hi = f.count - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            uint c = f.codes[mid];
            if (c == ch) {
                const unsigned char *bits = f.bits + mid * f.h;
                bool boxy = ch >= 0x2500 && ch <= 0x259f;
                if (!boxy) {
                    for (int y = 0; y < H; y++)
                        for (int x = 0; x < W; x++)
                            if (bits[y] & (0x80 >> x)) a[y * W + x] = 255;
                    done = true;
                }
                break;
            }
            if (c < ch) lo = mid + 1; else hi = mid - 1;
        }
    }
    // 2. box drawing, drawn to the cell edges so lines join up
    if (!done && ch >= 0x2500 && ch <= 0x257f) {
        const char *arms = kBox[ch - 0x2500];
        int cx = (W - 1) / 2, cy = (H - 1) / 2;
        if (arms[0] == 'x') {
            for (int y = 0; y < H; y++) {
                int x1 = (H - 1 - y) * (W - 1) / qMax(1, H - 1), x2 = y * (W - 1) / qMax(1, H - 1);
                if (ch == 0x2571 || ch == 0x2573) a[y * W + x1] = 255;
                if (ch == 0x2572 || ch == 0x2573) a[y * W + x2] = 255;
            }
        } else {
            for (int d = 0; d < 4; d++) {
                int wgt = arms[d] - '0';
                if (!wgt) continue;
                // offsets of the parallel strokes
                int offs[2] = { 0, 0 }, n = 1;
                if (wgt == 2) { offs[1] = 1; n = 2; }
                if (wgt == 3) { offs[0] = -1; offs[1] = 1; n = 2; }
                for (int k = 0; k < n; k++) {
                    if (d == 0 || d == 2) {           // vertical arm
                        int x = qBound(0, cx + offs[k], W - 1);
                        int y0 = d == 0 ? 0 : cy, y1 = d == 0 ? cy : H - 1;
                        if (wgt == 3) { if (d == 0) y1 += 1; else y0 -= 1; }
                        for (int y = qMax(0, y0); y <= qMin(H - 1, y1); y++) a[y * W + x] = 255;
                    } else {                          // horizontal arm
                        int y = qBound(0, cy + offs[k], H - 1);
                        int x0 = d == 3 ? 0 : cx, x1 = d == 3 ? cx : W - 1;
                        if (wgt == 3) { if (d == 3) x1 += 1; else x0 -= 1; }
                        for (int x = qMax(0, x0); x <= qMin(W - 1, x1); x++) a[y * W + x] = 255;
                    }
                }
            }
        }
        done = true;
    }
    // 3. block elements
    if (!done && ch >= 0x2580 && ch <= 0x259f) {
        int x0 = 0, x1 = W, y0 = 0, y1 = H, alpha = 255;
        int q = 0;   // quadrant bits: 1 UL, 2 UR, 4 LL, 8 LR
        switch (ch) {
        case 0x2580: y1 = H / 2; break;
        case 0x2588: break;
        case 0x2590: x0 = W / 2; break;
        case 0x2591: alpha = 70; break;
        case 0x2592: alpha = 128; break;
        case 0x2593: alpha = 190; break;
        case 0x2594: y1 = qMax(1, H / 8); break;
        case 0x2595: x0 = W - qMax(1, W / 8); break;
        case 0x2596: q = 4; break; case 0x2597: q = 8; break; case 0x2598: q = 1; break;
        case 0x2599: q = 1 | 4 | 8; break; case 0x259a: q = 1 | 8; break; case 0x259b: q = 1 | 2 | 4; break;
        case 0x259c: q = 1 | 2 | 8; break; case 0x259d: q = 2; break; case 0x259e: q = 2 | 4; break;
        case 0x259f: q = 2 | 4 | 8; break;
        default:
            if (ch >= 0x2581 && ch <= 0x2587) y0 = H - (H * int(ch - 0x2580) + 4) / 8;
            else if (ch >= 0x2589 && ch <= 0x258f) x1 = (W * int(0x2590 - ch) + 4) / 8;
        }
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                bool on;
                if (q) on = (q & ((y < H / 2 ? 1 : 4) << (x < W / 2 ? 0 : 1))) != 0;
                else on = x >= x0 && x < x1 && y >= y0 && y < y1;
                if (on) a[y * W + x] = uchar(alpha);
            }
        done = true;
    }
    // 4. braille (graphs in btop and friends)
    if (!done && ch >= 0x2800 && ch <= 0x28ff) {
        static const int dx[8] = { 0, 0, 0, 1, 1, 1, 0, 1 }, dy[8] = { 0, 1, 2, 0, 1, 2, 3, 3 };
        int dw = qMax(1, W / 4), dh = qMax(1, H / 8);
        for (int b = 0; b < 8; b++) {
            if (!((ch - 0x2800) & (1u << b))) continue;
            int px = dx[b] * W / 2 + (W / 2 - dw) / 2, py = dy[b] * H / 4 + (H / 4 - dh) / 2;
            for (int y = py; y < py + dh && y < H; y++) for (int x = px; x < px + dw && x < W; x++) a[y * W + x] = 255;
        }
        done = true;
    }
    // 5. powerline separators
    if (!done && ch >= 0xe0b0 && ch <= 0xe0b3) {
        for (int y = 0; y < H; y++) {
            int span = (y <= (H - 1) / 2 ? y : H - 1 - y) * 2 * W / H + 1;
            for (int x = 0; x < W; x++) {
                bool right = ch == 0xe0b0 || ch == 0xe0b1;
                int xx = right ? x : W - 1 - x;
                bool solid = ch == 0xe0b0 || ch == 0xe0b2;
                if (solid ? xx < span : (xx == span - 1)) a[y * W + x] = 255;
            }
        }
        done = true;
    }
    // 6. anything else: the system font, antialiased
    if (!done && ch > ' ' && ch != 0xa0) {
        QImage img(W, H, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        QFont font;
        font.setPixelSize(qMax(6, H - (H >= 12 ? 2 : 1)));
        p.setFont(font);
        p.setPen(Qt::white);
        p.drawText(QRect(0, 0, W, H), Qt::AlignCenter, QString(QChar(ushort(ch))));
        p.end();
        for (int y = 0; y < H; y++) {
            const QRgb *s = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = 0; x < W; x++) a[y * W + x] = uchar(qAlpha(s[x]));
        }
    }
    if (m_glyphs.size() >= 512) m_glyphs.clear();
    return reinterpret_cast<const uchar *>(m_glyphs.insert(key, m).value().constData());
}

// ---------------------------------------------------------------- rendering

void TerminalItem::renderRow(int y)
{
    Vt *vt = m_session->vt();
    const Line &line = vt->viewLine(y);
    const int n = qMin(line.size(), m_cols);
    const bool cursorHere = vt->cursorVisible() && vt->cursorY() == y && m_session->status() != "closed";
    QImage &image = m_rowImages[y];
    const int rowWidth = m_cols * m_cw;
    if (image.width() != rowWidth || image.height() != m_ch)
        image = QImage(rowWidth, m_ch, QImage::Format_RGB32);
    if (image.isNull()) return;
    const int stride = image.bytesPerLine() / 4;
    quint32 *base = reinterpret_cast<quint32 *>(image.bits());

    for (int x = 0; x < m_cols; x++) {
        Cell c = x < n ? line.at(x) : Cell();
        int fgi = c.fg, bgi = c.bg;
        if ((c.attr & Cell::Bold) && fgi < 8) fgi += 8;
        quint32 fg = 0xff000000 | Vt::paletteColor(fgi), bg = 0xff000000 | Vt::paletteColor(bgi);
        if (c.attr & Cell::Inverse) { quint32 t = fg; fg = bg; bg = t; }
        if (c.attr & Cell::Dim) fg = blend(bg, fg, 150);
        bool cur = cursorHere && x == vt->cursorX();
        if (cur && m_active) { bg = 0xff2bbfa4; fg = 0xff06201c; }
        if (c.attr & Cell::Hidden) fg = bg;

        const int px = x * m_cw;
        // background
        for (int yy = 0; yy < m_ch; yy++) {
            quint32 *row = base + yy * stride + px;
            for (int xx = 0; xx < m_cw; xx++) row[xx] = bg;
        }
        if (c.ch == 0) continue;   // right half of a wide glyph: drawn with its left half
        bool wide = false;
        if (x + 1 < n && line.at(x + 1).ch == 0) wide = true;
        if (c.ch != ' ' && !(c.attr & Cell::Hidden)) {
            const int W = m_cw * (wide ? 2 : 1);
            const uchar *g = glyph(c.ch, wide);
            if (wide) {   // paint the right half's background first
                for (int yy = 0; yy < m_ch; yy++) {
                    quint32 *row = base + yy * stride + px + m_cw;
                    for (int xx = 0; xx < m_cw && px + m_cw + xx < rowWidth; xx++) row[xx] = bg;
                }
            }
            for (int yy = 0; yy < m_ch; yy++) {
                quint32 *row = base + yy * stride + px;
                const uchar *ga = g + yy * W;
                for (int xx = 0; xx < W && px + xx < rowWidth; xx++) if (ga[xx]) row[xx] = blend(row[xx], fg, ga[xx]);
            }
            if (wide) x++;
        }
        if (c.attr & Cell::Underline) {
            quint32 *row = base + (m_ch - 1) * stride + px;
            for (int xx = 0; xx < m_cw; xx++) row[xx] = fg;
        }
        if (c.attr & Cell::Strike) {
            quint32 *row = base + (m_ch / 2) * stride + px;
            for (int xx = 0; xx < m_cw; xx++) row[xx] = fg;
        }
        if (cur && !m_active) {     // hollow cursor in panes without focus
            quint32 ac = 0xff2bbfa4;
            for (int xx = 0; xx < m_cw; xx++) { base[px + xx] = ac; base[(m_ch - 1) * stride + px + xx] = ac; }
            for (int yy = 0; yy < m_ch; yy++) { base[yy * stride + px] = ac; base[yy * stride + px + m_cw - 1] = ac; }
        }
    }
}

bool TerminalItem::rowChanged(int y, int cursorX, int cursorY) const
{
    const bool cursorMoved = cursorX != m_curX || cursorY != m_curY;
    return m_session->vt()->isDirty(y) || (cursorMoved && (y == m_curY || y == cursorY));
}

void TerminalItem::render()
{
    if (!m_session || !m_cols || !m_rows) {
        m_rowImages.clear();
        return;
    }

    Vt *vt = m_session->vt();
    const int rows = qMin(m_rows, vt->rows());
    m_rowImages.resize(rows);
    const int cy = vt->cursorVisible() ? vt->cursorY() : -1;
    const int cx = vt->cursorX();
    for (int y = 0; y < rows; ++y) {
        if (m_full || m_rowImages.at(y).isNull() || rowChanged(y, cx, cy))
            renderRow(y);
    }
    m_curX = cx;
    m_curY = cy;
    vt->clearDirty();
    m_full = false;
}

void TerminalItem::paint(QPainter *p, const QStyleOptionGraphicsItem *option, QWidget *)
{
    render();
    const QRectF exposed = option ? option->exposedRect.intersected(boundingRect()) : boundingRect();
    p->fillRect(exposed, QColor::fromRgb(Vt::paletteColor(Cell::DefaultBg)));
    const bool smooth = p->testRenderHint(QPainter::SmoothPixmapTransform);
    p->setRenderHint(QPainter::SmoothPixmapTransform, false);
    for (int y = 0; y < m_rowImages.size(); ++y) {
        const int rowTop = m_oy + y * m_ch;
        if (rowTop < exposed.bottom() && rowTop + m_ch > exposed.top())
            p->drawImage(m_ox, rowTop, m_rowImages.at(y));
    }
    p->setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    // Scrolled back: a small hint at the top-right.
    if (m_session && m_session->vt()->scrollOffset() > 0) {
        QString t = QString::fromUtf8("↑ %1").arg(m_session->vt()->scrollOffset());
        QFont f; f.setPixelSize(11); f.setBold(true);
        p->setFont(f);
        QRect r(int(width()) - 58, 4, 52, 16);
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(43, 191, 164, 220));
        p->drawRoundedRect(r, 8, 8);
        p->setPen(QColor(6, 32, 28));
        p->drawText(r, Qt::AlignCenter, t);
    }
    if (m_drawClock.isValid() && m_session) {
        m_session->reportDraw(int(m_drawClock.elapsed()));
        m_drawClock.invalidate();
    }
}

// ---------------------------------------------------------------- touch

void TerminalItem::mousePressEvent(QGraphicsSceneMouseEvent *e)
{
    m_pressY = m_lastY = e->pos().y();
    m_moved = false;
    m_press->start();
    e->accept();
}

void TerminalItem::mouseMoveEvent(QGraphicsSceneMouseEvent *e)
{
    qreal y = e->pos().y();
    if (qAbs(y - m_pressY) > 10) { m_moved = true; m_press->stop(); }
    if (!m_moved || !m_session) return;
    int lines = int((y - m_lastY) / m_ch);
    if (lines) {
        m_lastY += lines * m_ch;
        m_session->scrollBy(lines);   // drag down = look further back
    }
}

void TerminalItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *)
{
    bool wasPress = m_press->isActive();
    m_press->stop();
    if (!m_moved && wasPress) emit tapped();
}

void TerminalItem::onLongPress()
{
    if (!m_moved) emit longPressed();
}

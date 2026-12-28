#include "vt.h"
#include <QChar>

static const int kHistory = 1000;

static const quint32 kAnsi[16] = {
    0x20292d, 0xef6a6a, 0x5fd38d, 0xe5c06b, 0x5aa7e6, 0xc58af0, 0x2bbfa4, 0xc7d1d3,
    0x4c5b60, 0xff8a8a, 0x84e8a8, 0xf5d68c, 0x82c1f5, 0xdbaafa, 0x5fe0c8, 0xf2f6f6
};

// DEC special graphics for 0x5f..0x7e (line drawing in old curses apps).
static const quint16 kDecGraphics[32] = {
    0x0020, 0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0, 0x00b1, 0x2424, 0x240b,
    0x2518, 0x2510, 0x250c, 0x2514, 0x253c, 0x23ba, 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c,
    0x2524, 0x2534, 0x252c, 0x2502, 0x2264, 0x2265, 0x03c0, 0x2260, 0x00a3, 0x00b7
};

quint32 Vt::paletteColor(int i)
{
    if (i < 0) return 0;
    if (i < 16) return kAnsi[i];
    if (i < 232) {
        static const int lv[6] = { 0, 95, 135, 175, 215, 255 };
        int n = i - 16;
        return (quint32(lv[n / 36]) << 16) | (quint32(lv[(n / 6) % 6]) << 8) | quint32(lv[n % 6]);
    }
    if (i < 256) { quint32 g = quint32(8 + 10 * (i - 232)); return (g << 16) | (g << 8) | g; }
    if (i == Cell::DefaultFg) return 0xe4ecec;
    return 0x0d1214;
}

static int nearest256(int r, int g, int b)
{
    // Best of the 6x6x6 cube and the grey ramp.
    static const int lv[6] = { 0, 95, 135, 175, 215, 255 };
    int ci[3], comps[3] = { r, g, b };
    for (int k = 0; k < 3; k++) {
        int best = 0;
        for (int j = 1; j < 6; j++) if (qAbs(lv[j] - comps[k]) < qAbs(lv[best] - comps[k])) best = j;
        ci[k] = best;
    }
    int cr = lv[ci[0]], cg = lv[ci[1]], cb = lv[ci[2]];
    int dc = (cr - r) * (cr - r) + (cg - g) * (cg - g) + (cb - b) * (cb - b);
    int avg = (r + g + b) / 3;
    int gi = qBound(0, (avg - 3) / 10, 23), gv = 8 + 10 * gi;
    int dg = (gv - r) * (gv - r) + (gv - g) * (gv - g) + (gv - b) * (gv - b);
    return dg < dc ? 232 + gi : 16 + 36 * ci[0] + 6 * ci[1] + ci[2];
}

static bool isWide(uint c)
{
    return (c >= 0x1100 && c <= 0x115f) || (c >= 0x2e80 && c <= 0xa4cf && c != 0x303f) ||
           (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0xfe30 && c <= 0xfe4f) ||
           (c >= 0xff00 && c <= 0xff60) || (c >= 0xffe0 && c <= 0xffe6) ||
           (c >= 0x1f300 && c <= 0x1faff) || (c >= 0x20000 && c <= 0x3fffd);
}

Vt::Vt(int cols, int rows) : m_cols(qMax(cols, 2)), m_rows(qMax(rows, 2))
{
    reset();
}

void Vt::reset()
{
    m_pen = Cell();
    m_screen = QVector<Line>(m_rows, Line(m_cols));
    m_altSaved.clear();
    m_alt = false;
    m_scroll = 0;
    m_cx = m_cy = 0;
    m_wrapPending = false;
    m_top = 0; m_bottom = m_rows - 1;
    m_origin = m_insert = m_appCursor = m_bracketedPaste = m_lnm = false;
    m_autowrap = m_cursorVisible = true;
    m_tabs = QVector<bool>(m_cols, false);
    for (int i = 8; i < m_cols; i += 8) m_tabs[i] = true;
    m_charset[0] = m_charset[1] = 0;
    m_gl = 0;
    m_state = Ground;
    m_private = 0;
    m_utf8 = m_utf8Need = 0;
    m_lastChar = ' ';
    m_dirty = QVector<bool>(m_rows, true);
    m_allDirty = true; m_anyDirty = true;
    m_bell = false; m_titleChanged = false;
    saveCursor();
    m_savedAlt = m_saved;
}

Cell Vt::blank() const
{
    Cell c;
    c.bg = (m_pen.attr & Cell::Inverse) ? quint16(Cell::DefaultBg) : m_pen.bg;   // erase with the current background
    return c;
}

void Vt::touch(int y)
{
    if (y >= 0 && y < m_dirty.size()) { m_dirty[y] = true; m_anyDirty = true; }
}

void Vt::clearDirty()
{
    m_dirty.fill(false);
    m_allDirty = false;
    m_anyDirty = false;
}

void Vt::setScrollOffset(int n)
{
    n = qBound(0, n, m_alt ? 0 : m_history.size());
    if (n == m_scroll) return;
    m_scroll = n;
    touchAll();
}

const Line &Vt::viewLine(int y) const
{
    if (m_scroll == 0) return m_screen.at(y);
    int l = m_history.size() - m_scroll + y;
    if (l < m_history.size()) return m_history.at(l);
    return m_screen.at(l - m_history.size());
}

QString Vt::lineText(int y) const
{
    const Line &l = viewLine(y);
    QString s;
    for (int i = 0; i < l.size(); i++) if (l.at(i).ch) s.append(QChar(l.at(i).ch));
    while (s.endsWith(' ')) s.chop(1);
    return s;
}

// ---------------------------------------------------------------- resize

void Vt::resize(int cols, int rows)
{
    cols = qMax(cols, 2); rows = qMax(rows, 2);
    if (cols == m_cols && rows == m_rows) return;
    // Keep the cursor line on screen: lines above it go to the history.
    int drop = qMax(0, m_cy - (rows - 1));
    for (int i = 0; i < drop; i++) {
        if (!m_alt) m_history.append(m_screen.at(0));
        m_screen.remove(0);
    }
    m_cy -= drop;
    while (m_history.size() > kHistory) m_history.removeFirst();
    m_screen.resize(rows);
    for (int y = 0; y < rows; y++) {
        if (m_screen[y].isEmpty()) m_screen[y] = Line(cols);
        else m_screen[y].resize(cols);
    }
    if (!m_altSaved.isEmpty()) {
        m_altSaved.resize(rows);
        for (int y = 0; y < rows; y++) {
            if (m_altSaved[y].isEmpty()) m_altSaved[y] = Line(cols);
            else m_altSaved[y].resize(cols);
        }
    }
    m_cols = cols; m_rows = rows;
    m_tabs = QVector<bool>(cols, false);
    for (int i = 8; i < cols; i += 8) m_tabs[i] = true;
    m_top = 0; m_bottom = rows - 1;
    m_dirty = QVector<bool>(rows, true);
    m_scroll = 0;
    m_wrapPending = false;
    clampCursor();
    touchAll();
}

// ---------------------------------------------------------------- parsing

void Vt::feed(const QByteArray &data)
{
    const uchar *p = reinterpret_cast<const uchar *>(data.constData());
    const int n = data.size();
    if (m_scroll && !m_alt) { m_scroll = 0; touchAll(); }   // output snaps back to the bottom
    for (int i = 0; i < n; i++) {
        uchar b = p[i];
        switch (m_state) {
        case Osc:
            if (b == 7) { oscDispatch(); m_state = Ground; }
            else if (b == 0x1b) m_state = OscEsc;
            else if (m_osc.size() < 4096) m_osc.append(char(b));
            continue;
        case OscEsc:
            oscDispatch();
            m_state = Ground;
            if (b == '\\') continue;
            m_state = Escape; m_params.clear(); m_inter.clear(); m_private = 0;
            escDispatch(b);   // not ST: treat as a new escape
            continue;
        case Dcs:
            if (b == 0x1b) m_state = DcsEsc;
            else if (b == 7) m_state = Ground;
            continue;
        case DcsEsc:
            m_state = b == '\\' ? Ground : Dcs;
            continue;
        default:
            break;
        }

        if (b < 0x20 || b == 0x7f) {
            if (b == 0x1b) {
                m_state = Escape;
                m_params.clear(); m_inter.clear(); m_private = 0;
                m_utf8Need = 0;
            } else if (b == 0x18 || b == 0x1a) {
                m_state = Ground;
            } else if (b != 0x7f) {
                control(b);
            }
            continue;
        }

        switch (m_state) {
        case Ground:
            if (b < 0x80) { m_utf8Need = 0; put(b); }
            else if (m_utf8Need) {
                if ((b & 0xc0) == 0x80) {
                    m_utf8 = (m_utf8 << 6) | (b & 0x3f);
                    if (--m_utf8Need == 0) put(m_utf8);
                } else { m_utf8Need = 0; put(0xfffd); i--; }
            } else if ((b & 0xe0) == 0xc0) { m_utf8 = b & 0x1f; m_utf8Need = 1; }
            else if ((b & 0xf0) == 0xe0) { m_utf8 = b & 0x0f; m_utf8Need = 2; }
            else if ((b & 0xf8) == 0xf0) { m_utf8 = b & 0x07; m_utf8Need = 3; }
            else put(0xfffd);
            break;
        case Escape:
            if (b == '[') { m_state = Csi; m_params.clear(); m_params.append(-1); m_sub.clear(); m_sub.append(false);
                            m_inter.clear(); m_private = 0; }
            else if (b == ']') { m_state = Osc; m_osc.clear(); }
            else if (b == 'P' || b == '_' || b == '^' || b == 'X') m_state = Dcs;
            else if (b >= 0x20 && b <= 0x2f) { m_inter = QByteArray(1, char(b)); m_state = EscInter; }
            else { m_state = Ground; escDispatch(b); }
            break;
        case EscInter:
            if (b >= 0x20 && b <= 0x2f) { m_inter.append(char(b)); break; }
            m_state = Ground;
            if (m_inter == "(" || m_inter == ")") m_charset[m_inter == ")" ? 1 : 0] = (b == '0') ? 1 : 0;
            else if (m_inter == "#" && b == '8') {          // DECALN: fill with E
                for (int y = 0; y < m_rows; y++) { for (int x = 0; x < m_cols; x++) { m_screen[y][x] = Cell(); m_screen[y][x].ch = 'E'; } touch(y); }
            }
            break;
        case Csi:
            if (b >= '0' && b <= '9') {
                int &v = m_params.last();
                v = (v < 0 ? 0 : v) * 10 + (b - '0');
                if (v > 65535) v = 65535;
            } else if (b == ';' || b == ':') {
                if (m_params.size() < 32) { m_params.append(-1); m_sub.append(b == ':'); }
            } else if (b >= 0x3c && b <= 0x3f) {
                m_private = char(b);
            } else if (b >= 0x20 && b <= 0x2f) {
                m_inter.append(char(b));
            } else if (b >= 0x40 && b <= 0x7e) {
                m_state = Ground;
                csiDispatch(b);
            }
            break;
        default:
            break;
        }
    }
}

void Vt::control(uchar c)
{
    switch (c) {
    case 7: m_bell = true; break;
    case 8: if (m_cx > 0) m_cx--; m_wrapPending = false; break;
    case 9: {
        int x = m_cx + 1;
        while (x < m_cols - 1 && !m_tabs.at(x)) x++;
        m_cx = qMin(x, m_cols - 1);
        m_wrapPending = false;
        break;
    }
    case 10: case 11: case 12:
        index();
        if (m_lnm) m_cx = 0;
        break;
    case 13: m_cx = 0; m_wrapPending = false; break;
    case 14: m_gl = 1; break;
    case 15: m_gl = 0; break;
    default: break;
    }
}

void Vt::put(uint ch)
{
    if (ch >= 0x300 && ch <= 0x36f) return;        // combining marks: not drawn
    if (ch == 0x200b || ch == 0x200d || ch == 0xfe0f) return;
    if (ch >= 0x5f && ch <= 0x7e && m_charset[m_gl] == 1) ch = kDecGraphics[ch - 0x5f];
    bool wide = isWide(ch);
    if (ch > 0xffff) ch = 0xfffd;
    m_lastChar = ch;
    int w = wide ? 2 : 1;
    if (m_wrapPending || m_cx + w > m_cols) {
        if (m_autowrap) { m_cx = 0; index(); }
        else m_cx = m_cols - w;
        m_wrapPending = false;
    }
    Line &line = m_screen[m_cy];
    if (m_insert) {
        for (int x = m_cols - 1; x >= m_cx + w; x--) line[x] = line[x - w];
    }
    Cell c = m_pen;
    c.ch = quint16(ch);
    line[m_cx] = c;
    if (wide && m_cx + 1 < m_cols) { c.ch = 0; line[m_cx + 1] = c; }   // 0: right half of a wide glyph
    touch(m_cy);
    if (m_cx + w >= m_cols) { m_cx = m_cols - 1; m_wrapPending = true; }
    else m_cx += w;
}

void Vt::index()
{
    if (m_cy == m_bottom) scrollUp(m_top, m_bottom, 1, m_top == 0 && !m_alt);
    else if (m_cy < m_rows - 1) m_cy++;
    m_wrapPending = false;
}

void Vt::reverseIndex()
{
    if (m_cy == m_top) scrollDown(m_top, m_bottom, 1);
    else if (m_cy > 0) m_cy--;
    m_wrapPending = false;
}

void Vt::scrollUp(int top, int bottom, int n, bool keep)
{
    n = qMin(n, bottom - top + 1);
    for (int i = 0; i < n; i++) {
        if (keep) {
            m_history.append(m_screen.at(0));
            if (m_history.size() > kHistory) m_history.removeFirst();
            else if (m_scroll) m_scroll++;
        }
        m_screen.remove(top);
        m_screen.insert(bottom, Line(m_cols, blank()));
    }
    for (int y = top; y <= bottom; y++) touch(y);
}

void Vt::scrollDown(int top, int bottom, int n)
{
    n = qMin(n, bottom - top + 1);
    for (int i = 0; i < n; i++) {
        m_screen.remove(bottom);
        m_screen.insert(top, Line(m_cols, blank()));
    }
    for (int y = top; y <= bottom; y++) touch(y);
}

void Vt::eraseCells(int y, int x0, int x1)
{
    if (y < 0 || y >= m_rows) return;
    x0 = qMax(0, x0); x1 = qMin(m_cols, x1);
    Cell b = blank();
    for (int x = x0; x < x1; x++) m_screen[y][x] = b;
    touch(y);
}

void Vt::clampCursor()
{
    m_cx = qBound(0, m_cx, m_cols - 1);
    m_cy = qBound(0, m_cy, m_rows - 1);
}

void Vt::moveTo(int x, int y)
{
    if (m_origin) { y += m_top; m_cy = qBound(m_top, y, m_bottom); }
    else m_cy = qBound(0, y, m_rows - 1);
    m_cx = qBound(0, x, m_cols - 1);
    m_wrapPending = false;
}

void Vt::saveCursor()
{
    Saved &s = m_alt ? m_savedAlt : m_saved;
    s.x = m_cx; s.y = m_cy; s.pen = m_pen; s.origin = m_origin;
    s.charset[0] = m_charset[0]; s.charset[1] = m_charset[1]; s.gl = m_gl;
}

void Vt::restoreCursor()
{
    const Saved &s = m_alt ? m_savedAlt : m_saved;
    m_cx = s.x; m_cy = s.y; m_pen = s.pen; m_origin = s.origin;
    m_charset[0] = s.charset[0]; m_charset[1] = s.charset[1]; m_gl = s.gl;
    m_wrapPending = false;
    clampCursor();
}

void Vt::switchScreen(bool alt, bool save)
{
    if (alt == m_alt) return;
    if (alt) {
        if (save) saveCursor();
        m_altSaved = m_screen;
        m_alt = true;
        m_screen = QVector<Line>(m_rows, Line(m_cols));
    } else {
        m_screen = m_altSaved;
        m_altSaved.clear();
        m_alt = false;
        if (save) restoreCursor();
    }
    m_scroll = 0;
    touchAll();
}

void Vt::escDispatch(uchar c)
{
    switch (c) {
    case '7': saveCursor(); break;
    case '8': restoreCursor(); break;
    case 'D': index(); break;
    case 'E': m_cx = 0; index(); break;
    case 'M': reverseIndex(); break;
    case 'H': if (m_cx < m_cols) m_tabs[m_cx] = true; break;
    case 'c': { int c0 = m_cols, r0 = m_rows; m_history.clear(); m_cols = c0; m_rows = r0; reset(); break; }
    default: break;       // = > (keypad modes), \ (ST) and others: nothing to do
    }
}

void Vt::setMode(bool on)
{
    for (int i = 0; i < m_params.size(); i++) {
        int m = m_params.at(i);
        if (m_private == '?') {
            switch (m) {
            case 1: m_appCursor = on; break;
            case 6: m_origin = on; moveTo(0, 0); break;
            case 7: m_autowrap = on; break;
            case 25: m_cursorVisible = on; touch(m_cy); break;
            case 47: case 1047: switchScreen(on, false); break;
            case 1048: if (on) saveCursor(); else restoreCursor(); break;
            case 1049:
                if (on) { saveCursor(); switchScreen(true, false); }
                else { switchScreen(false, false); restoreCursor(); }
                break;
            case 2004: m_bracketedPaste = on; break;
            default: break;
            }
        } else if (!m_private) {
            if (m == 4) m_insert = on;
            else if (m == 20) m_lnm = on;
        }
    }
}

void Vt::csiDispatch(uchar f)
{
    if (m_private == '?' || (m_private == 0 && (f == 'h' || f == 'l'))) {
        if (f == 'h' || f == 'l') { setMode(f == 'h'); return; }
        if (m_private == '?') return;          // DECRQM, XTSAVE...: ignored
    }
    if (m_private == '>') {
        if (f == 'c') m_replies += "\x1b[>0;10;1c";
        return;
    }
    if (m_private) return;
    if (!m_inter.isEmpty()) {
        if (m_inter == "!" && f == 'p') {      // DECSTR soft reset
            m_pen = Cell(); m_insert = m_origin = m_appCursor = false; m_autowrap = m_cursorVisible = true;
            m_top = 0; m_bottom = m_rows - 1;
        }
        return;                                 // DECSCUSR and friends
    }
    int n = param(0, 1);
    switch (f) {
    case '@': {
        Line &l = m_screen[m_cy];
        n = qMin(n, m_cols - m_cx);
        for (int x = m_cols - 1; x >= m_cx + n; x--) l[x] = l[x - n];
        eraseCells(m_cy, m_cx, m_cx + n);
        break;
    }
    case 'A': m_cy = qMax(m_cy >= m_top ? m_top : 0, m_cy - n); m_wrapPending = false; break;
    case 'B': case 'e': m_cy = qMin(m_cy <= m_bottom ? m_bottom : m_rows - 1, m_cy + n); m_wrapPending = false; break;
    case 'C': case 'a': m_cx = qMin(m_cols - 1, m_cx + n); m_wrapPending = false; break;
    case 'D': m_cx = qMax(0, qMin(m_cx, m_cols - 1) - n); m_wrapPending = false; break;
    case 'E': m_cx = 0; m_cy = qMin(m_cy <= m_bottom ? m_bottom : m_rows - 1, m_cy + n); m_wrapPending = false; break;
    case 'F': m_cx = 0; m_cy = qMax(m_cy >= m_top ? m_top : 0, m_cy - n); m_wrapPending = false; break;
    case 'G': case '`': m_cx = qBound(0, n - 1, m_cols - 1); m_wrapPending = false; break;
    case 'H': case 'f': moveTo(param(1, 1) - 1, param(0, 1) - 1); break;
    case 'd': moveTo(m_cx, n - 1); break;
    case 'I': for (int k = 0; k < n; k++) control(9); break;
    case 'Z':
        for (int k = 0; k < n && m_cx > 0; k++) { m_cx--; while (m_cx > 0 && !m_tabs.at(m_cx)) m_cx--; }
        m_wrapPending = false;
        break;
    case 'J': {
        int m = param(0, 0);
        if (m == 0) { eraseCells(m_cy, m_cx, m_cols); for (int y = m_cy + 1; y < m_rows; y++) eraseCells(y, 0, m_cols); }
        else if (m == 1) { eraseCells(m_cy, 0, m_cx + 1); for (int y = 0; y < m_cy; y++) eraseCells(y, 0, m_cols); }
        else if (m == 2) { for (int y = 0; y < m_rows; y++) eraseCells(y, 0, m_cols); }
        else if (m == 3) { m_history.clear(); m_scroll = 0; }
        break;
    }
    case 'K': {
        int m = param(0, 0);
        if (m == 0) eraseCells(m_cy, m_cx, m_cols);
        else if (m == 1) eraseCells(m_cy, 0, m_cx + 1);
        else eraseCells(m_cy, 0, m_cols);
        break;
    }
    case 'L': if (m_cy >= m_top && m_cy <= m_bottom) { scrollDown(m_cy, m_bottom, n); m_cx = 0; } break;
    case 'M': if (m_cy >= m_top && m_cy <= m_bottom) { scrollUp(m_cy, m_bottom, n, false); m_cx = 0; } break;
    case 'P': {
        Line &l = m_screen[m_cy];
        n = qMin(n, m_cols - m_cx);
        for (int x = m_cx; x < m_cols - n; x++) l[x] = l[x + n];
        eraseCells(m_cy, m_cols - n, m_cols);
        break;
    }
    case 'S': scrollUp(m_top, m_bottom, n, false); break;
    case 'T': scrollDown(m_top, m_bottom, n); break;
    case 'X': eraseCells(m_cy, m_cx, m_cx + n); break;
    case 'b': for (int k = 0; k < n && k < 4096; k++) put(m_lastChar); break;
    case 'c': if (param(0, 0) == 0) m_replies += "\x1b[?62;22c"; break;
    case 'g':
        if (param(0, 0) == 0 && m_cx < m_cols) m_tabs[m_cx] = false;
        else if (param(0, 0) == 3) m_tabs.fill(false);
        break;
    case 'm': sgr(); break;
    case 'n':
        if (param(0, 0) == 5) m_replies += "\x1b[0n";
        else if (param(0, 0) == 6) {
            int y = m_origin ? m_cy - m_top : m_cy;
            m_replies += QString("\x1b[%1;%2R").arg(y + 1).arg(m_cx + 1).toLatin1();
        }
        break;
    case 'r': {
        int t = param(0, 1) - 1, b = param(1, m_rows) - 1;
        b = qMin(b, m_rows - 1);
        if (t < b) { m_top = t; m_bottom = b; moveTo(0, 0); }
        break;
    }
    case 's': saveCursor(); break;
    case 'u': restoreCursor(); break;
    case 't':
        if (param(0, 0) == 18) m_replies += QString("\x1b[8;%1;%2t").arg(m_rows).arg(m_cols).toLatin1();
        break;
    default: break;
    }
    Q_UNUSED(f);
}

void Vt::sgr()
{
    const QVector<int> &p = m_params;
    const int n = p.size();
    int i = 0;
    while (i < n) {
        int v = p.at(i) < 0 ? 0 : p.at(i);
        // sub-parameters of this one (after ':')
        QVector<int> sub;
        int j = i + 1;
        while (j < n && m_sub.value(j)) sub.append(p.at(j++));
        if (v == 38 || v == 48) {
            int color = -1;
            if (!sub.isEmpty()) {
                // 38:5:n, 38:2:r:g:b or 38:2:<colour space>:r:g:b
                if (sub.at(0) == 5 && sub.size() >= 2) color = qBound(0, sub.at(1), 255);
                else if (sub.at(0) == 2 && sub.size() >= 4) {
                    int o = sub.size() >= 5 ? 2 : 1;
                    color = nearest256(qBound(0, sub.at(o), 255), qBound(0, sub.at(o + 1), 255), qBound(0, sub.at(o + 2), 255));
                }
                i = j;
            } else {
                int mode = i + 1 < n ? p.at(i + 1) : -1;
                if (mode == 5 && i + 2 < n) { color = qBound(0, p.at(i + 2), 255); i += 3; }
                else if (mode == 2 && i + 4 < n) {
                    color = nearest256(qBound(0, p.at(i + 2), 255), qBound(0, p.at(i + 3), 255), qBound(0, p.at(i + 4), 255));
                    i += 5;
                } else i = n;
            }
            if (color >= 0) { if (v == 38) m_pen.fg = quint16(color); else m_pen.bg = quint16(color); }
            continue;
        }
        if (v == 4 && !sub.isEmpty()) {          // 4:0 = no underline, 4:1..5 = some underline
            if (sub.at(0) == 0) m_pen.attr &= ~Cell::Underline; else m_pen.attr |= Cell::Underline;
            i = j;
            continue;
        }
        switch (v) {
        case 0: m_pen.attr = 0; m_pen.fg = Cell::DefaultFg; m_pen.bg = Cell::DefaultBg; break;
        case 1: m_pen.attr |= Cell::Bold; break;
        case 2: m_pen.attr |= Cell::Dim; break;
        case 3: m_pen.attr |= Cell::Italic; break;
        case 4: m_pen.attr |= Cell::Underline; break;
        case 5: case 6: m_pen.attr |= Cell::Blink; break;
        case 7: m_pen.attr |= Cell::Inverse; break;
        case 8: m_pen.attr |= Cell::Hidden; break;
        case 9: m_pen.attr |= Cell::Strike; break;
        case 21: m_pen.attr |= Cell::Underline; break;
        case 22: m_pen.attr &= ~(Cell::Bold | Cell::Dim); break;
        case 23: m_pen.attr &= ~Cell::Italic; break;
        case 24: m_pen.attr &= ~Cell::Underline; break;
        case 25: m_pen.attr &= ~Cell::Blink; break;
        case 27: m_pen.attr &= ~Cell::Inverse; break;
        case 28: m_pen.attr &= ~Cell::Hidden; break;
        case 29: m_pen.attr &= ~Cell::Strike; break;
        case 39: m_pen.fg = Cell::DefaultFg; break;
        case 49: m_pen.bg = Cell::DefaultBg; break;
        default:
            if (v >= 30 && v <= 37) m_pen.fg = quint16(v - 30);
            else if (v >= 40 && v <= 47) m_pen.bg = quint16(v - 40);
            else if (v >= 90 && v <= 97) m_pen.fg = quint16(v - 90 + 8);
            else if (v >= 100 && v <= 107) m_pen.bg = quint16(v - 100 + 8);
        }
        i = j;                                    // skips any unused sub-parameters
    }
}

void Vt::oscDispatch()
{
    int semi = m_osc.indexOf(';');
    if (semi < 0) return;
    QByteArray code = m_osc.left(semi);
    if (code == "0" || code == "2") {
        m_title = QString::fromUtf8(m_osc.mid(semi + 1));
        m_titleChanged = true;
    }
    m_osc.clear();
}

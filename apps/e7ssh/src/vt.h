#ifndef VT_H
#define VT_H

// An xterm-compatible terminal emulator core: parses the byte stream from
// the server into a grid of cells. No drawing here (see TerminalItem).
#include <QByteArray>
#include <QString>
#include <QVector>
#include <QList>

struct Cell {
    enum { Bold = 1, Dim = 2, Italic = 4, Underline = 8, Blink = 16, Inverse = 32, Hidden = 64, Strike = 128 };
    enum { DefaultFg = 256, DefaultBg = 257 };
    quint16 ch;
    quint16 fg, bg;     // 0-255 xterm palette, or DefaultFg / DefaultBg
    quint8 attr;
    Cell() : ch(' '), fg(DefaultFg), bg(DefaultBg), attr(0) {}
    bool operator==(const Cell &o) const { return ch == o.ch && fg == o.fg && bg == o.bg && attr == o.attr; }
};

typedef QVector<Cell> Line;

class Vt
{
public:
    Vt(int cols = 80, int rows = 24);

    void feed(const QByteArray &data);
    void resize(int cols, int rows);
    void reset();
    QByteArray takeReplies() { QByteArray r = m_replies; m_replies.clear(); return r; }

    int cols() const { return m_cols; }
    int rows() const { return m_rows; }
    // Row y of the view, scrolled back by scrollOffset() lines.
    const Line &viewLine(int y) const;
    int cursorX() const { return m_cx; }
    int cursorY() const { return m_cy; }
    bool cursorVisible() const { return m_cursorVisible && m_scroll == 0; }
    bool appCursorKeys() const { return m_appCursor; }
    bool bracketedPaste() const { return m_bracketedPaste; }
    bool altScreen() const { return m_alt; }
    QString title() const { return m_title; }
    int historySize() const { return m_history.size(); }
    int scrollOffset() const { return m_scroll; }
    void setScrollOffset(int n);
    QString lineText(int y) const;   // view row as text (trailing blanks trimmed)

    // Rows changed since the last clearDirty().
    bool isDirty(int y) const { return m_allDirty || (y >= 0 && y < m_dirty.size() && m_dirty.at(y)); }
    bool anyDirty() const { return m_allDirty || m_anyDirty; }
    void clearDirty();
    bool takeBell() { bool b = m_bell; m_bell = false; return b; }
    bool takeTitleChanged() { bool b = m_titleChanged; m_titleChanged = false; return b; }

    static quint32 paletteColor(int index);   // 0xRRGGBB for 0-255

private:
    enum State { Ground, Escape, EscInter, Csi, Osc, OscEsc, Dcs, DcsEsc };

    void put(uint ch);
    void control(uchar c);
    void escDispatch(uchar c);
    void csiDispatch(uchar c);
    void oscDispatch();
    void sgr();
    void setMode(bool on);
    int param(int i, int def) const { return (i < m_params.size() && m_params.at(i) > 0) ? m_params.at(i) : def; }

    void newline();
    void index();
    void reverseIndex();
    void scrollUp(int top, int bottom, int n, bool keepInHistory);
    void scrollDown(int top, int bottom, int n);
    void eraseCells(int y, int x0, int x1);
    void clampCursor();
    void moveTo(int x, int y);
    void touch(int y);
    void touchAll() { m_allDirty = true; }
    Cell blank() const;
    void switchScreen(bool alt, bool saveCursor);
    void saveCursor();
    void restoreCursor();

    int m_cols, m_rows;
    QVector<Line> m_screen;
    QVector<Line> m_altSaved;   // the main screen while the alternate one is shown
    QList<Line> m_history;
    int m_scroll;
    bool m_alt;

    int m_cx, m_cy;
    bool m_wrapPending;
    Cell m_pen;
    int m_top, m_bottom;
    bool m_origin, m_autowrap, m_insert, m_appCursor, m_cursorVisible, m_bracketedPaste, m_lnm;
    QVector<bool> m_tabs;
    int m_charset[2];           // 0 = ASCII, 1 = DEC special graphics, for G0 / G1
    int m_gl;                   // which of G0 / G1 is active
    struct Saved { int x, y; Cell pen; bool origin; int charset[2]; int gl; } m_saved, m_savedAlt;

    State m_state;
    QVector<int> m_params;      // -1: left empty
    QVector<bool> m_sub;        // parameter i came after ':' (38:2:r:g:b)
    QByteArray m_inter;
    char m_private;
    QByteArray m_osc;
    uint m_utf8, m_utf8Need;
    uint m_lastChar;

    QVector<bool> m_dirty;
    bool m_allDirty, m_anyDirty;
    QByteArray m_replies;
    QString m_title;
    bool m_bell, m_titleChanged;
};

#endif

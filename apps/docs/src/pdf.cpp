#include "pdf.h"
#include "zip.h"
#include <QFile>
#include <QBuffer>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QTransform>
#include <QFontMetricsF>
#include <QStack>
#include <QSet>
#include <QTextCodec>
#include <qmath.h>

// ======================================================================================
// Lexer / parser
// ======================================================================================
namespace {

inline bool isWs(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
inline bool isDelim(char c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
inline int hexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

struct Parser {
    const char *p, *end;
    Parser(const char *b, const char *e) : p(b), end(e) {}
    Parser(const QByteArray &a, int from = 0) : p(a.constData() + from), end(a.constData() + a.size()) {}

    void skipWs()
    {
        while (p < end) {
            if (isWs(*p)) p++;
            else if (*p == '%') { while (p < end && *p != '\n' && *p != '\r') p++; }
            else break;
        }
    }
    bool atEnd() { skipWs(); return p >= end; }

    // One token; arrays/dicts are returned as Op "[" "]" "<<" ">>".
    bool token(PdfObj &o)
    {
        skipWs();
        if (p >= end) return false;
        o = PdfObj();
        const char c = *p;
        if (c == '(') {
            o.t = PdfObj::Str;
            int depth = 1; p++;
            QByteArray &s = o.s;
            while (p < end) {
                char ch = *p++;
                if (ch == '\\' && p < end) {
                    ch = *p++;
                    switch (ch) {
                    case 'n': s += '\n'; break; case 'r': s += '\r'; break; case 't': s += '\t'; break;
                    case 'b': s += '\b'; break; case 'f': s += '\f'; break;
                    case '\r': if (p < end && *p == '\n') p++; break;
                    case '\n': break;
                    default:
                        if (ch >= '0' && ch <= '7') {
                            int v = ch - '0';
                            for (int k = 0; k < 2 && p < end && *p >= '0' && *p <= '7'; k++) v = v * 8 + (*p++ - '0');
                            s += char(v);
                        } else s += ch;
                    }
                } else if (ch == '(') { depth++; s += ch; }
                else if (ch == ')') { if (--depth == 0) break; s += ch; }
                else s += ch;
            }
            return true;
        }
        if (c == '<') {
            if (p + 1 < end && p[1] == '<') { p += 2; o.t = PdfObj::Op; o.s = "<<"; return true; }
            p++;
            o.t = PdfObj::Str;
            int hi = -1;
            while (p < end && *p != '>') {
                const int v = hexVal(*p++);
                if (v < 0) continue;
                if (hi < 0) hi = v; else { o.s += char(hi * 16 + v); hi = -1; }
            }
            if (hi >= 0) o.s += char(hi * 16);
            p++;
            return true;
        }
        if (c == '>') {
            p += (p + 1 < end && p[1] == '>') ? 2 : 1;
            o.t = PdfObj::Op; o.s = ">>"; return true;
        }
        if (c == '[' || c == ']' || c == '{' || c == '}') { p++; o.t = PdfObj::Op; o.s = QByteArray(1, c); return true; }
        if (c == '/') {
            p++;
            o.t = PdfObj::Name;
            while (p < end && !isWs(*p) && !isDelim(*p)) {
                if (*p == '#' && p + 2 < end && hexVal(p[1]) >= 0 && hexVal(p[2]) >= 0) { o.s += char(hexVal(p[1]) * 16 + hexVal(p[2])); p += 3; }
                else o.s += *p++;
            }
            return true;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            const char *s = p;
            p++;
            while (p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) p++;
            o.t = PdfObj::Num;
            o.n = QByteArray(s, p - s).toDouble();
            return true;
        }
        const char *s = p;
        while (p < end && !isWs(*p) && !isDelim(*p)) p++;
        if (p == s) { p++; return token(o); }      // stray delimiter
        o.t = PdfObj::Op;
        o.s = QByteArray(s, p - s);
        if (o.s == "true" || o.s == "false") { o.t = PdfObj::Bool; o.n = o.s == "true"; }
        else if (o.s == "null") o.t = PdfObj::Null;
        return true;
    }

    // A whole value; "N G R" references when refs is set.
    bool value(PdfObj &o, bool refs, int depth = 0)
    {
        if (!token(o)) return false;
        if (depth > 64) return true;
        if (o.t == PdfObj::Op && o.s == "[") {
            PdfObj arr; arr.t = PdfObj::Array;
            PdfObj v;
            while (value(v, refs, depth + 1)) {
                if (v.t == PdfObj::Op && v.s == "]") break;
                arr.a << v;
            }
            o = arr;
        } else if (o.t == PdfObj::Op && o.s == "<<") {
            PdfObj dict; dict.t = PdfObj::Dict;
            PdfObj k, v;
            while (value(k, refs, depth + 1)) {
                if (k.t == PdfObj::Op && k.s == ">>") break;
                if (k.t != PdfObj::Name) continue;
                if (!value(v, refs, depth + 1)) break;
                if (v.t == PdfObj::Op && v.s == ">>") { dict.d[k.s] = PdfObj(); break; }
                dict.d[k.s] = v;
            }
            o = dict;
        } else if (refs && o.t == PdfObj::Num && o.n >= 0 && o.n == int(o.n)) {
            const char *save = p;
            PdfObj g, r;
            if (token(g) && g.t == PdfObj::Num && token(r) && r.t == PdfObj::Op && r.s == "R") {
                o.t = PdfObj::Ref; o.gen = g.toInt();
            } else p = save;
        }
        return true;
    }
};

// ---- filters ---------------------------------------------------------------------------
QByteArray asciiHex(const QByteArray &in)
{
    QByteArray o; int hi = -1;
    for (int k = 0; k < in.size() && in[k] != '>'; k++) {
        const int v = hexVal(in[k]);
        if (v < 0) continue;
        if (hi < 0) hi = v; else { o += char(hi * 16 + v); hi = -1; }
    }
    if (hi >= 0) o += char(hi * 16);
    return o;
}

QByteArray ascii85(const QByteArray &in)
{
    QByteArray o;
    quint32 tuple = 0; int count = 0;
    int k = 0;
    if (in.startsWith("<~")) k = 2;
    for (; k < in.size(); k++) {
        const char c = in[k];
        if (c == '~') break;
        if (isWs(c)) continue;
        if (c == 'z' && count == 0) { o += QByteArray(4, '\0'); continue; }
        if (c < '!' || c > 'u') continue;
        tuple = tuple * 85 + (c - '!');
        if (++count == 5) {
            o += char(tuple >> 24); o += char(tuple >> 16); o += char(tuple >> 8); o += char(tuple);
            tuple = 0; count = 0;
        }
    }
    if (count > 1) {
        for (int c = count; c < 5; c++) tuple = tuple * 85 + 84;
        for (int c = 0; c < count - 1; c++) o += char(tuple >> (24 - 8 * c));
    }
    return o;
}

QByteArray lzw(const QByteArray &in, int early)
{
    QByteArray o;
    QList<QByteArray> table;
    int bits = 9, pos = 0;
    const int total = in.size() * 8;
    QByteArray prev;
    bool havePrev = false;
    for (;;) {
        if (pos + bits > total) break;
        int code = 0;
        for (int b = 0; b < bits; b++, pos++) code = (code << 1) | ((uchar(in[pos >> 3]) >> (7 - (pos & 7))) & 1);
        if (code == 256) { table.clear(); bits = 9; havePrev = false; continue; }
        if (code == 257) break;
        QByteArray entry;
        if (code < 256) entry = QByteArray(1, char(code));
        else if (code - 258 < table.size()) entry = table[code - 258];
        else if (havePrev) entry = prev + prev[0];
        else break;
        o += entry;
        if (o.size() > InflateLimit) break;
        if (havePrev && table.size() + 258 < 4096) table << (prev + entry[0]);
        prev = entry; havePrev = true;
        const int next = table.size() + 258 + early;
        if (next >= 4096) bits = 12; else if (next >= 2048) bits = 12; else if (next >= 1024) bits = 11; else if (next >= 512) bits = 10;
    }
    return o;
}

QByteArray runLength(const QByteArray &in)
{
    QByteArray o;
    for (int k = 0; k < in.size();) {
        const int len = uchar(in[k++]);
        if (len == 128) break;
        if (len < 128) { o += in.mid(k, len + 1); k += len + 1; }
        else if (k < in.size()) { o += QByteArray(257 - len, in[k]); k++; }
        if (o.size() > InflateLimit) break;
    }
    return o;
}

QByteArray pngPredictor(const QByteArray &in, int colors, int bpc, int columns)
{
    if (colors < 1 || colors > 32 || bpc < 1 || bpc > 16 || columns < 1 || qint64(columns) * colors * bpc > 8 * 1024 * 1024)
        return QByteArray();
    const int bpp = qMax(1, (colors * bpc + 7) / 8);
    const int rowLen = (columns * colors * bpc + 7) / 8;
    QByteArray o;
    QByteArray prev(rowLen, '\0');
    for (int k = 0; k + 1 + rowLen <= in.size(); k += rowLen + 1) {
        const int type = uchar(in[k]);
        QByteArray row = in.mid(k + 1, rowLen);
        uchar *r = (uchar *)row.data();
        const uchar *u = (const uchar *)prev.constData();
        for (int i = 0; i < rowLen; i++) {
            const int a = i >= bpp ? r[i - bpp] : 0, b = u[i], c = i >= bpp ? u[i - bpp] : 0;
            switch (type) {
            case 1: r[i] += a; break;
            case 2: r[i] += b; break;
            case 3: r[i] += (a + b) / 2; break;
            case 4: { const int pp = a + b - c, pa = qAbs(pp - a), pb = qAbs(pp - b), pc = qAbs(pp - c);
                      r[i] += (pa <= pb && pa <= pc) ? a : pb <= pc ? b : c; break; }
            default: break;
            }
        }
        o += row; prev = row;
    }
    return o;
}

// ---- encodings -----------------------------------------------------------------------
const ushort kWin[32] = { 0x20AC,0,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,0x02C6,0x2030,0x0160,0x2039,0x0152,0,0x017D,0,
                          0,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x02DC,0x2122,0x0161,0x203A,0x0153,0,0x017E,0x0178 };
const ushort kMacHigh[128] = {
    0xC4,0xC5,0xC7,0xC9,0xD1,0xD6,0xDC,0xE1,0xE0,0xE2,0xE4,0xE3,0xE5,0xE7,0xE9,0xE8,0xEA,0xEB,0xED,0xEC,0xEE,0xEF,0xF1,0xF3,0xF2,0xF4,0xF6,0xF5,0xFA,0xF9,0xFB,0xFC,
    0x2020,0xB0,0xA2,0xA3,0xA7,0x2022,0xB6,0xDF,0xAE,0xA9,0x2122,0xB4,0xA8,0x2260,0xC6,0xD8,0x221E,0xB1,0x2264,0x2265,0xA5,0xB5,0x2202,0x2211,0x220F,0x3C0,0x222B,0xAA,0xBA,0x3A9,0xE6,0xF8,
    0xBF,0xA1,0xAC,0x221A,0x192,0x2248,0x2206,0xAB,0xBB,0x2026,0xA0,0xC0,0xC3,0xD5,0x152,0x153,0x2013,0x2014,0x201C,0x201D,0x2018,0x2019,0xF7,0x25CA,0xFF,0x178,0x2044,0x20AC,0x2039,0x203A,0xFB01,0xFB02,
    0x2021,0xB7,0x201A,0x201E,0x2030,0xC2,0xCA,0xC1,0xCB,0xC8,0xCD,0xCE,0xCF,0xCC,0xD3,0xD4,0xF8FF,0xD2,0xDA,0xDB,0xD9,0x131,0x2C6,0x2DC,0xAF,0x2D8,0x2D9,0x2DA,0xB8,0x2DD,0x2DB,0x2C7 };

const char *const kLatin1Names[64] = {
    "Agrave","Aacute","Acircumflex","Atilde","Adieresis","Aring","AE","Ccedilla","Egrave","Eacute","Ecircumflex","Edieresis","Igrave","Iacute","Icircumflex","Idieresis",
    "Eth","Ntilde","Ograve","Oacute","Ocircumflex","Otilde","Odieresis","multiply","Oslash","Ugrave","Uacute","Ucircumflex","Udieresis","Yacute","Thorn","germandbls",
    "agrave","aacute","acircumflex","atilde","adieresis","aring","ae","ccedilla","egrave","eacute","ecircumflex","edieresis","igrave","iacute","icircumflex","idieresis",
    "eth","ntilde","ograve","oacute","ocircumflex","otilde","odieresis","divide","oslash","ugrave","uacute","ucircumflex","udieresis","yacute","thorn","ydieresis" };
const char *const kAsciiNames[95] = {
    "space","exclam","quotedbl","numbersign","dollar","percent","ampersand","quotesingle","parenleft","parenright","asterisk","plus","comma","hyphen","period","slash",
    "zero","one","two","three","four","five","six","seven","eight","nine","colon","semicolon","less","equal","greater","question","at",
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    "bracketleft","backslash","bracketright","asciicircum","underscore","grave",
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    "braceleft","bar","braceright","asciitilde" };
struct NamedGlyph { const char *name; ushort u; };
const NamedGlyph kGlyphs[] = {
    {"quoteright",0x2019},{"quoteleft",0x2018},{"bullet",0x2022},{"endash",0x2013},{"emdash",0x2014},{"quotedblleft",0x201C},{"quotedblright",0x201D},
    {"quotesinglbase",0x201A},{"quotedblbase",0x201E},{"ellipsis",0x2026},{"fi",0xFB01},{"fl",0xFB02},{"copyright",0xA9},{"registered",0xAE},{"trademark",0x2122},
    {"degree",0xB0},{"section",0xA7},{"paragraph",0xB6},{"dagger",0x2020},{"daggerdbl",0x2021},{"Euro",0x20AC},{"minus",0x2212},{"plusminus",0xB1},
    {"periodcentered",0xB7},{"guillemotleft",0xAB},{"guillemotright",0xBB},{"nbspace",0xA0},{"nonbreakingspace",0xA0},{"exclamdown",0xA1},{"cent",0xA2},{"sterling",0xA3},
    {"currency",0xA4},{"yen",0xA5},{"brokenbar",0xA6},{"dieresis",0xA8},{"ordfeminine",0xAA},{"logicalnot",0xAC},{"sfthyphen",0xAD},{"macron",0xAF},{"twosuperior",0xB2},
    {"threesuperior",0xB3},{"acute",0xB4},{"mu",0xB5},{"cedilla",0xB8},{"onesuperior",0xB9},{"ordmasculine",0xBA},{"onequarter",0xBC},{"onehalf",0xBD},{"threequarters",0xBE},
    {"questiondown",0xBF},{"dotlessi",0x131},{"OE",0x152},{"oe",0x153},{"Scaron",0x160},{"scaron",0x161},{"Zcaron",0x17D},{"zcaron",0x17E},{"Ydieresis",0x178},
    {"florin",0x192},{"circumflex",0x2C6},{"tilde",0x2DC},{"perthousand",0x2030},{"guilsinglleft",0x2039},{"guilsinglright",0x203A},{"fraction",0x2044},{"arrowright",0x2192},
    {"arrowleft",0x2190},{"checkmark",0x2713},{"afii61352",0x2116},{"afii10023",0x401},{"afii10071",0x451},{"afii10055",0x404},{"afii10103",0x454},{"afii10056",0x406},
    {"afii10104",0x456},{"afii10057",0x407},{"afii10105",0x457},{"afii10050",0x490},{"afii10098",0x491},{0,0} };

ushort glyphUnicode(const QByteArray &name)
{
    if (name.size() == 1) return uchar(name[0]);
    for (int k = 0; k < 95; k++) if (kAsciiNames[k] && name == kAsciiNames[k]) return 32 + k;
    for (int k = 0; k < 64; k++) if (name == kLatin1Names[k]) return 0xC0 + k;
    for (int k = 0; kGlyphs[k].name; k++) if (name == kGlyphs[k].name) return kGlyphs[k].u;
    if (name.startsWith("uni") && name.size() >= 7) { bool ok; const ushort u = name.mid(3, 4).toUShort(&ok, 16); if (ok) return u; }
    if (name.startsWith("u") && name.size() >= 5) { bool ok; const ushort u = name.mid(1, 4).toUShort(&ok, 16); if (ok) return u; }
    if (name.startsWith("afii100")) {
        const int n = name.mid(4).toInt();
        if (n >= 10017 && n <= 10022) return 0x410 + n - 10017;
        if (n >= 10024 && n <= 10049) return 0x416 + n - 10024;
        if (n >= 10065 && n <= 10070) return 0x430 + n - 10065;
        if (n >= 10072 && n <= 10097) return 0x436 + n - 10072;
    }
    return 0;
}

// Advance widths of the standard fonts (32..126), when a PDF doesn't give them.
const short kHelv[95] = {278,278,355,556,556,889,667,191,333,333,389,584,278,333,278,278,556,556,556,556,556,556,556,556,556,556,278,278,584,584,584,556,1015,
    667,667,722,722,667,611,778,722,278,500,667,556,833,722,778,667,778,722,667,611,722,667,944,667,667,611,278,278,278,469,556,333,
    556,556,500,556,556,278,556,556,222,222,500,222,833,556,556,556,556,333,500,278,556,500,722,500,500,500,334,260,334,584};
const short kHelvB[95] = {278,333,474,556,556,889,722,238,333,333,389,584,278,333,278,278,556,556,556,556,556,556,556,556,556,556,333,333,584,584,584,611,975,
    722,722,722,722,667,611,778,722,278,556,722,611,833,722,778,667,778,722,667,611,722,667,944,667,667,611,333,278,333,584,556,333,
    556,611,556,611,556,333,611,611,278,278,556,278,889,611,611,611,611,389,556,333,611,556,778,556,556,500,389,280,389,584};
const short kTimes[95] = {250,333,408,500,500,833,778,180,333,333,500,564,250,333,250,278,500,500,500,500,500,500,500,500,500,500,278,278,564,564,564,444,921,
    722,667,667,722,611,556,722,722,333,389,722,611,889,722,722,556,722,667,556,611,722,722,944,722,722,611,333,278,333,469,500,333,
    444,500,444,500,444,333,500,500,278,278,500,278,778,500,500,500,500,333,389,278,500,500,722,500,500,444,480,200,480,541};
const short kTimesB[95] = {250,333,555,500,500,1000,833,278,333,333,500,570,250,333,250,278,500,500,500,500,500,500,500,500,500,500,333,333,570,570,570,500,930,
    722,667,722,722,667,611,778,778,389,500,778,667,944,722,778,611,778,722,556,667,722,722,1000,722,722,667,333,278,333,581,500,333,
    500,556,444,556,444,333,500,556,278,333,556,278,833,556,500,556,556,444,389,333,556,500,722,500,500,444,394,220,394,520};

} // namespace

// ======================================================================================
// Fonts
// ======================================================================================
class PdfFont
{
public:
    bool twoByte;
    QHash<int, QString> toUni;
    QHash<int, double> widths;      // glyph space (1/1000)
    double defaultWidth;
    const short *stdWidths;
    QFont qfont;
    QHash<int, double> qtWidths;    // cache: our font's width of a code, in 1/1000 em
    bool symbolic;

    PdfFont() : twoByte(false), defaultWidth(0), stdWidths(0), symbolic(false) {}

    QString unicode(int code) const
    {
        QHash<int, QString>::const_iterator it = toUni.find(code);
        if (it != toUni.end()) {
            // Symbol-font bullets come through in the private use area.
            const QString &u = it.value();
            if (u.size() == 1 && u[0].unicode() >= 0xF000 && u[0].unicode() <= 0xF0FF) {
                const int c = u[0].unicode() - 0xF000;
                return c == 0xB7 || c == 0xA7 || c == 0x6C || c == 0x6E ? QString(QChar(0x2022)) : c >= 0x20 && c < 0x7F ? QString(QChar(c)) : QString(QChar(0x2022));
            }
            return u;
        }
        if (twoByte) return QString();
        return QString(QChar(code));
    }
    double width(int code)
    {
        QHash<int, double>::const_iterator it = widths.find(code);
        if (it != widths.end() && it.value() > 0) return it.value();
        if (stdWidths && !twoByte) {
            const QString u = unicode(code);
            if (u.size() == 1 && u[0].unicode() >= 32 && u[0].unicode() <= 126) return stdWidths[u[0].unicode() - 32];
        }
        if (defaultWidth > 0 && (twoByte || !widths.isEmpty())) return defaultWidth;
        return ourWidth(code);
    }
    double ourWidth(int code)
    {
        QHash<int, double>::const_iterator it = qtWidths.find(code);
        if (it != qtWidths.end()) return it.value();
        const QString u = unicode(code);
        QFontMetricsF fm(qfont);
        const double w = u.isEmpty() ? 500 : fm.width(u) * 1000.0 / qfont.pixelSize();
        qtWidths[code] = w;
        return w;
    }
};

static void parseToUnicode(const QByteArray &cmap, QHash<int, QString> &out)
{
    Parser ps(cmap);
    PdfObj t;
    while (ps.token(t)) {
        if (t.t == PdfObj::Op && t.s == "beginbfchar") {
            PdfObj a, b;
            while (ps.token(a) && !(a.t == PdfObj::Op && a.s == "endbfchar")) {
                if (!ps.token(b)) break;
                int code = 0;
                for (int k = 0; k < a.s.size(); k++) code = (code << 8) | uchar(a.s[k]);
                QString u;
                for (int k = 0; k + 1 < b.s.size(); k += 2) u += QChar((uchar(b.s[k]) << 8) | uchar(b.s[k + 1]));
                out[code] = u;
            }
        } else if (t.t == PdfObj::Op && t.s == "beginbfrange") {
            PdfObj lo, hi, dst;
            while (ps.token(lo) && !(lo.t == PdfObj::Op && lo.s == "endbfrange")) {
                if (!ps.token(hi)) break;
                if (!ps.value(dst, false)) break;
                int a = 0, b = 0;
                for (int k = 0; k < lo.s.size(); k++) a = (a << 8) | uchar(lo.s[k]);
                for (int k = 0; k < hi.s.size(); k++) b = (b << 8) | uchar(hi.s[k]);
                if (b - a > 65535 || b < a) continue;
                if (dst.t == PdfObj::Array) {
                    for (int c = a; c <= b && c - a < dst.a.size(); c++) {
                        const QByteArray &d = dst.a[c - a].s;
                        QString u;
                        for (int k = 0; k + 1 < d.size(); k += 2) u += QChar((uchar(d[k]) << 8) | uchar(d[k + 1]));
                        out[c] = u;
                    }
                } else if (dst.s.size() >= 2) {
                    QString base;
                    for (int k = 0; k + 1 < dst.s.size(); k += 2) base += QChar((uchar(dst.s[k]) << 8) | uchar(dst.s[k + 1]));
                    for (int c = a; c <= b; c++) {
                        QString u = base;
                        u[u.size() - 1] = QChar(base[base.size() - 1].unicode() + (c - a));
                        out[c] = u;
                    }
                }
            }
        }
    }
}

PdfFont *PdfDocument::font(const PdfObj &ref)
{
    const QString key = ref.t == PdfObj::Ref ? QString::number(ref.toInt()) : QString();
    if (!key.isEmpty() && m_fonts.contains(key)) return m_fonts[key];
    PdfFont *f = new PdfFont;
    if (!key.isEmpty()) m_fonts[key] = f;
    else m_fonts[QString("d%1").arg(m_fonts.size())] = f;     // owned for deletion

    const PdfObj dict = resolve(ref);
    const QByteArray subtype = resolve(dict["Subtype"]).s;
    QByteArray base = resolve(dict["BaseFont"]).s;
    PdfObj desc = resolve(dict["FontDescriptor"]);
    f->twoByte = subtype == "Type0";
    PdfObj descendant;
    if (f->twoByte) {
        PdfObj arr = resolve(dict["DescendantFonts"]);
        if (arr.t == PdfObj::Array && !arr.a.isEmpty()) descendant = resolve(arr.a[0]);
        desc = resolve(descendant["FontDescriptor"]);
        f->defaultWidth = descendant.d.contains("DW") ? resolve(descendant["DW"]).n : 1000;
        PdfObj w = resolve(descendant["W"]);
        for (int k = 0; k + 1 < w.a.size();) {
            const int c = resolve(w.a[k]).toInt();
            PdfObj next = resolve(w.a[k + 1]);
            if (next.t == PdfObj::Array) {
                for (int j = 0; j < next.a.size(); j++) f->widths[c + j] = resolve(next.a[j]).n;
                k += 2;
            } else if (k + 2 < w.a.size()) {
                const int c2 = next.toInt();
                const double v = resolve(w.a[k + 2]).n;
                for (int j = c; j <= c2 && j - c < 65536; j++) f->widths[j] = v;
                k += 3;
            } else break;
        }
    } else {
        const int first = resolve(dict["FirstChar"]).toInt();
        PdfObj w = resolve(dict["Widths"]);
        for (int k = 0; k < w.a.size(); k++) f->widths[first + k] = resolve(w.a[k]).n;
        f->defaultWidth = resolve(desc["MissingWidth"]).n;
    }
    const int flags = resolve(desc["Flags"]).toInt();
    f->symbolic = (flags & 4) && !(flags & 32);

    // Simple-font encoding
    if (!f->twoByte) {
        PdfObj enc = resolve(dict["Encoding"]);
        QByteArray baseEnc = enc.t == PdfObj::Name ? enc.s : resolve(enc["BaseEncoding"]).s;
        for (int c = 0; c < 256; c++) {
            ushort u = c;
            if (baseEnc == "MacRomanEncoding" && c >= 128) u = kMacHigh[c - 128];
            else if (baseEnc != "MacRomanEncoding" && c >= 128 && c < 160) u = kWin[c - 128];
            else if (baseEnc != "WinAnsiEncoding" && baseEnc != "MacRomanEncoding" && !f->symbolic) {
                if (c == 39) u = 0x2019; else if (c == 96) u = 0x2018;
            }
            if (u) f->toUni[c] = QString(QChar(u));
        }
        PdfObj diff = resolve(enc["Differences"]);
        int code = 0;
        for (int k = 0; k < diff.a.size(); k++) {
            const PdfObj d = resolve(diff.a[k]);
            if (d.t == PdfObj::Num) code = d.toInt();
            else if (d.t == PdfObj::Name) {
                const ushort u = glyphUnicode(d.s);
                if (u) f->toUni[code] = QString(QChar(u));
                code++;
            }
        }
    }
    PdfObj tu = resolve(dict["ToUnicode"]);
    if (tu.hasStream) parseToUnicode(streamData(tu), f->toUni);

    // Our stand-in font
    const int plus = base.indexOf('+');
    if (plus == 6) base = base.mid(7);
    const QString name = QString::fromLatin1(base).toLower();
    const bool bold = name.contains("bold") || name.contains("black") || name.contains("heavy") || name.contains("semibold") || (flags & 0x40000)
                      || resolve(desc["FontWeight"]).n >= 600;
    const bool italic = name.contains("italic") || name.contains("oblique") || (flags & 64);
    const bool mono = name.contains("courier") || name.contains("mono") || name.contains("consol") || (flags & 1);
    const bool serif = !mono && (name.contains("times") || name.contains("serif") || name.contains("georgia") || name.contains("garamond")
                                 || name.contains("roman") || name.contains("cambria") || name.contains("book") || name.contains("minion")
                                 || ((flags & 2) && !name.contains("sans") && !name.contains("arial") && !name.contains("helvetica")));
    if (subtype != "Type0" && !dict.d.contains("Widths")) {
        if (name.startsWith("helvetica") || name.startsWith("arial")) f->stdWidths = bold ? kHelvB : kHelv;
        else if (name.startsWith("times")) f->stdWidths = bold ? kTimesB : kTimes;
        else if (name.startsWith("courier")) f->defaultWidth = 600;
    }
    QFont qf;
#ifndef Q_OS_SYMBIAN
    qf.setFamily(mono ? "DejaVu Sans Mono" : serif ? "DejaVu Serif" : "DejaVu Sans");
#endif
    qf.setStyleHint(mono ? QFont::TypeWriter : serif ? QFont::Serif : QFont::SansSerif);
    qf.setPixelSize(100);
    qf.setBold(bold);
    qf.setItalic(italic);
    qf.setKerning(false);
    f->qfont = qf;
    return f;
}

// ======================================================================================
// Document structure
// ======================================================================================
PdfDocument::PdfDocument() : m_encrypted(false), m_depth(0), m_treeNodes(0) {}
PdfDocument::~PdfDocument() { qDeleteAll(m_fonts); }

void PdfDocument::scanObjects()
{
    const char *d = m_data.constData();
    const int n = m_data.size();
    int at = 0;
    while ((at = m_data.indexOf("obj", at)) >= 0) {
        const int objAt = at;
        at += 3;
        if (objAt < 4 || !isWs(d[objAt - 1])) continue;
        if (at < n && !isWs(d[at]) && !isDelim(d[at])) continue;
        int p = objAt - 1;
        while (p > 0 && isWs(d[p])) p--;
        int e = p;
        while (p >= 0 && d[p] >= '0' && d[p] <= '9') p--;
        if (p == e || p < 0 || !isWs(d[p])) continue;
        while (p > 0 && isWs(d[p])) p--;
        int e2 = p;
        while (p >= 0 && d[p] >= '0' && d[p] <= '9') p--;
        if (p == e2) continue;
        if (p >= 0 && !isWs(d[p]) && !isDelim(d[p])) continue;
        const int num = QByteArray(d + p + 1, e2 - p).toInt();
        if (num <= 0 || num > 10000000) continue;
        m_offsets[num] = objAt + 3;            // later definitions (incremental updates) win
    }
}

PdfObj PdfDocument::parseAt(int offset, int num)
{
    Parser ps(m_data, offset);
    PdfObj o;
    if (!ps.value(o, true)) return PdfObj();
    PdfObj kw;
    const char *save = ps.p;
    if (o.t == PdfObj::Dict && ps.token(kw) && kw.t == PdfObj::Op && kw.s == "stream") {
        const char *p = ps.p;
        if (p < ps.end && *p == '\r') p++;
        if (p < ps.end && *p == '\n') p++;
        const int start = p - m_data.constData();
        int len = -1;
        PdfObj l = o["Length"];
        if (l.t == PdfObj::Num) len = l.toInt();
        else if (l.t == PdfObj::Ref && l.toInt() != num && m_depth < 8) { m_depth++; len = resolve(l).toInt(); m_depth--; }
        bool good = false;
        if (len >= 0 && len <= m_data.size() - start) {
            int q = start + len;
            while (q < m_data.size() && isWs(m_data[q])) q++;
            good = m_data.mid(q, 9) == "endstream";
        }
        if (!good) {
            const int endAt = m_data.indexOf("endstream", start);
            len = (endAt < 0 ? m_data.size() : endAt) - start;
            while (len > 0 && (m_data[start + len - 1] == '\n' || m_data[start + len - 1] == '\r')) len--;
        }
        o.hasStream = true;
        o.stream = m_data.mid(start, len);
    } else ps.p = save;
    return o;
}

PdfObj PdfDocument::object(int num)
{
    QHash<int, PdfObj>::const_iterator it = m_cache.find(num);
    if (it != m_cache.end()) return it.value();
    if (m_depth > 32) return PdfObj();
    m_depth++;
    PdfObj o;
    if (m_offsets.contains(num)) o = parseAt(m_offsets[num], num);
    else if (m_inStream.contains(num)) {
        const QPair<int, int> loc = m_inStream[num];
        if (!m_objStmData.contains(loc.first)) {
            const PdfObj stm = object(loc.first);
            m_objStmData[loc.first] = streamData(stm);
        }
        const QByteArray data = m_objStmData[loc.first];
        const PdfObj stm = object(loc.first);
        const int count = resolve(stm["N"]).toInt(), first = resolve(stm["First"]).toInt();
        Parser hp(data.constData(), data.constData() + qMin(first, data.size()));
        PdfObj a, b;
        for (int k = 0; k < count && hp.token(a) && hp.token(b); k++)
            if (a.toInt() == num) {
                const qint64 at = qint64(first) + b.toInt();
                if (first >= 0 && at >= 0 && at <= data.size()) { Parser vp(data, int(at)); vp.value(o, true); }
                break;
            }
    }
    m_depth--;
    m_cache[num] = o;
    return o;
}

PdfObj PdfDocument::resolve(const PdfObj &o)
{
    if (o.t != PdfObj::Ref) return o;
    PdfObj r = object(o.toInt());
    for (int k = 0; k < 8 && r.t == PdfObj::Ref; k++) r = object(r.toInt());
    return r;
}

QByteArray PdfDocument::streamData(const PdfObj &stm)
{
    QByteArray data = stm.stream;
    PdfObj filters = resolve(stm["Filter"]), parms = resolve(stm["DecodeParms"]);
    if (filters.t == PdfObj::Name) { PdfObj a; a.t = PdfObj::Array; a.a << filters; filters = a; PdfObj p; p.t = PdfObj::Array; p.a << parms; parms = p; }
    for (int k = 0; k < filters.a.size(); k++) {
        const QByteArray f = resolve(filters.a[k]).s;
        const PdfObj parm = k < parms.a.size() ? resolve(parms.a[k]) : PdfObj();
        if (f == "FlateDecode" || f == "Fl") {
            bool ok;
            QByteArray out = inflateZlib(data, &ok);
            if (out.isEmpty()) out = inflateRaw(data, &ok);
            data = out;
            const int pred = resolve(parm["Predictor"]).toInt();
            if (pred >= 10) {
                const int colors = parm.d.contains("Colors") ? resolve(parm["Colors"]).toInt() : 1;
                const int bpc = parm.d.contains("BitsPerComponent") ? resolve(parm["BitsPerComponent"]).toInt() : 8;
                const int cols = parm.d.contains("Columns") ? resolve(parm["Columns"]).toInt() : 1;
                data = pngPredictor(data, colors, bpc, cols);
            }
        } else if (f == "ASCIIHexDecode" || f == "AHx") data = asciiHex(data);
        else if (f == "ASCII85Decode" || f == "A85") data = ascii85(data);
        else if (f == "LZWDecode" || f == "LZW") data = lzw(data, parm.d.contains("EarlyChange") ? resolve(parm["EarlyChange"]).toInt() : 1);
        else if (f == "RunLengthDecode" || f == "RL") data = runLength(data);
        else break;          // DCT/JPX/CCITT: left to the image code
        if (data.size() > InflateLimit) return QByteArray();
    }
    return data;
}

bool PdfDocument::load(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { m_error = "Couldn't open the file"; return false; }
    if (f.size() > 64 * 1024 * 1024) { m_error = "This PDF is too big for the phone"; return false; }
    m_data = f.readAll();
    if (!m_data.startsWith("%PDF") && m_data.indexOf("%PDF") < 0) { m_error = "This isn't a PDF file"; return false; }
    scanObjects();

    // Objects packed in object streams
    if (m_data.contains("/ObjStm")) {
        const QList<int> nums = m_offsets.keys();
        for (int k = 0; k < nums.size(); k++) {
            const PdfObj o = object(nums[k]);
            if (!o.hasStream || !resolve(o["Type"]).is("ObjStm")) continue;
            const QByteArray data = streamData(o);
            m_objStmData[nums[k]] = data;
            const int count = resolve(o["N"]).toInt(), first = resolve(o["First"]).toInt();
            Parser hp(data.constData(), data.constData() + qMin(first, data.size()));
            PdfObj a, b;
            for (int i = 0; i < count && hp.token(a) && hp.token(b); i++)
                if (!m_offsets.contains(a.toInt()) && !m_inStream.contains(a.toInt())) m_inStream[a.toInt()] = qMakePair(nums[k], i);
        }
    }
    // Trailer: classic, or the newest cross-reference stream.
    int t = m_data.lastIndexOf("trailer");
    while (t >= 0) {
        Parser ps(m_data, t + 7);
        PdfObj tr;
        if (ps.value(tr, true) && tr.t == PdfObj::Dict) {
            for (QMap<QByteArray, PdfObj>::const_iterator it = tr.d.begin(); it != tr.d.end(); ++it)
                if (!m_trailer.d.contains(it.key())) m_trailer.d[it.key()] = it.value();
            m_trailer.t = PdfObj::Dict;
            if (m_trailer.d.contains("Root")) break;
        }
        t = t > 0 ? m_data.lastIndexOf("trailer", t - 1) : -1;
    }
    if (!m_trailer.d.contains("Root") && m_data.contains("/XRef")) {
        int best = -1;
        for (QHash<int, int>::const_iterator it = m_offsets.begin(); it != m_offsets.end(); ++it) {
            if (it.value() < best) continue;
            const PdfObj o = object(it.key());
            if (resolve(o["Type"]).is("XRef") && o.d.contains("Root")) { m_trailer = o; best = it.value(); }
        }
    }
    PdfObj root = resolve(m_trailer["Root"]);
    if (root.t != PdfObj::Dict) {       // damaged: look for the catalog
        for (QHash<int, int>::const_iterator it = m_offsets.begin(); it != m_offsets.end(); ++it) {
            const PdfObj o = object(it.key());
            if (resolve(o["Type"]).is("Catalog")) { root = o; break; }
        }
    }
    if (m_trailer.d.contains("Encrypt")) {
        m_encrypted = true;
        m_error = "This PDF is encrypted";
        return false;
    }
    collectPages(resolve(root["Pages"]), PdfObj(), QRectF(0, 0, 612, 792), 0, 0);
    if (m_pages.isEmpty()) { m_error = "No pages found: the file may be damaged"; return false; }
    return true;
}

static QRectF boxOf(const PdfObj &a, PdfDocument *doc)
{
    if (a.t != PdfObj::Array || a.a.size() < 4) return QRectF();
    const double x0 = doc->resolve(a.a[0]).n, y0 = doc->resolve(a.a[1]).n, x1 = doc->resolve(a.a[2]).n, y1 = doc->resolve(a.a[3]).n;
    return QRectF(QPointF(qMin(x0, x1), qMin(y0, y1)), QPointF(qMax(x0, x1), qMax(y0, y1)));
}

void PdfDocument::collectPages(const PdfObj &node, PdfObj res, QRectF box, int rotate, int depth)
{
    if (depth > 40 || node.t != PdfObj::Dict || m_pages.size() > 5000 || ++m_treeNodes > 20000) return;
    if (node.d.contains("Resources")) res = resolve(node["Resources"]);
    QRectF b = boxOf(resolve(node["MediaBox"]), this);
    if (b.isValid()) box = b;
    if (node.d.contains("Rotate")) rotate = resolve(node["Rotate"]).toInt();
    const PdfObj kids = resolve(node["Kids"]);
    if (kids.t == PdfObj::Array && !resolve(node["Type"]).is("Page")) {
        for (int k = 0; k < kids.a.size(); k++) collectPages(resolve(kids.a[k]), res, box, rotate, depth + 1);
        return;
    }
    Page p;
    p.dict = node; p.resources = res;
    QRectF crop = boxOf(resolve(node["CropBox"]), this);
    p.box = crop.isValid() ? crop.intersected(box) : box;
    if (!p.box.isValid() || p.box.width() < 1) p.box = QRectF(0, 0, 612, 792);
    p.rotate = ((rotate % 360) + 360) % 360;
    m_pages << p;
}

QSizeF PdfDocument::pageSize(int page) const
{
    if (page < 0 || page >= m_pages.size()) return QSizeF(612, 792);
    const Page &p = m_pages[page];
    return (p.rotate == 90 || p.rotate == 270) ? QSizeF(p.box.height(), p.box.width()) : p.box.size();
}

QString PdfDocument::title()
{
    const PdfObj info = resolve(m_trailer["Info"]);
    const QByteArray t = resolve(info["Title"]).s;
    if (t.startsWith("\xFE\xFF")) {
        QString s;
        for (int k = 2; k + 1 < t.size(); k += 2) s += QChar((uchar(t[k]) << 8) | uchar(t[k + 1]));
        return s;
    }
    return QString::fromLatin1(t);
}

// ======================================================================================
// Content streams
// ======================================================================================
struct PdfLine { QString text; double y, x0, x1, size; };
struct TextChar { QPointF pos; double size; double adv; QString u; };

class PdfRenderer
{
public:
    PdfRenderer(PdfDocument *doc, QPainter *p, const QTransform &device)
        : m_doc(doc), m_p(p), m_device(device), m_ops(0) {}

    struct ColorSpace { int n; QByteArray kind; PdfObj base; QByteArray lookup; int hival; int baseN; };
    struct State {
        QTransform ctm;
        QColor fill, stroke;
        ColorSpace fillCs, strokeCs;
        double lineWidth;
        int cap, join;
        double miter;
        // text
        PdfFont *font;
        double fontSize, charSpace, wordSpace, hscale, leading, rise;
        int mode;
        double fillAlpha, strokeAlpha;
    };
    QList<TextChar> chars;

    void run(const QByteArray &content, const PdfObj &resources, int depth = 0);
    void start(const QTransform &ctm)
    {
        m_s.ctm = ctm;
        m_s.fill = m_s.stroke = Qt::black;
        ColorSpace g; g.n = 1; g.kind = "DeviceGray"; g.hival = 0; g.baseN = 0;
        m_s.fillCs = m_s.strokeCs = g;
        m_s.lineWidth = 1; m_s.cap = 0; m_s.join = 0; m_s.miter = 10;
        m_s.font = 0; m_s.fontSize = 12; m_s.charSpace = m_s.wordSpace = 0; m_s.hscale = 1; m_s.leading = 0; m_s.rise = 0; m_s.mode = 0;
        m_s.fillAlpha = m_s.strokeAlpha = 1;
    }

private:
    ColorSpace colorSpace(const PdfObj &o, const PdfObj &res, int depth = 0);
    QColor color(const ColorSpace &cs, const QList<PdfObj> &args);
    void drawPath(bool fill, bool stroke, bool evenOdd);
    void showText(const QByteArray &s);
    void drawImage(const PdfObj &img, const PdfObj &res);
    QImage decodeImage(const PdfObj &img, const PdfObj &res, bool *isMask);
    void applyGs(const PdfObj &gs);

    PdfDocument *m_doc;
    QPainter *m_p;
    QTransform m_device;
    State m_s;
    QStack<State> m_stack;
    QPainterPath m_path;
    QPointF m_cur;
    bool m_pendingClip, m_clipEvenOdd;
    QTransform m_tm, m_tlm;
    int m_ops;
};

static QColor cmyk(double c, double m, double y, double k)
{
    return QColor::fromRgbF(qBound(0.0, (1 - c) * (1 - k), 1.0), qBound(0.0, (1 - m) * (1 - k), 1.0), qBound(0.0, (1 - y) * (1 - k), 1.0));
}

PdfRenderer::ColorSpace PdfRenderer::colorSpace(const PdfObj &obj, const PdfObj &res, int depth)
{
    ColorSpace cs; cs.n = 1; cs.kind = "DeviceGray"; cs.hival = 0; cs.baseN = 0;
    if (depth > 8) return cs;            // /CS0 naming itself, or Indexed on Indexed...
    PdfObj o = m_doc->resolve(obj);
    if (o.t == PdfObj::Name) {
        const QByteArray n = o.s;
        if (n == "DeviceRGB" || n == "RGB" || n == "CalRGB") { cs.n = 3; cs.kind = "DeviceRGB"; return cs; }
        if (n == "DeviceCMYK" || n == "CMYK") { cs.n = 4; cs.kind = "DeviceCMYK"; return cs; }
        if (n == "DeviceGray" || n == "G" || n == "CalGray") return cs;
        if (n == "Pattern") { cs.n = 0; cs.kind = "Pattern"; return cs; }
        const PdfObj named = m_doc->resolve(m_doc->resolve(res["ColorSpace"]).d.value(n));
        if (named.t != PdfObj::Null) return colorSpace(named, res, depth + 1);
        return cs;
    }
    if (o.t != PdfObj::Array || o.a.isEmpty()) return cs;
    const QByteArray kind = m_doc->resolve(o.a[0]).s;
    if (kind == "ICCBased" && o.a.size() > 1) {
        const int n = m_doc->resolve(m_doc->resolve(o.a[1])["N"]).toInt();
        cs.n = n == 4 ? 4 : n == 1 ? 1 : 3;
        cs.kind = cs.n == 4 ? "DeviceCMYK" : cs.n == 1 ? "DeviceGray" : "DeviceRGB";
    } else if (kind == "CalRGB" || kind == "Lab") { cs.n = 3; cs.kind = "DeviceRGB"; }
    else if (kind == "CalGray") { cs.n = 1; }
    else if ((kind == "Indexed" || kind == "I") && o.a.size() > 3) {
        const ColorSpace base = colorSpace(o.a[1], res, depth + 1);
        cs.n = 1; cs.kind = "Indexed"; cs.base = PdfObj(); cs.base.t = PdfObj::Name; cs.base.s = base.kind;
        // Only gray/RGB/CMYK bases, hival 0..255 and a lookup that covers it:
        // anything else would index outside the table.
        cs.baseN = base.n == 1 || base.n == 3 || base.n == 4 ? base.n : 0;
        cs.hival = qBound(0, m_doc->resolve(o.a[2]).toInt(), 255);
        const PdfObj lk = m_doc->resolve(o.a[3]);
        cs.lookup = lk.hasStream ? m_doc->streamData(lk) : lk.s;
        if (!cs.baseN || cs.lookup.size() < (cs.hival + 1) * cs.baseN) { cs.kind = "DeviceGray"; cs.baseN = 0; cs.hival = 0; cs.lookup.clear(); }
    } else if (kind == "Separation" || kind == "DeviceN") {
        cs.n = kind == "DeviceN" && o.a.size() > 1 ? qBound(1, m_doc->resolve(o.a[1]).a.size(), 32) : 1;
        cs.kind = "Tint";
    } else if (kind == "Pattern") { cs.n = 0; cs.kind = "Pattern"; }
    return cs;
}

QColor PdfRenderer::color(const ColorSpace &cs, const QList<PdfObj> &args)
{
    QList<double> v;
    for (int k = 0; k < args.size(); k++) if (args[k].t == PdfObj::Num) v << args[k].n;
    if (cs.kind == "Pattern") return QColor(150, 150, 150);
    if (cs.kind == "Indexed" && !v.isEmpty()) {
        const int i = qBound(0, int(qBound(0.0, v[0], 255.0)), cs.hival);
        const int n = cs.baseN;
        const uchar *l = (const uchar *)cs.lookup.constData();
        if ((i + 1) * n > cs.lookup.size()) return Qt::black;
        if (n == 3) return QColor(l[i * 3], l[i * 3 + 1], l[i * 3 + 2]);
        if (n == 4) return cmyk(l[i * 4] / 255.0, l[i * 4 + 1] / 255.0, l[i * 4 + 2] / 255.0, l[i * 4 + 3] / 255.0);
        return QColor(l[i], l[i], l[i]);
    }
    if (cs.kind == "Tint") { const double t = v.isEmpty() ? 1 : qBound(0.0, v[0], 1.0); return QColor::fromRgbF(1 - t, 1 - t, 1 - t); }
    if (v.size() >= 4 && cs.n == 4) return cmyk(v[0], v[1], v[2], v[3]);
    if (v.size() >= 3 && cs.n == 3) return QColor::fromRgbF(qBound(0.0, v[0], 1.0), qBound(0.0, v[1], 1.0), qBound(0.0, v[2], 1.0));
    if (!v.isEmpty()) { const double g = qBound(0.0, v[0], 1.0); return QColor::fromRgbF(g, g, g); }
    return Qt::black;
}

void PdfRenderer::applyGs(const PdfObj &gsIn)
{
    const PdfObj gs = m_doc->resolve(gsIn);
    if (gs.d.contains("LW")) m_s.lineWidth = m_doc->resolve(gs["LW"]).n;
    if (gs.d.contains("ca")) m_s.fillAlpha = m_doc->resolve(gs["ca"]).n;
    if (gs.d.contains("CA")) m_s.strokeAlpha = m_doc->resolve(gs["CA"]).n;
}

void PdfRenderer::drawPath(bool fill, bool stroke, bool evenOdd)
{
    if (m_p && !m_path.isEmpty()) {
        m_p->setTransform(m_s.ctm * m_device);
        QPainterPath path = m_path;
        path.setFillRule(evenOdd ? Qt::OddEvenFill : Qt::WindingFill);
        if (fill) {
            QColor c = m_s.fill; c.setAlphaF(qBound(0.0, m_s.fillAlpha, 1.0));
            m_p->fillPath(path, c);
        }
        if (stroke) {
            QColor c = m_s.stroke; c.setAlphaF(qBound(0.0, m_s.strokeAlpha, 1.0));
            QPen pen(c);
            // Hairlines: at least one device pixel.
            const double scale = qSqrt(qAbs(m_p->transform().determinant()));
            pen.setWidthF(m_s.lineWidth * scale < 0.8 ? 0.8 / qMax(scale, 1e-6) : m_s.lineWidth);
            pen.setCapStyle(m_s.cap == 1 ? Qt::RoundCap : m_s.cap == 2 ? Qt::SquareCap : Qt::FlatCap);
            pen.setJoinStyle(m_s.join == 1 ? Qt::RoundJoin : m_s.join == 2 ? Qt::BevelJoin : Qt::MiterJoin);
            pen.setMiterLimit(m_s.miter);
            m_p->strokePath(path, pen);
        }
    }
    if (m_pendingClip && m_p) {
        QPainterPath clip = (m_s.ctm * m_device).map(m_path);
        clip.setFillRule(m_clipEvenOdd ? Qt::OddEvenFill : Qt::WindingFill);
        m_p->setTransform(QTransform());
        m_p->setClipPath(clip, m_p->hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
    }
    m_pendingClip = false;
    m_path = QPainterPath();
}

void PdfRenderer::showText(const QByteArray &s)
{
    PdfFont *f = m_s.font;
    if (!f) return;
    const double fs = m_s.fontSize, th = m_s.hscale;
    const bool draw = m_p && m_s.mode != 3 && m_s.mode != 7;
    const int step = f->twoByte ? 2 : 1;
    QColor c = (m_s.mode == 1) ? m_s.stroke : m_s.fill;
    c.setAlphaF(qBound(0.0, m_s.fillAlpha, 1.0));
    if (draw) { m_p->setFont(f->qfont); m_p->setPen(c); }
    for (int k = 0; k + step <= s.size(); k += step) {
        const int code = step == 2 ? (uchar(s[k]) << 8) | uchar(s[k + 1]) : uchar(s[k]);
        const double w = f->width(code);
        const QString u = f->unicode(code);
        const QTransform trm = QTransform(fs * th, 0, 0, fs, 0, m_s.rise) * m_tm * m_s.ctm;
        const bool space = (step == 1 && code == 32) || u == " ";
        if (!u.isEmpty() && !u[0].isSpace() && u[0].unicode() >= 32) {
            if (draw) {
                // Fit our font's glyph to the PDF's advance (within reason), so
                // narrower or wider stand-in fonts don't leave gaps or overlap.
                const double ours = f->ourWidth(code);
                const double sx = (w > 0 && ours > 0) ? qBound(0.7, w / ours, 1.25) : 1.0;
                m_p->setTransform(QTransform(sx / 100.0, 0, 0, -1 / 100.0, 0, 0) * trm * m_device);
                m_p->drawText(QPointF(0, 0), u);
            }
            if (!m_p) {
                TextChar tc;
                tc.pos = trm.map(QPointF(0, 0));
                tc.size = qSqrt(trm.m21() * trm.m21() + trm.m22() * trm.m22());
                tc.adv = w / 1000.0 * qSqrt(trm.m11() * trm.m11() + trm.m12() * trm.m12());
                tc.u = u;
                chars << tc;
            }
        }
        const double tx = (w / 1000.0 * fs + m_s.charSpace + (space && step == 1 ? m_s.wordSpace : 0)) * th;
        m_tm = QTransform::fromTranslate(tx, 0) * m_tm;
    }
}

QImage PdfRenderer::decodeImage(const PdfObj &img, const PdfObj &res, bool *isMask)
{
    const int w = m_doc->resolve(img["Width"]).toInt(), h = m_doc->resolve(img["Height"]).toInt();
    *isMask = m_doc->resolve(img["ImageMask"]).n != 0;
    if (w <= 0 || h <= 0 || qint64(w) * h > 16 * 1024 * 1024) return QImage();
    PdfObj filters = m_doc->resolve(img["Filter"]);
    QByteArray last = filters.t == PdfObj::Name ? filters.s : filters.a.isEmpty() ? QByteArray() : m_doc->resolve(filters.a.last()).s;
    if (last == "DCTDecode" || last == "DCT") {
        QByteArray data = img.stream;
        if (filters.t == PdfObj::Array && filters.a.size() > 1) {      // e.g. Flate then DCT
            PdfObj tmp = img; PdfObj f; f.t = PdfObj::Array; f.a = filters.a.mid(0, filters.a.size() - 1); tmp.d["Filter"] = f;
            data = m_doc->streamData(tmp);
        }
        QBuffer source(&data);
        source.open(QIODevice::ReadOnly);
        QImageReader reader(&source, "JPEG");
        if (m_p) {
            const QTransform transform = m_s.ctm * m_device;
            const int targetW = qMax(1, qCeil(qSqrt(transform.m11() * transform.m11() + transform.m12() * transform.m12())));
            const int targetH = qMax(1, qCeil(qSqrt(transform.m21() * transform.m21() + transform.m22() * transform.m22())));
            // Decode at a native JPEG reduction that still covers the displayed image.
            int divisor = 1;
            while (divisor < 8 && w / (2 * divisor) >= targetW && h / (2 * divisor) >= targetH)
                divisor *= 2;
            if (divisor > 1) {
                const QSize original = reader.size();
                if (original.isValid())
                    reader.setScaledSize(QSize((original.width() + divisor - 1) / divisor,
                                               (original.height() + divisor - 1) / divisor));
            }
        }
        QImage j = reader.read();
        if (j.isNull()) return QImage();
        if (j.format() == QImage::Format_Indexed8) j = j.convertToFormat(QImage::Format_RGB32);
        // Adobe CMYK JPEGs come out inverted.
        const ColorSpace cs = colorSpace(img["ColorSpace"], res);
        if (cs.n == 4 && m_doc->m_data.size() > 0) j.invertPixels();
        return j;
    }
    if (last == "JPXDecode" || last == "CCITTFaxDecode" || last == "JBIG2Decode") return QImage();
    const QByteArray data = m_doc->streamData(img);
    const int bpc = *isMask ? 1 : m_doc->resolve(img["BitsPerComponent"]).toInt();
    if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 16) return QImage();
    const ColorSpace cs = *isMask ? colorSpace(PdfObj(), res) : colorSpace(img["ColorSpace"], res);
    const int ncomp = *isMask ? 1 : qBound(1, cs.n, 32);
    if (qint64(w) * ncomp * bpc > 256 * 1024 * 1024) return QImage();
    const int rowBytes = (w * ncomp * bpc + 7) / 8;
    if (data.size() < rowBytes * h) { if (data.size() < rowBytes) return QImage(); }
    const PdfObj decode = m_doc->resolve(img["Decode"]);
    const bool invert = decode.a.size() >= 2 && m_doc->resolve(decode.a[0]).n == 1 && m_doc->resolve(decode.a[1]).n == 0;
    QImage out(w, h, *isMask ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    const uchar *src = (const uchar *)data.constData();
    const int maxShift = 8 - bpc;
    for (int y = 0; y < h; y++) {
        QRgb *dst = (QRgb *)out.scanLine(y);
        if ((y + 1) * rowBytes > data.size()) { for (int x = 0; x < w; x++) dst[x] = *isMask ? 0 : 0xffffffff; continue; }
        const uchar *row = src + y * rowBytes;
        for (int x = 0; x < w; x++) {
            int comp[4] = { 0, 0, 0, 0 };
            for (int c = 0; c < ncomp && c < 4; c++) {
                if (bpc == 8) comp[c] = row[x * ncomp + c];
                else if (bpc == 16) comp[c] = row[(x * ncomp + c) * 2];
                else {
                    const int bit = (x * ncomp + c) * bpc;
                    const int v = (row[bit >> 3] >> (maxShift - (bit & 7))) & ((1 << bpc) - 1);
                    comp[c] = cs.kind == "Indexed" ? v : v * 255 / ((1 << bpc) - 1);
                }
            }
            if (*isMask) {
                const bool paint = invert ? comp[0] != 0 : comp[0] == 0;
                dst[x] = paint ? 0xff000000 : 0;
                continue;
            }
            if (cs.kind == "Indexed") {
                const int i = qBound(0, comp[0], cs.hival);
                const uchar *l = (const uchar *)cs.lookup.constData();
                const int n = cs.baseN;
                if ((i + 1) * n <= cs.lookup.size()) {
                    if (n == 3) dst[x] = qRgb(l[i * 3], l[i * 3 + 1], l[i * 3 + 2]);
                    else if (n == 4) dst[x] = cmyk(l[i*4]/255.0, l[i*4+1]/255.0, l[i*4+2]/255.0, l[i*4+3]/255.0).rgb();
                    else dst[x] = qRgb(l[i], l[i], l[i]);
                } else dst[x] = 0xff000000;
            } else if (ncomp == 3) dst[x] = qRgb(comp[0], comp[1], comp[2]);
            else if (ncomp == 4) dst[x] = cmyk(comp[0]/255.0, comp[1]/255.0, comp[2]/255.0, comp[3]/255.0).rgb();
            else { const int g = invert ? 255 - comp[0] : comp[0]; dst[x] = qRgb(g, g, g); }
        }
    }
    // Soft mask: alpha channel.
    const PdfObj smask = m_doc->resolve(img["SMask"]);
    if (!*isMask && smask.hasStream) {
        bool dummy;
        QImage a = decodeImage(smask, res, &dummy);
        if (!a.isNull()) {
            if (a.size() != out.size()) a = a.scaled(out.size());
            QImage o2 = out.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < h; y++) {
                QRgb *d = (QRgb *)o2.scanLine(y);
                const QRgb *m = (const QRgb *)a.constScanLine(y);
                for (int x = 0; x < w; x++) d[x] = (d[x] & 0x00ffffff) | (qGray(m[x]) << 24);
            }
            out = o2.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
    }
    return out;
}

void PdfRenderer::drawImage(const PdfObj &img, const PdfObj &res)
{
    if (!m_p) return;
    bool mask = false;
    QImage im = decodeImage(img, res, &mask);
    if (im.isNull()) {
        // Unsupported codec: a light placeholder keeps the layout readable.
        m_p->setTransform(m_s.ctm * m_device);
        m_p->fillRect(QRectF(0, 0, 1, 1), QColor(235, 236, 240));
        return;
    }
    if (mask) {
        QImage colored(im.size(), QImage::Format_ARGB32_Premultiplied);
        colored.fill(0);
        QPainter cp(&colored);
        cp.drawImage(0, 0, im);
        cp.setCompositionMode(QPainter::CompositionMode_SourceIn);
        cp.fillRect(colored.rect(), m_s.fill);
        cp.end();
        im = colored;
    }
    m_p->setTransform(QTransform(1.0 / im.width(), 0, 0, -1.0 / im.height(), 0, 1) * m_s.ctm * m_device);
    m_p->setRenderHint(QPainter::SmoothPixmapTransform, true);
    m_p->setOpacity(qBound(0.0, m_s.fillAlpha, 1.0));
    m_p->drawImage(QPointF(0, 0), im);
    m_p->setOpacity(1);
}

void PdfRenderer::run(const QByteArray &content, const PdfObj &resources, int depth)
{
    if (depth > 12) return;
    Parser ps(content);
    QList<PdfObj> args;
    PdfObj tok;
    m_pendingClip = false;
    const PdfObj res = m_doc->resolve(resources);
    while (ps.value(tok, false)) {
        if (tok.t != PdfObj::Op) { if (args.size() < 64) args << tok; continue; }
        const QByteArray &op = tok.s;
        if (++m_ops > 400000) break;           // runaway content
        double a0 = args.size() > 0 ? args[0].n : 0, a1 = args.size() > 1 ? args[1].n : 0;
        const int na = args.size();
        #define ARG(i) (na > (i) ? args[i].n : 0)
        if (op == "q") { m_stack.push(m_s); if (m_p) m_p->save(); }
        else if (op == "Q") { if (!m_stack.isEmpty()) { m_s = m_stack.pop(); if (m_p) m_p->restore(); } }
        else if (op == "cm" && na >= 6) m_s.ctm = QTransform(ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5)) * m_s.ctm;
        else if (op == "w") m_s.lineWidth = a0;
        else if (op == "J") m_s.cap = int(a0);
        else if (op == "j") m_s.join = int(a0);
        else if (op == "M") m_s.miter = a0;
        else if (op == "gs" && na) applyGs(m_doc->resolve(res["ExtGState"]).d.value(args[0].s));
        // paths
        else if (op == "m") { m_cur = QPointF(a0, a1); m_path.moveTo(m_cur); }
        else if (op == "l") { m_cur = QPointF(a0, a1); m_path.lineTo(m_cur); }
        else if (op == "c" && na >= 6) { m_path.cubicTo(ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5)); m_cur = QPointF(ARG(4), ARG(5)); }
        else if (op == "v" && na >= 4) { m_path.cubicTo(m_cur.x(), m_cur.y(), ARG(0), ARG(1), ARG(2), ARG(3)); m_cur = QPointF(ARG(2), ARG(3)); }
        else if (op == "y" && na >= 4) { m_path.cubicTo(ARG(0), ARG(1), ARG(2), ARG(3), ARG(2), ARG(3)); m_cur = QPointF(ARG(2), ARG(3)); }
        else if (op == "h") m_path.closeSubpath();
        else if (op == "re" && na >= 4) { m_path.addRect(QRectF(ARG(0), ARG(1), ARG(2), ARG(3)).normalized()); m_cur = QPointF(ARG(0), ARG(1)); }
        else if (op == "S") drawPath(false, true, false);
        else if (op == "s") { m_path.closeSubpath(); drawPath(false, true, false); }
        else if (op == "f" || op == "F") drawPath(true, false, false);
        else if (op == "f*") drawPath(true, false, true);
        else if (op == "B") drawPath(true, true, false);
        else if (op == "B*") drawPath(true, true, true);
        else if (op == "b") { m_path.closeSubpath(); drawPath(true, true, false); }
        else if (op == "b*") { m_path.closeSubpath(); drawPath(true, true, true); }
        else if (op == "n") drawPath(false, false, false);
        else if (op == "W") { m_pendingClip = true; m_clipEvenOdd = false; }
        else if (op == "W*") { m_pendingClip = true; m_clipEvenOdd = true; }
        // colour
        else if (op == "g") { m_s.fillCs = colorSpace(PdfObj(), res); m_s.fill = color(m_s.fillCs, args); }
        else if (op == "G") { m_s.strokeCs = colorSpace(PdfObj(), res); m_s.stroke = color(m_s.strokeCs, args); }
        else if (op == "rg") { PdfObj n; n.t = PdfObj::Name; n.s = "DeviceRGB"; m_s.fillCs = colorSpace(n, res); m_s.fill = color(m_s.fillCs, args); }
        else if (op == "RG") { PdfObj n; n.t = PdfObj::Name; n.s = "DeviceRGB"; m_s.strokeCs = colorSpace(n, res); m_s.stroke = color(m_s.strokeCs, args); }
        else if (op == "k") { PdfObj n; n.t = PdfObj::Name; n.s = "DeviceCMYK"; m_s.fillCs = colorSpace(n, res); m_s.fill = color(m_s.fillCs, args); }
        else if (op == "K") { PdfObj n; n.t = PdfObj::Name; n.s = "DeviceCMYK"; m_s.strokeCs = colorSpace(n, res); m_s.stroke = color(m_s.strokeCs, args); }
        else if (op == "cs" && na) { m_s.fillCs = colorSpace(args[0], res); m_s.fill = m_s.fillCs.kind == "DeviceCMYK" ? QColor(Qt::black) : QColor(Qt::black); }
        else if (op == "CS" && na) { m_s.strokeCs = colorSpace(args[0], res); m_s.stroke = Qt::black; }
        else if (op == "sc" || op == "scn") m_s.fill = color(m_s.fillCs, args);
        else if (op == "SC" || op == "SCN") m_s.stroke = color(m_s.strokeCs, args);
        // text
        else if (op == "BT") { m_tm = m_tlm = QTransform(); }
        else if (op == "ET") {}
        else if (op == "Tf" && na >= 2) {
            const PdfObj fonts = m_doc->resolve(res["Font"]);
            const PdfObj ref = fonts.d.value(args[0].s);
            m_s.font = ref.t != PdfObj::Null ? m_doc->font(ref) : 0;
            m_s.fontSize = a1;
        }
        else if (op == "Tc") m_s.charSpace = a0;
        else if (op == "Tw") m_s.wordSpace = a0;
        else if (op == "Tz") m_s.hscale = a0 / 100.0;
        else if (op == "TL") m_s.leading = a0;
        else if (op == "Ts") m_s.rise = a0;
        else if (op == "Tr") m_s.mode = int(a0);
        else if (op == "Td") { m_tlm = QTransform::fromTranslate(a0, a1) * m_tlm; m_tm = m_tlm; }
        else if (op == "TD") { m_s.leading = -a1; m_tlm = QTransform::fromTranslate(a0, a1) * m_tlm; m_tm = m_tlm; }
        else if (op == "Tm" && na >= 6) { m_tlm = m_tm = QTransform(ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5)); }
        else if (op == "T*") { m_tlm = QTransform::fromTranslate(0, -m_s.leading) * m_tlm; m_tm = m_tlm; }
        else if (op == "Tj" && na) showText(args[0].s);
        else if (op == "'" && na) { m_tlm = QTransform::fromTranslate(0, -m_s.leading) * m_tlm; m_tm = m_tlm; showText(args[0].s); }
        else if (op == "\"" && na >= 3) {
            m_s.wordSpace = a0; m_s.charSpace = a1;
            m_tlm = QTransform::fromTranslate(0, -m_s.leading) * m_tlm; m_tm = m_tlm; showText(args[2].s);
        }
        else if (op == "TJ" && na) {
            const PdfObj &arr = args[0];
            for (int k = 0; k < arr.a.size(); k++) {
                if (arr.a[k].t == PdfObj::Str) showText(arr.a[k].s);
                else if (arr.a[k].t == PdfObj::Num) {
                    const double tx = -arr.a[k].n / 1000.0 * m_s.fontSize * m_s.hscale;
                    m_tm = QTransform::fromTranslate(tx, 0) * m_tm;
                }
            }
        }
        // XObjects
        else if (op == "Do" && na) {
            const PdfObj xo = m_doc->resolve(m_doc->resolve(res["XObject"]).d.value(args[0].s));
            const QByteArray sub = m_doc->resolve(xo["Subtype"]).s;
            if (sub == "Image") drawImage(xo, res);
            else if (sub == "Form" && xo.hasStream) {
                State saved = m_s;
                m_stack.push(m_s);
                if (m_p) m_p->save();
                const PdfObj mtx = m_doc->resolve(xo["Matrix"]);
                if (mtx.a.size() >= 6)
                    m_s.ctm = QTransform(m_doc->resolve(mtx.a[0]).n, m_doc->resolve(mtx.a[1]).n, m_doc->resolve(mtx.a[2]).n,
                                         m_doc->resolve(mtx.a[3]).n, m_doc->resolve(mtx.a[4]).n, m_doc->resolve(mtx.a[5]).n) * m_s.ctm;
                const QRectF bbox = boxOf(m_doc->resolve(xo["BBox"]), m_doc);
                if (m_p && bbox.isValid() && bbox.width() > 0) {
                    QPainterPath clip; clip.addRect(bbox);
                    m_p->setTransform(QTransform());
                    m_p->setClipPath((m_s.ctm * m_device).map(clip), m_p->hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
                }
                const QTransform tm = m_tm, tlm = m_tlm;
                PdfObj formRes = xo.d.contains("Resources") ? m_doc->resolve(xo["Resources"]) : res;
                run(m_doc->streamData(xo), formRes, depth + 1);
                m_tm = tm; m_tlm = tlm;
                if (!m_stack.isEmpty()) m_s = m_stack.pop(); else m_s = saved;
                if (m_p) m_p->restore();
            }
        }
        else if (op == "BI") {
            // Inline image: skip its data.
            const char *idAt = ps.p;
            while (idAt + 2 < ps.end && !(isWs(idAt[-1]) && idAt[0] == 'I' && idAt[1] == 'D' && isWs(idAt[2]))) idAt++;
            const char *q = idAt + 3;
            while (q + 2 < ps.end && !(isWs(q[-1]) && q[0] == 'E' && q[1] == 'I' && (q + 2 >= ps.end || isWs(q[2])))) q++;
            ps.p = qMin(q + 2, ps.end);
        }
        #undef ARG
        args.clear();
    }
}

static QTransform deviceTransform(const QRectF &box, int rotate, double s)
{
    const double W = box.width() * s, H = box.height() * s;
    const QTransform t(s, 0, 0, -s, -box.left() * s, box.bottom() * s);
    switch (rotate) {
    case 90: return t * QTransform(0, 1, -1, 0, H, 0);
    case 180: return t * QTransform(-1, 0, 0, -1, W, H);
    case 270: return t * QTransform(0, -1, 1, 0, 0, W);
    default: return t;
    }
}

static QByteArray pageContent(PdfDocument *doc, const PdfObj &page)
{
    const PdfObj c = doc->resolve(page["Contents"]);
    if (c.hasStream) return doc->streamData(c);
    QByteArray all;
    for (int k = 0; k < c.a.size(); k++) { all += doc->streamData(doc->resolve(c.a[k])); all += '\n'; }
    return all;
}

QImage PdfDocument::render(int page, int width)
{
    if (page < 0 || page >= m_pages.size()) return QImage();
    const Page &pg = m_pages[page];
    const QSizeF size = pageSize(page);
    width = qBound(16, width, 2400);
    const double s = width / size.width();
    const int height = qMin(4000, qMax(16, int(size.height() * s + 0.5)));
    QImage img(width, height, QImage::Format_RGB32);
    img.fill(0xffffffff);
    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    PdfRenderer r(this, &p, deviceTransform(pg.box, pg.rotate, s));
    r.start(QTransform());
    r.run(pageContent(this, pg.dict), pg.resources);
    p.end();
    return img;
}

QList<QPair<QString, int> > PdfDocument::paragraphs(int page)
{
    if (m_textCache.contains(page)) return m_textCache[page];
    QList<QPair<QString, int> > out;
    if (page < 0 || page >= m_pages.size()) return out;
    const Page &pg = m_pages[page];
    PdfRenderer r(this, 0, QTransform());
    r.start(QTransform());
    r.run(pageContent(this, pg.dict), pg.resources);

    // Characters -> lines (in content order) -> paragraphs.
    QList<PdfLine> lines;
    for (int k = 0; k < r.chars.size(); k++) {
        const TextChar &c = r.chars[k];
        if (!lines.isEmpty()) {
            PdfLine &l = lines.last();
            const double tol = qMax(1.0, qMin(l.size, c.size) * 0.45);
            if (qAbs(c.pos.y() - l.y) < tol && c.pos.x() > l.x1 - l.size * 0.6 && c.pos.x() < l.x1 + l.size * 6) {
                if (c.pos.x() - l.x1 > c.size * 0.18 && !l.text.endsWith(' ')) l.text += ' ';
                l.text += c.u;
                l.x1 = c.pos.x() + c.adv;
                l.size = qMax(l.size, c.size);
                continue;
            }
        }
        PdfLine l; l.text = c.u; l.y = c.pos.y(); l.x0 = c.pos.x(); l.x1 = c.pos.x() + c.adv; l.size = c.size;
        lines << l;
    }
    // Body size: the most common one.
    QHash<int, int> sizes;
    for (int k = 0; k < lines.size(); k++) sizes[qRound(lines[k].size)] += lines[k].text.size();
    int body = 10, best = 0;
    for (QHash<int, int>::const_iterator it = sizes.begin(); it != sizes.end(); ++it) if (it.value() > best) { best = it.value(); body = it.key(); }

    QString para; int level = 0; double lastY = 0, lastSize = 0;
    for (int k = 0; k < lines.size(); k++) {
        const PdfLine &l = lines[k];
        const QString t = l.text.trimmed();
        if (t.isEmpty()) continue;
        const int lv = l.size > body * 1.6 ? 1 : l.size > body * 1.15 ? 2 : 0;
        const double gap = lastY - l.y;
        const bool startsItem = t.startsWith(QChar(0x2022)) || t.startsWith("- ") || QRegExp("^\\d{1,2}[.)] ").indexIn(t) == 0;
        const bool newPara = para.isEmpty() || lv != level || qAbs(l.size - lastSize) > 1 || gap > l.size * 1.9 || gap < -l.size * 0.5 || startsItem;
        if (newPara) {
            if (!para.isEmpty()) out << qMakePair(para, level);
            para = t; level = lv;
        } else if (para.endsWith('-') && para.size() > 1 && para[para.size() - 2].isLetter()) {
            para.chop(1); para += t;
        } else para += ' ' + t;
        lastY = l.y; lastSize = l.size;
    }
    if (!para.isEmpty()) out << qMakePair(para, level);
    m_textCache[page] = out;
    return out;
}

QString PdfDocument::pageText(int page)
{
    const QList<QPair<QString, int> > ps = paragraphs(page);
    QStringList s;
    for (int k = 0; k < ps.size(); k++) s << ps[k].first;
    return s.join("\n");
}

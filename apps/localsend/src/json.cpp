#include "json.h"
#include <QStringList>

namespace {

struct Parser {
    const char *p, *end;
    bool ok;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool eat(char c) { ws(); if (p < end && *p == c) { ++p; return true; } return false; }
    bool lit(const char *s) {
        const char *q = p;
        while (*s) { if (q >= end || *q != *s) return false; ++q; ++s; }
        p = q;
        return true;
    }

    QVariant value(int depth) {
        if (depth > 64) { ok = false; return QVariant(); }
        ws();
        if (p >= end) { ok = false; return QVariant(); }
        switch (*p) {
        case '{': return object(depth);
        case '[': return array(depth);
        case '"': return string();
        case 't': if (lit("true")) return true; break;
        case 'f': if (lit("false")) return false; break;
        case 'n': if (lit("null")) return QVariant(); break;
        default: return number();
        }
        ok = false;
        return QVariant();
    }

    QVariant object(int depth) {
        QVariantMap m;
        ++p;
        if (eat('}')) return m;
        do {
            ws();
            if (p >= end || *p != '"') { ok = false; return m; }
            QString key = string();
            if (!ok || !eat(':')) { ok = false; return m; }
            m.insert(key, value(depth + 1));
            if (!ok) return m;
        } while (eat(','));
        if (!eat('}')) ok = false;
        return m;
    }

    QVariant array(int depth) {
        QVariantList l;
        ++p;
        if (eat(']')) return l;
        do {
            l.append(value(depth + 1));
            if (!ok) return l;
        } while (eat(','));
        if (!eat(']')) ok = false;
        return l;
    }

    static int hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    uint u4() {
        if (end - p < 4) { ok = false; return 0; }
        uint v = 0;
        for (int i = 0; i < 4; ++i) {
            int h = hex(p[i]);
            if (h < 0) { ok = false; return 0; }
            v = v * 16 + h;
        }
        p += 4;
        return v;
    }

    QString string() {
        ++p;   // opening quote
        QByteArray raw;   // UTF-8 runs are copied as bytes, escapes appended as UTF-8
        while (p < end && *p != '"') {
            if (*p != '\\') { raw.append(*p++); continue; }
            if (++p >= end) break;
            char c = *p++;
            switch (c) {
            case '"': raw.append('"'); break;
            case '\\': raw.append('\\'); break;
            case '/': raw.append('/'); break;
            case 'b': raw.append('\b'); break;
            case 'f': raw.append('\f'); break;
            case 'n': raw.append('\n'); break;
            case 'r': raw.append('\r'); break;
            case 't': raw.append('\t'); break;
            case 'u': {
                uint u = u4();
                if (u >= 0xD800 && u < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    uint lo = u4();
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                }
                QString s;
                if (u >= 0x10000) { s.append(QChar(QChar::highSurrogate(u))); s.append(QChar(QChar::lowSurrogate(u))); }
                else s.append(QChar(ushort(u)));
                raw.append(s.toUtf8());
                break;
            }
            default: ok = false; return QString();
            }
        }
        if (p >= end) { ok = false; return QString(); }
        ++p;   // closing quote
        return QString::fromUtf8(raw.constData(), raw.size());
    }

    QVariant number() {
        const char *s = p;
        bool isFloat = false;
        if (p < end && (*p == '-' || *p == '+')) ++p;
        while (p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '-' || *p == '+')) {
            if (*p == '.' || *p == 'e' || *p == 'E') isFloat = true;
            ++p;
        }
        if (p == s) { ok = false; return QVariant(); }
        QByteArray n(s, int(p - s));
        bool good = false;
        if (!isFloat) {
            qlonglong v = n.toLongLong(&good);
            if (good) return v;
        }
        double d = n.toDouble(&good);
        if (!good) ok = false;
        return d;
    }
};

void quote(QByteArray &out, const QString &s)
{
    out.append('"');
    for (int i = 0; i < s.size(); ++i) {
        ushort c = s.at(i).unicode();
        switch (c) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (c < 0x20) out.append(QString().sprintf("\\u%04x", c).toLatin1());
            else if (c < 0x80) out.append(char(c));
            // Surrogate pairs must be encoded together.
            else if (QChar(c).isHighSurrogate() && i + 1 < s.size()) { out.append(s.mid(i, 2).toUtf8()); ++i; }
            else out.append(QString(QChar(c)).toUtf8());
        }
    }
    out.append('"');
}

void write(QByteArray &out, const QVariant &v)
{
    switch (v.type()) {
    case QVariant::Invalid: out.append("null"); break;
    case QVariant::Bool: out.append(v.toBool() ? "true" : "false"); break;
    case QVariant::Int: case QVariant::LongLong: case QVariant::UInt: case QVariant::ULongLong:
        out.append(QByteArray::number(v.toLongLong())); break;
    case QVariant::Double: {
        double d = v.toDouble();
        if (d == qlonglong(d) && d < 9e15 && d > -9e15) out.append(QByteArray::number(qlonglong(d)));
        else out.append(QByteArray::number(d, 'g', 15));
        break;
    }
    case QVariant::Map: {
        const QVariantMap m = v.toMap();
        out.append('{');
        bool first = true;
        for (QVariantMap::const_iterator it = m.constBegin(); it != m.constEnd(); ++it) {
            if (!first) out.append(',');
            first = false;
            quote(out, it.key());
            out.append(':');
            write(out, it.value());
        }
        out.append('}');
        break;
    }
    case QVariant::List: case QVariant::StringList: {
        const QVariantList l = v.toList();
        out.append('[');
        for (int i = 0; i < l.size(); ++i) {
            if (i) out.append(',');
            write(out, l.at(i));
        }
        out.append(']');
        break;
    }
    default: quote(out, v.toString());
    }
}

} // namespace

QVariant Json::parse(const QByteArray &text, bool *ok)
{
    Parser ps;
    ps.p = text.constData();
    ps.end = ps.p + text.size();
    ps.ok = true;
    QVariant v = ps.value(0);
    ps.ws();
    if (ps.p != ps.end) ps.ok = false;
    if (ok) *ok = ps.ok;
    return ps.ok ? v : QVariant();
}

QByteArray Json::stringify(const QVariant &v)
{
    QByteArray out;
    write(out, v);
    return out;
}

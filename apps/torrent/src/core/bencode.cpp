#include "bencode.h"
#include <QStringList>

namespace {

struct Decoder {
    const char *p;
    const char *end;
    const char *base;
    QString err;
    int depth;
    int infoStart, infoEnd;

    bool fail(const QString &e) { if (err.isEmpty()) err = e; return false; }

    bool readInt(char term, qlonglong *v)
    {
        bool neg = false;
        if (p < end && *p == '-') { neg = true; ++p; }
        if (p >= end || *p < '0' || *p > '9') return fail("bad integer");
        qlonglong n = 0;
        int digits = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            if (++digits > 18) return fail("integer too long");
            n = n * 10 + (*p - '0');
            ++p;
        }
        if (p >= end || *p != term) return fail("unterminated integer");
        ++p;
        *v = neg ? -n : n;
        return true;
    }

    bool readString(QByteArray *s)
    {
        qlonglong len;
        if (!readInt(':', &len)) return false;
        if (len < 0 || len > end - p) return fail("string past end");
        *s = QByteArray(p, int(len));
        p += len;
        return true;
    }

    bool value(QVariant *out, bool topLevel)
    {
        if (p >= end) return fail("unexpected end");
        if (++depth > 64) return fail("nested too deep");
        bool ok = true;
        char c = *p;
        if (c == 'i') {
            ++p;
            qlonglong v;
            ok = readInt('e', &v);
            if (ok) *out = QVariant(v);
        } else if (c >= '0' && c <= '9') {
            QByteArray s;
            ok = readString(&s);
            if (ok) *out = QVariant(s);
        } else if (c == 'l') {
            ++p;
            QVariantList l;
            while (ok && p < end && *p != 'e') {
                QVariant v;
                ok = value(&v, false);
                if (ok) l.append(v);
            }
            if (ok && p >= end) ok = fail("unterminated list");
            if (ok) { ++p; *out = l; }
        } else if (c == 'd') {
            ++p;
            QVariantMap m;
            while (ok && p < end && *p != 'e') {
                QByteArray k;
                ok = readString(&k);
                if (!ok) break;
                const char *vstart = p;
                QVariant v;
                ok = value(&v, false);
                if (ok) {
                    if (topLevel && k == "info") {
                        infoStart = int(vstart - base);
                        infoEnd = int(p - base);
                    }
                    m.insert(QString::fromLatin1(k.constData(), k.size()), v);
                }
            }
            if (ok && p >= end) ok = fail("unterminated dictionary");
            if (ok) { ++p; *out = m; }
        } else {
            ok = fail(QString("unexpected byte 0x%1").arg(uchar(c), 2, 16, QChar('0')));
        }
        --depth;
        return ok;
    }
};

void encodeTo(QByteArray &o, const QVariant &v)
{
    switch (v.type()) {
    case QVariant::LongLong:
    case QVariant::Int:
    case QVariant::UInt:
    case QVariant::ULongLong:
    case QVariant::Bool:
        o += 'i';
        o += QByteArray::number(v.toLongLong());
        o += 'e';
        break;
    case QVariant::ByteArray: {
        QByteArray b = v.toByteArray();
        o += QByteArray::number(b.size());
        o += ':';
        o += b;
        break;
    }
    case QVariant::String: {
        QByteArray b = v.toString().toUtf8();
        o += QByteArray::number(b.size());
        o += ':';
        o += b;
        break;
    }
    case QVariant::List:
    case QVariant::StringList: {
        o += 'l';
        foreach (const QVariant &x, v.toList()) encodeTo(o, x);
        o += 'e';
        break;
    }
    case QVariant::Map: {
        o += 'd';
        QVariantMap m = v.toMap();   // QMap iterates sorted by key
        for (QVariantMap::const_iterator it = m.constBegin(); it != m.constEnd(); ++it) {
            QByteArray k = it.key().toLatin1();
            o += QByteArray::number(k.size());
            o += ':';
            o += k;
            encodeTo(o, it.value());
        }
        o += 'e';
        break;
    }
    default:
        o += "0:";
        break;
    }
}

} // namespace

namespace Bencode {

bool decode(const QByteArray &data, QVariant *out, QString *error, int *infoStart, int *infoEnd, int *consumed)
{
    Decoder d;
    d.base = d.p = data.constData();
    d.end = d.p + data.size();
    d.depth = 0;
    d.infoStart = d.infoEnd = -1;
    bool ok = d.value(out, true);
    if (ok && !consumed && d.p != d.end) ok = d.fail("trailing data");
    if (!ok && error) *error = d.err;
    if (infoStart) *infoStart = d.infoStart;
    if (infoEnd) *infoEnd = d.infoEnd;
    if (consumed) *consumed = int(d.p - d.base);
    return ok;
}

QByteArray encode(const QVariant &v)
{
    QByteArray o;
    encodeTo(o, v);
    return o;
}

}

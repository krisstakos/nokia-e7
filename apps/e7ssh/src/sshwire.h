#ifndef SSHWIRE_H
#define SSHWIRE_H

// SSH wire encoding (RFC 4251 section 5): building and parsing packets.
#include <QByteArray>
#include <QString>
#include <QStringList>

class SshWriter
{
public:
    SshWriter() {}
    explicit SshWriter(int msg) { byte(msg); }
    SshWriter &byte(int v) { b.append(char(v)); return *this; }
    SshWriter &boolean(bool v) { return byte(v ? 1 : 0); }
    SshWriter &u32(quint32 v)
    {
        char t[4] = { char(v >> 24), char(v >> 16), char(v >> 8), char(v) };
        b.append(t, 4);
        return *this;
    }
    SshWriter &str(const QByteArray &s) { u32(quint32(s.size())); b.append(s); return *this; }
    SshWriter &str(const char *s) { return str(QByteArray(s)); }
    SshWriter &str(const QString &s) { return str(s.toUtf8()); }
    SshWriter &raw(const QByteArray &s) { b.append(s); return *this; }
    // Unsigned big-endian magnitude -> mpint.
    SshWriter &mpint(const QByteArray &mag)
    {
        int i = 0;
        while (i < mag.size() && mag.at(i) == 0) i++;
        QByteArray m = mag.mid(i);
        if (!m.isEmpty() && (uchar(m.at(0)) & 0x80)) m.prepend('\0');
        return str(m);
    }
    QByteArray b;
};

class SshReader
{
public:
    explicit SshReader(const QByteArray &d, int pos = 0) : d(d), p(pos), bad(false) {}
    bool ok() const { return !bad; }
    bool atEnd() const { return p >= d.size(); }
    int byte()
    {
        if (p + 1 > d.size()) { bad = true; return 0; }
        return uchar(d.at(p++));
    }
    bool boolean() { return byte() != 0; }
    quint32 u32()
    {
        if (p + 4 > d.size()) { bad = true; return 0; }
        const uchar *q = reinterpret_cast<const uchar *>(d.constData()) + p;
        p += 4;
        return (quint32(q[0]) << 24) | (quint32(q[1]) << 16) | (quint32(q[2]) << 8) | q[3];
    }
    QByteArray str()
    {
        quint32 n = u32();
        if (bad || n > quint32(d.size() - p)) { bad = true; return QByteArray(); }
        QByteArray r = d.mid(p, int(n));
        p += int(n);
        return r;
    }
    QString text() { return QString::fromUtf8(str()); }
    QStringList list() { return text().split(',', QString::SkipEmptyParts); }
    QByteArray rest() { QByteArray r = d.mid(p); p = d.size(); return r; }
private:
    QByteArray d;
    int p;
    bool bad;
};

#endif

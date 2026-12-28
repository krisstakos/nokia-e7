#include "zip.h"
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>

// ---- inflate (after Mark Adler's puff.c) -------------------------------------------
namespace {

struct Huffman { short count[16]; short symbol[288]; };

class Inflater
{
public:
    Inflater(const QByteArray &in, int maxOut) : src((const uchar *)in.constData()), len(in.size()), pos(0), buf(0), cnt(0),
        max(maxOut), err(false)
    { out.reserve(qMin(in.size(), max / 4) * 4); }

    bool run()
    {
        int last;
        do {
            last = bits(1);
            const int type = bits(2);
            if (err) return false;
            if (type == 0) { if (!stored()) return false; }
            else if (type == 1) { if (!fixed()) return false; }
            else if (type == 2) { if (!dynamic()) return false; }
            else return false;
        } while (!last && !err);
        return !err;
    }
    QByteArray out;

private:
    int bits(int need)
    {
        quint32 v = buf;
        while (cnt < need) {
            if (pos >= len) { err = true; return 0; }
            v |= quint32(src[pos++]) << cnt;
            cnt += 8;
        }
        buf = v >> need;
        cnt -= need;
        return int(v & ((1u << need) - 1));
    }
    bool stored()
    {
        buf = 0; cnt = 0;
        if (pos + 4 > len) return false;
        const int n = src[pos] | (src[pos + 1] << 8);
        pos += 4;
        if (out.size() + n > max) return false;
        if (pos + n > len) { out.append((const char *)src + pos, len - pos); pos = len; return false; }
        out.append((const char *)src + pos, n);
        pos += n;
        return true;
    }
    int decode(const Huffman &h)
    {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; l++) {
            code |= bits(1);
            if (err) return -1;
            const int c = h.count[l];
            if (code - c < first) return h.symbol[index + (code - first)];
            index += c; first += c; first <<= 1; code <<= 1;
        }
        return -1;
    }
    static int build(Huffman &h, const short *length, int n)
    {
        for (int l = 0; l < 16; l++) h.count[l] = 0;
        for (int s = 0; s < n; s++) h.count[length[s]]++;
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int l = 1; l < 16; l++) { left <<= 1; left -= h.count[l]; if (left < 0) return left; }
        short offs[16]; offs[1] = 0;
        for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + h.count[l];
        for (int s = 0; s < n; s++) if (length[s]) h.symbol[offs[length[s]]++] = s;
        return left;
    }
    bool codes(const Huffman &lencode, const Huffman &distcode)
    {
        static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
        static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 256) { if (out.size() >= max) return false; out.append(char(sym)); continue; }
            if (sym == 256) return true;
            sym -= 257;
            if (sym >= 29) return false;
            const int n = lbase[sym] + bits(lext[sym]);
            const int ds = decode(distcode);
            if (ds < 0 || ds >= 30) return false;
            const int dist = dbase[ds] + bits(dext[ds]);
            if (err || dist > out.size() || out.size() + n > max) return false;
            int from = out.size() - dist;
            for (int i = 0; i < n; i++) out.append(out.at(from + i));
        }
    }
    bool fixed()
    {
        static Huffman lencode, distcode;
        static bool built = false;
        if (!built) {
            short lengths[288];
            int s = 0;
            for (; s < 144; s++) lengths[s] = 8;
            for (; s < 256; s++) lengths[s] = 9;
            for (; s < 280; s++) lengths[s] = 7;
            for (; s < 288; s++) lengths[s] = 8;
            build(lencode, lengths, 288);
            for (s = 0; s < 30; s++) lengths[s] = 5;
            build(distcode, lengths, 30);
            built = true;
        }
        return codes(lencode, distcode);
    }
    bool dynamic()
    {
        static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        short lengths[320];
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (err || nlen > 286 || ndist > 30) return false;
        int i = 0;
        for (; i < ncode; i++) lengths[order[i]] = bits(3);
        for (; i < 19; i++) lengths[order[i]] = 0;
        Huffman lencode, distcode;
        if (build(lencode, lengths, 19) != 0) return false;
        i = 0;
        while (i < nlen + ndist) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 16) { lengths[i++] = sym; continue; }
            int len = 0, rep;
            if (sym == 16) { if (i == 0) return false; len = lengths[i - 1]; rep = 3 + bits(2); }
            else if (sym == 17) rep = 3 + bits(3);
            else rep = 11 + bits(7);
            if (err || i + rep > nlen + ndist) return false;
            while (rep--) lengths[i++] = len;
        }
        if (lengths[256] == 0) return false;
        int e = build(lencode, lengths, nlen);
        if (e < 0 || (e > 0 && nlen - lencode.count[0] != 1)) return false;
        e = build(distcode, lengths + nlen, ndist);
        if (e < 0 || (e > 0 && ndist - distcode.count[0] != 1)) return false;
        return codes(lencode, distcode);
    }

    const uchar *src;
    int len, pos;
    quint32 buf;
    int cnt;
    int max;
    bool err;
};

// Callers check that p..p+3 lies inside d.
quint16 u16(const QByteArray &d, int p) { return quint16(uchar(d[p]) | (uchar(d[p + 1]) << 8)); }
quint32 u32(const QByteArray &d, int p) { return quint32(u16(d, p)) | (quint32(u16(d, p + 2)) << 16); }
void put16(QByteArray &d, quint16 v) { d.append(char(v & 0xff)); d.append(char(v >> 8)); }
void put32(QByteArray &d, quint32 v) { put16(d, quint16(v & 0xffff)); put16(d, quint16(v >> 16)); }

} // namespace

QByteArray inflateRaw(const QByteArray &data, bool *ok, int maxOut)
{
    Inflater f(data, qMax(0, maxOut));
    const bool good = f.run();
    if (ok) *ok = good;
    return f.out;
}

QByteArray inflateZlib(const QByteArray &data, bool *ok, int maxOut)
{
    // Tolerate a missing header (some PDF writers) by checking it first.
    if (data.size() >= 2 && (uchar(data[0]) & 0x0f) == 8 && ((uchar(data[0]) << 8) | uchar(data[1])) % 31 == 0)
        return inflateRaw(data.mid(2), ok, maxOut);
    return inflateRaw(data, ok, maxOut);
}

quint32 crc32(const QByteArray &data)
{
    static quint32 table[256];
    static bool init = false;
    if (!init) {
        for (quint32 i = 0; i < 256; i++) {
            quint32 c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    quint32 c = 0xffffffffu;
    const uchar *p = (const uchar *)data.constData();
    for (int i = 0; i < data.size(); i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

// ---- reader ----------------------------------------------------------------------------
bool ZipReader::open(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > ZipFileLimit) return false;
    return load(f.readAll());
}

bool ZipReader::load(const QByteArray &bytes)
{
    m_data = bytes; m_names.clear(); m_index.clear();
    const QByteArray &d = m_data;
    int eocd = -1;
    for (int p = d.size() - 22; p >= 0 && p >= d.size() - 22 - 65535; p--)
        if (u32(d, p) == 0x06054b50) { eocd = p; break; }
    if (eocd < 0) return false;
    const int count = u16(d, eocd + 10);
    const quint32 cd = u32(d, eocd + 16);
    if (cd > quint32(d.size())) return false;
    m_centralOffset = int(cd);
    int p = m_centralOffset;
    for (int i = 0; i < count; i++) {
        if (p < 0 || p > d.size() - 46 || u32(d, p) != 0x02014b50) return false;
        Entry e;
        e.method = u16(d, p + 10);
        e.compSize = u32(d, p + 20);
        e.size = u32(d, p + 24);
        const int nlen = u16(d, p + 28), xlen = u16(d, p + 30), clen = u16(d, p + 32);
        e.offset = u32(d, p + 42);
        e.centralOffset = p;
        e.centralSize = 46 + nlen + xlen + clen;
        if (e.centralSize > d.size() - p) return false;
        const QString name = QString::fromUtf8(d.mid(p + 46, nlen));
        m_index.insert(name, e);
        m_names << name;
        p += 46 + nlen + xlen + clen;
    }
    return true;
}

QByteArray ZipReader::file(const QString &name) const
{
    if (!m_index.contains(name)) return QByteArray();
    const Entry e = m_index.value(name);
    const QByteArray &d = m_data;
    if (e.offset > quint32(d.size()) || e.compSize > quint32(d.size())) return QByteArray();
    const int p = int(e.offset);
    if (p > d.size() - 30 || u32(d, p) != 0x04034b50) return QByteArray();
    const int start = p + 30 + u16(d, p + 26) + u16(d, p + 28);
    if (start > d.size()) return QByteArray();
    const QByteArray raw = d.mid(start, int(e.compSize));
    if (e.method == 0) return raw;
    if (e.method == 8) return inflateRaw(raw);
    return QByteArray();
}

bool ZipReader::saveReplacing(const QString &path, const QMap<QString, QByteArray> &parts) const
{
    if (parts.isEmpty() || QFileInfo(path).exists()) return false;
    QTemporaryFile output(path + ".XXXXXX");
    if (!output.open() || output.write(m_data.constData(), m_centralOffset) != m_centralOffset)
        return false;

    QByteArray central;
    for (int i = 0; i < m_names.size(); ++i) {
        const QString &name = m_names.at(i);
        const Entry entry = m_index.value(name);
        if (!parts.contains(name)) {
            central.append(m_data.constData() + entry.centralOffset, entry.centralSize);
            continue;
        }

        // Reuse the ZIP writer for the new member. Its directory record's
        // local-header offset must be rebased to the original archive.
        ZipWriter single;
        single.add(name, parts.value(name));
        const QByteArray member = single.bytes();
        const int end = member.size() - 22;
        const int memberDirectory = u32(member, end + 16);
        const quint32 offset = output.pos();
        if (output.write(member.constData(), memberDirectory) != memberDirectory)
            return false;
        central.append(member.constData() + memberDirectory, 42);
        put32(central, offset);
        central.append(member.constData() + memberDirectory + 46, end - memberDirectory - 46);
    }

    const quint32 directoryOffset = output.pos();
    if (output.write(central) != central.size()) return false;
    QByteArray end;
    put32(end, 0x06054b50);
    put16(end, 0); put16(end, 0);
    put16(end, m_names.size()); put16(end, m_names.size());
    put32(end, central.size()); put32(end, directoryOffset); put16(end, 0);
    if (output.pos() + end.size() > ZipFileLimit || output.write(end) != end.size() || !output.flush()) return false;
    output.close();
    if (!output.rename(path)) return false;
    output.setAutoRemove(false);
    return true;
}

// ---- writer ----------------------------------------------------------------------------
QByteArray ZipWriter::bytes() const
{
    QByteArray out, central;
    for (int i = 0; i < m_files.size(); i++) {
        const QByteArray name = m_files[i].first.toUtf8();
        const QByteArray &data = m_files[i].second;
        const quint32 crc = crc32(data);
        const quint32 offset = quint32(out.size());
        // local header
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0x0800); put16(out, 0);
        put16(out, 0); put16(out, 0x21);                  // time/date: 1980-01-01
        put32(out, crc); put32(out, data.size()); put32(out, data.size());
        put16(out, name.size()); put16(out, 0);
        out += name; out += data;
        // central entry
        put32(central, 0x02014b50); put16(central, 20); put16(central, 20); put16(central, 0x0800); put16(central, 0);
        put16(central, 0); put16(central, 0x21);
        put32(central, crc); put32(central, data.size()); put32(central, data.size());
        put16(central, name.size()); put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0);
        put32(central, 0); put32(central, offset);
        central += name;
    }
    const quint32 cdOffset = quint32(out.size());
    out += central;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0);
    put16(out, m_files.size()); put16(out, m_files.size());
    put32(out, central.size()); put32(out, cdOffset); put16(out, 0);
    return out;
}

bool ZipWriter::save(const QString &path) const
{
    // Write next to the target first, so a failure never leaves half a file.
    const QString tmp = path + ".part";
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly)) return false;
    const QByteArray b = bytes();
    if (f.write(b) != b.size()) { f.close(); f.remove(); return false; }
    f.close();
    QFile::remove(path);
    return QFile::rename(tmp, path);
}

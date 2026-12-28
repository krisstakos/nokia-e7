#ifndef ZIP_H
#define ZIP_H

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QList>
#include <QPair>
#include <QMap>

// Deflate decoder (RFC 1951). Returns what it could decode; *ok tells if the
// stream was complete. Used for zip entries and PDF FlateDecode streams.
// Output stops at maxOut bytes (decompression bombs: a few KB can claim gigabytes).
enum { InflateLimit = 24 * 1024 * 1024, ZipFileLimit = 40 * 1024 * 1024 };
QByteArray inflateRaw(const QByteArray &data, bool *ok = 0, int maxOut = InflateLimit);
QByteArray inflateZlib(const QByteArray &data, bool *ok = 0, int maxOut = InflateLimit);    // with the 2-byte zlib header
quint32 crc32(const QByteArray &data);

// Reads a whole .zip (docx/odt are small) and gives entries by name.
class ZipReader
{
public:
    bool open(const QString &path);
    bool load(const QByteArray &bytes);
    bool contains(const QString &name) const { return m_index.contains(name); }
    QByteArray file(const QString &name) const;
    bool saveReplacing(const QString &path, const QMap<QString, QByteArray> &parts) const;
    QStringList names() const { return m_names; }
private:
    struct Entry { int method; quint32 compSize, size, offset; int centralOffset, centralSize; };
    QByteArray m_data;
    int m_centralOffset;
    QStringList m_names;
    QMap<QString, Entry> m_index;
};

// Writes a .zip with stored (uncompressed) entries, in the order added:
// valid for both OOXML and ODF (whose "mimetype" must come first, stored).
class ZipWriter
{
public:
    void add(const QString &name, const QByteArray &data) { m_files << qMakePair(name, data); }
    bool save(const QString &path) const;
    QByteArray bytes() const;
private:
    QList<QPair<QString, QByteArray> > m_files;
};

#endif

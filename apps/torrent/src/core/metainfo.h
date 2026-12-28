// .torrent files (BEP 3, multi-file, BEP 12 announce-list, BEP 27 private,
// BEP 47 pad files of hybrid v1/v2 torrents) and magnet links (BEP 9).
#ifndef METAINFO_H
#define METAINFO_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

struct FileEntry {
    QString path;       // relative, '/'-separated, sanitized for FAT
    qint64 offset;      // in the torrent's byte stream
    qint64 length;
    bool pad;           // BEP 47 padding: zeros, never written to disk
    FileEntry() : offset(0), length(0), pad(false) {}
};

class MetaInfo
{
public:
    MetaInfo() : pieceLength(0), totalLength(0), numPieces(0), isPrivate(false), creationDate(0) {}

    // A complete .torrent file.
    bool parseTorrent(const QByteArray &data, QString *error);
    // A bare bencoded info dictionary (from ut_metadata). Computes infoHash.
    bool parseInfo(const QByteArray &info, QString *error);
    // A .torrent rebuilt from what we know (for the resume folder).
    QByteArray toTorrentFile() const;

    bool isValid() const { return numPieces > 0; }
    int pieceSize(int piece) const;
    QByteArray pieceHash(int piece) const { return pieceHashes.mid(piece * 20, 20); }
    QString infoHashHex() const { return QString::fromLatin1(infoHash.toHex()); }

    QByteArray infoHash;      // SHA-1 of the info dictionary (20 bytes)
    QByteArray infoRaw;       // the info dictionary, bencoded, exactly as received
    QString name;
    qint64 pieceLength;
    qint64 totalLength;
    int numPieces;
    QByteArray pieceHashes;   // 20 bytes per piece
    QList<FileEntry> files;
    QList<QStringList> trackers;   // tiers
    QStringList webSeeds;
    bool isPrivate;
    QString comment;
    QString createdBy;
    qint64 creationDate;
};

struct MagnetLink {
    QByteArray infoHash;      // 20 bytes
    QString name;             // dn
    QStringList trackers;     // tr
    QStringList peers;        // x.pe host:port
    // magnet:?xt=urn:btih:<40 hex | 32 base32>&dn=..&tr=..&x.pe=..
    static bool parse(const QString &uri, MagnetLink *out, QString *error);
};

// One path component made safe for FAT32 / Symbian file names.
QString sanitizePathComponent(const QString &s);

#endif

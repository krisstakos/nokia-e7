#include "metainfo.h"
#include "bencode.h"
#include <QCryptographicHash>
#include <QUrl>
#include <QVariant>

using namespace Bencode;

QString sanitizePathComponent(const QString &in)
{
    QString s;
    s.reserve(in.size());
    for (int i = 0; i < in.size(); ++i) {
        QChar c = in.at(i);
        if (c.unicode() < 32 || QString("\\/:*?\"<>|").contains(c)) s += '_';
        else s += c;
    }
    s = s.trimmed();
    while (s.endsWith('.')) s.chop(1);           // FAT drops trailing dots
    if (s.isEmpty() || s == "..") s = "_";
    if (s.size() > 200) s = s.left(200);
    return s;
}

static QString textOf(const QVariantMap &m, const char *key)
{
    QByteArray utf8Key = QByteArray(key) + ".utf-8";
    QByteArray b = m.contains(QString::fromLatin1(utf8Key)) ? bytes(m, utf8Key.constData()) : bytes(m, key);
    return QString::fromUtf8(b.constData(), b.size());
}

int MetaInfo::pieceSize(int piece) const
{
    if (piece < 0 || piece >= numPieces) return 0;
    if (piece < numPieces - 1) return int(pieceLength);
    qint64 rest = totalLength - pieceLength * (numPieces - 1);
    return int(rest);
}

bool MetaInfo::parseInfo(const QByteArray &info, QString *error)
{
    QVariant v;
    QString err;
    if (!decode(info, &v, &err)) { if (error) *error = "bad info dictionary: " + err; return false; }
    if (v.type() != QVariant::Map) { if (error) *error = "info is not a dictionary"; return false; }
    QVariantMap m = v.toMap();

    infoRaw = info;
    infoHash = QCryptographicHash::hash(info, QCryptographicHash::Sha1);
    name = sanitizePathComponent(textOf(m, "name"));
    pieceLength = integer(m, "piece length");
    pieceHashes = bytes(m, "pieces");
    isPrivate = integer(m, "private") == 1;
    files.clear();
    totalLength = 0;

    if (pieceLength <= 0 || pieceLength > 64 * 1024 * 1024) { if (error) *error = "bad piece length"; return false; }
    if (pieceHashes.isEmpty() || pieceHashes.size() % 20) {
        // A v2-only torrent has no "pieces"; we only speak v1 (hybrids are fine).
        if (error) *error = m.contains("meta version") ? "BitTorrent v2-only torrents are not supported" : "bad piece hashes";
        return false;
    }

    if (m.contains("files")) {
        foreach (const QVariant &fv, list(m, "files")) {
            QVariantMap f = fv.toMap();
            FileEntry e;
            e.length = integer(f, "length", -1);
            if (e.length < 0) { if (error) *error = "file without length"; return false; }
            QVariantList parts = f.contains("path.utf-8") ? list(f, "path.utf-8") : list(f, "path");
            QStringList comps;
            foreach (const QVariant &pv, parts) {
                QByteArray b = pv.toByteArray();
                if (b.isEmpty()) continue;
                comps << sanitizePathComponent(QString::fromUtf8(b.constData(), b.size()));
            }
            if (comps.isEmpty()) { if (error) *error = "file without path"; return false; }
            e.pad = bytes(f, "attr").contains('p');
            e.path = name + "/" + comps.join("/");
            e.offset = totalLength;
            totalLength += e.length;
            files << e;
        }
    } else {
        FileEntry e;
        e.length = integer(m, "length", -1);
        if (e.length < 0) { if (error) *error = "missing length"; return false; }
        e.path = name;
        e.offset = 0;
        totalLength = e.length;
        files << e;
    }
    if (totalLength <= 0) { if (error) *error = "torrent is empty"; return false; }
    qint64 n = (totalLength + pieceLength - 1) / pieceLength;
    if (n != pieceHashes.size() / 20) { if (error) *error = "piece count does not match size"; return false; }
    numPieces = int(n);
    return true;
}

bool MetaInfo::parseTorrent(const QByteArray &data, QString *error)
{
    QVariant v;
    QString err;
    int is = -1, ie = -1;
    if (!decode(data, &v, &err, &is, &ie)) { if (error) *error = "not a torrent file: " + err; return false; }
    if (v.type() != QVariant::Map || is < 0) { if (error) *error = "not a torrent file (no info)"; return false; }
    if (!parseInfo(data.mid(is, ie - is), error)) return false;
    QVariantMap m = v.toMap();

    trackers.clear();
    foreach (const QVariant &tier, list(m, "announce-list")) {
        QStringList t;
        foreach (const QVariant &u, tier.toList()) {
            QString s = QString::fromUtf8(u.toByteArray()).trimmed();
            if (!s.isEmpty() && !t.contains(s)) t << s;
        }
        if (!t.isEmpty()) trackers << t;
    }
    QString announce = QString::fromUtf8(bytes(m, "announce")).trimmed();
    if (trackers.isEmpty() && !announce.isEmpty()) trackers << QStringList(announce);

    webSeeds.clear();
    QVariant ul = m.value("url-list");
    if (ul.type() == QVariant::ByteArray) webSeeds << QString::fromUtf8(ul.toByteArray());
    else foreach (const QVariant &u, ul.toList()) webSeeds << QString::fromUtf8(u.toByteArray());

    comment = textOf(m, "comment");
    createdBy = QString::fromUtf8(bytes(m, "created by"));
    creationDate = integer(m, "creation date");
    return true;
}

QByteArray MetaInfo::toTorrentFile() const
{
    // Hand-assembled so the info dictionary keeps its original bytes.
    QVariantMap m;
    QVariantList tiers;
    foreach (const QStringList &t, trackers) {
        QVariantList l;
        foreach (const QString &u, t) l << u.toUtf8();
        tiers << QVariant(l);
    }
    if (!trackers.isEmpty() && !trackers.first().isEmpty()) m["announce"] = trackers.first().first().toUtf8();
    if (!tiers.isEmpty()) m["announce-list"] = tiers;
    if (!comment.isEmpty()) m["comment"] = comment.toUtf8();
    if (creationDate) m["creation date"] = creationDate;
    m["created by"] = QByteArray("E7 Torrent");
    // Keys in sorted order with "4:info<raw>" spliced in at its place.
    QByteArray result = "d";
    bool infoDone = false;
    for (QVariantMap::const_iterator it = m.constBegin(); it != m.constEnd(); ++it) {
        if (!infoDone && it.key() > QLatin1String("info")) {
            result += "4:info" + infoRaw;
            infoDone = true;
        }
        QByteArray k = it.key().toLatin1();
        result += QByteArray::number(k.size()) + ":" + k + encode(it.value());
    }
    if (!infoDone) result += "4:info" + infoRaw;
    result += "e";
    return result;
}

static QByteArray base32Decode(const QByteArray &in)
{
    QByteArray out;
    quint64 buf = 0;
    int bits = 0;
    for (int i = 0; i < in.size(); ++i) {
        char c = in.at(i);
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a';
        else if (c >= '2' && c <= '7') v = c - '2' + 26;
        else return QByteArray();
        buf = (buf << 5) | quint64(v);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out += char((buf >> bits) & 0xff);
        }
    }
    return out;
}

bool MagnetLink::parse(const QString &uriIn, MagnetLink *out, QString *error)
{
    QString uri = uriIn.trimmed();
    if (!uri.startsWith("magnet:?", Qt::CaseInsensitive)) { if (error) *error = "not a magnet link"; return false; }
    *out = MagnetLink();
    QByteArray q = uri.mid(8).toUtf8();
    foreach (const QByteArray &kv, q.split('&')) {
        int eq = kv.indexOf('=');
        if (eq <= 0) continue;
        QByteArray key = kv.left(eq).toLower();
        QByteArray rawVal = kv.mid(eq + 1);
        rawVal.replace('+', ' ');
        QString val = QUrl::fromPercentEncoding(rawVal);
        if (key == "xt" || key.startsWith("xt.")) {
            if (val.startsWith("urn:btih:", Qt::CaseInsensitive)) {
                QByteArray h = val.mid(9).toLatin1();
                QByteArray bin = h.size() == 40 ? QByteArray::fromHex(h) : h.size() == 32 ? base32Decode(h) : QByteArray();
                if (bin.size() == 20) out->infoHash = bin;
            }
        } else if (key == "dn") {
            out->name = val;
        } else if (key == "tr" || key.startsWith("tr.")) {
            if (!out->trackers.contains(val)) out->trackers << val;
        } else if (key == "x.pe") {
            out->peers << val;
        }
    }
    if (out->infoHash.size() != 20) {
        if (error) *error = uri.contains("urn:btmh:") ? "BitTorrent v2-only magnet links are not supported"
                                                      : "magnet link has no BitTorrent info-hash";
        return false;
    }
    return true;
}

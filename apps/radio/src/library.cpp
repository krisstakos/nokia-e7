#include "library.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextCodec>
#include <QCoreApplication>

QStringList Library::audioFilters()
{
    return QStringList() << "*.mp3" << "*.MP3" << "*.m4a" << "*.M4A" << "*.aac" << "*.wma" << "*.wav";
}

QVariantList Library::roots() const
{
    QVariantList out;
    QVariantMap m;
#ifdef Q_OS_SYMBIAN
    const char *paths[][2] = { { "E:/", "Mass memory" }, { "F:/", "Memory card" }, { "C:/Data/", "Phone memory" } };
    for (int i = 0; i < 3; i++) {
        if (!QDir(paths[i][0]).exists()) continue;
        m["name"] = paths[i][1]; m["path"] = paths[i][0];
        out << m;
    }
#else
    m["name"] = "Mass memory"; m["path"] = QDir::currentPath() + "/E";
    out << m;
#endif
    return out;
}

QString Library::defaultFolder() const
{
#ifdef Q_OS_SYMBIAN
    if (QDir("E:/Music").exists()) return "E:/Music";
    if (QDir("E:/Sounds/Digital").exists()) return "E:/Sounds/Digital";
    return "E:/";
#else
    return QDir::currentPath() + "/E/Music";
#endif
}

bool Library::exists(const QString &path) const { return !path.isEmpty() && QDir(path).exists(); }

QString Library::parentOf(const QString &path) const
{
    const QVariantList r = roots();
    for (int i = 0; i < r.size(); i++)
        if (QDir(r[i].toMap()["path"].toString()) == QDir(path)) return QString();
    QDir d(path);
    return d.cdUp() ? d.absolutePath() : QString();
}

QString Library::displayName(const QString &path) const
{
    const QVariantList r = roots();
    for (int i = 0; i < r.size(); i++)
        if (QDir(r[i].toMap()["path"].toString()) == QDir(path)) return r[i].toMap()["name"].toString();
    return QDir(path).dirName();
}

QVariantList Library::listDir(const QString &path) const
{
    QVariantList out;
    QDir dir(path);
    const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    for (int i = 0; i < subs.size(); i++) {
        const QString name = subs[i].fileName();
        // Skip the phone's own clutter.
        if (name.startsWith('.') || name.compare("private", Qt::CaseInsensitive) == 0
            || name.compare("system", Qt::CaseInsensitive) == 0 || name.compare("resource", Qt::CaseInsensitive) == 0
            || name.compare("sys", Qt::CaseInsensitive) == 0)
            continue;
        QDir sub(subs[i].absoluteFilePath());
        QVariantMap m;
        m["name"] = name;
        m["path"] = subs[i].absoluteFilePath();
        m["tracks"] = sub.entryList(audioFilters(), QDir::Files).size();
        m["folders"] = sub.entryList(QDir::Dirs | QDir::NoDotAndDotDot).size();
        out << m;
    }
    return out;
}

// ---- tags -----------------------------------------------------------------------------
namespace {

QString decodeText(const QByteArray &raw, int enc)
{
    QString s;
    if (enc == 1 || enc == 2) {                    // UTF-16 (with BOM) / UTF-16BE
        QByteArray b = raw;
        bool le = enc == 1;
        int start = 0;
        if (b.size() >= 2 && (uchar)b[0] == 0xFF && (uchar)b[1] == 0xFE) { le = true; start = 2; }
        else if (b.size() >= 2 && (uchar)b[0] == 0xFE && (uchar)b[1] == 0xFF) { le = false; start = 2; }
        for (int i = start; i + 1 < b.size(); i += 2) {
            ushort c = le ? ((uchar)b[i] | ((uchar)b[i + 1] << 8)) : (((uchar)b[i] << 8) | (uchar)b[i + 1]);
            if (!c) break;
            s += QChar(c);
        }
    } else {
        QByteArray b = raw;
        int z = b.indexOf('\0');
        if (z >= 0) b.truncate(z);
        if (enc == 3) s = QString::fromUtf8(b);
        else {
            // Latin-1 by the spec, but Bulgarian tags are often Windows-1251.
            bool high = false;
            for (int i = 0; i < b.size(); i++) if ((uchar)b[i] >= 0xC0) { high = true; break; }
            QTextCodec *cp = high ? QTextCodec::codecForName("Windows-1251") : 0;
            s = cp ? cp->toUnicode(b) : QString::fromLatin1(b);
        }
    }
    return s.trimmed();
}

int syncsafe(const uchar *p) { return (p[0] << 21) | (p[1] << 14) | (p[2] << 7) | p[3]; }

struct Tags { QString title, artist, album; int bitrate, rate; int frames; int audioStart; };

void readId3v2(const QByteArray &h, Tags &t)
{
    if (h.size() < 10 || !h.startsWith("ID3")) return;
    const int ver = (uchar)h[3];
    const int size = syncsafe((const uchar *)h.constData() + 6);
    t.audioStart = 10 + size;
    int pos = 10;
    const int end = qMin(h.size(), 10 + size);
    while (pos + 10 <= end) {
        const QByteArray id = h.mid(pos, ver == 2 ? 3 : 4);
        int len;
        const uchar *p = (const uchar *)h.constData() + pos;
        if (ver == 2) { len = (p[3] << 16) | (p[4] << 8) | p[5]; pos += 6; }
        else { len = ver == 4 ? syncsafe(p + 4) : (int)((p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7]); pos += 10; }
        if (id.isEmpty() || id[0] == '\0' || len <= 0 || pos + len > end) break;
        if (id == "TIT2" || id == "TT2" || id == "TPE1" || id == "TP1" || id == "TALB" || id == "TAL") {
            const QString v = decodeText(h.mid(pos + 1, len - 1), (uchar)h[pos]);
            if (id == "TIT2" || id == "TT2") t.title = v;
            else if (id == "TPE1" || id == "TP1") t.artist = v;
            else t.album = v;
        }
        pos += len;
    }
}

// The first MPEG audio frame: bitrate and sample rate, and the frame count if
// there is a Xing/Info header (VBR).
void readFrame(const QByteArray &d, int from, Tags &t)
{
    static const int br1[] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
    static const int br2[] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
    static const int sr[] = { 44100, 48000, 32000, 0 };
    for (int i = qMax(0, from); i + 4 < d.size(); i++) {
        const uchar *p = (const uchar *)d.constData() + i;
        if (p[0] != 0xFF || (p[1] & 0xE6) != 0xE2) continue;      // sync + layer III
        const int ver = (p[1] >> 3) & 3;                          // 3 = MPEG1, 2 = MPEG2, 0 = 2.5
        if (ver == 1) continue;
        const int bi = p[2] >> 4, si = (p[2] >> 2) & 3;
        if (bi == 0 || bi == 15 || si == 3) continue;
        t.bitrate = (ver == 3 ? br1 : br2)[bi];
        t.rate = sr[si] / (ver == 3 ? 1 : ver == 2 ? 2 : 4);
        const int mono = (p[3] >> 6) == 3;
        const int side = ver == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17);
        const int x = i + 4 + side;
        if (x + 12 < d.size() && (d.mid(x, 4) == "Xing" || d.mid(x, 4) == "Info")) {
            const uchar *q = (const uchar *)d.constData() + x;
            if (q[7] & 1) t.frames = (q[8] << 24) | (q[9] << 16) | (q[10] << 8) | q[11];
        }
        return;
    }
}

} // namespace

QVariantList Library::scan(const QString &path, bool recursive) const
{
    QVariantList out;
    QDir dir(path);
    const QFileInfoList files = dir.entryInfoList(audioFilters(), QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (int i = 0; i < files.size(); i++) {
        const QFileInfo &fi = files[i];
        Tags t; t.bitrate = 0; t.rate = 0; t.frames = 0; t.audioStart = 0;
        QFile f(fi.absoluteFilePath());
        if (f.open(QIODevice::ReadOnly)) {
            QByteArray head = f.read(10);
            if (head.startsWith("ID3") && head.size() == 10) {
                const int size = syncsafe((const uchar *)head.constData() + 6);
                head += f.read(qMin(size, 256 * 1024));         // skip giant cover art
                readId3v2(head, t);
                f.seek(10 + size);
                readFrame(f.read(4096), 0, t);
            } else {
                head += f.read(4086);
                readFrame(head, 0, t);
            }
            if (t.title.isEmpty() && fi.size() > 128) {           // ID3v1
                f.seek(fi.size() - 128);
                const QByteArray v1 = f.read(128);
                if (v1.startsWith("TAG")) {
                    t.title = decodeText(v1.mid(3, 30), 0);
                    t.artist = decodeText(v1.mid(33, 30), 0);
                    t.album = decodeText(v1.mid(63, 30), 0);
                }
            }
        }
        int duration = 0;
        if (t.frames && t.rate) duration = int(qint64(t.frames) * (t.rate >= 32000 ? 1152 : 576) / t.rate);
        else if (t.bitrate) duration = int((fi.size() - t.audioStart) * 8 / (t.bitrate * 1000LL));
        QVariantMap m;
        m["path"] = fi.absoluteFilePath();
        m["file"] = fi.fileName();
        m["title"] = t.title.isEmpty() ? fi.completeBaseName() : t.title;
        m["artist"] = t.artist;
        m["album"] = t.album;
        m["duration"] = duration;
        out << m;
    }
    if (recursive) {
        const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
        for (int i = 0; i < subs.size() && out.size() < 2000; i++)
            if (!subs[i].fileName().startsWith('.')) out += scan(subs[i].absoluteFilePath(), true);
    }
    return out;
}

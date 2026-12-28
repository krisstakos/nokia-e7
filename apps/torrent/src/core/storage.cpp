#include "storage.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>

static const int kMaxOpen = 6;
#ifdef Q_OS_SYMBIAN
static const qint64 kMaxFileSize = Q_INT64_C(0xFFFFFFFF);   // FAT32
#else
static const qint64 kMaxFileSize = Q_INT64_C(0x7FFFFFFFFFFFFFFF);
#endif

Storage::Storage() : m_meta(0) {}

Storage::~Storage() { closeAll(); }

void Storage::setup(const MetaInfo *meta, const QString &saveDir)
{
    closeAll();
    m_meta = meta;
    m_dir = saveDir;
}

QString Storage::filePath(int index) const
{
    return m_dir + "/" + m_meta->files.at(index).path;
}

void Storage::closeAll()
{
    foreach (const Handle &h, m_open) { h.file->close(); delete h.file; }
    m_open.clear();
}

QFile *Storage::open(int index, bool forWrite, QString *error)
{
    for (int i = 0; i < m_open.size(); ++i) {
        if (m_open.at(i).index != index) continue;
        Handle h = m_open.takeAt(i);
        if (forWrite && !h.writable) { h.file->close(); delete h.file; break; }
        m_open.prepend(h);
        return h.file;
    }
    QString path = filePath(index);
    if (forWrite) {
        if (m_meta->files.at(index).length > kMaxFileSize) {
            if (error) *error = QObject::tr("%1 is larger than 4 GB, which FAT32 cannot store").arg(m_meta->files.at(index).path);
            return 0;
        }
        QDir().mkpath(QFileInfo(path).absolutePath());
    } else if (!QFile::exists(path)) {
        return 0;
    }
    QFile *f = new QFile(path);
    if (!f->open(forWrite ? QIODevice::ReadWrite : QIODevice::ReadOnly)) {
        if (error) *error = QObject::tr("cannot open %1: %2").arg(path, f->errorString());
        delete f;
        return 0;
    }
    Handle h = { index, f, forWrite };
    m_open.prepend(h);
    while (m_open.size() > kMaxOpen) {
        Handle old = m_open.takeLast();
        old.file->close();
        delete old.file;
    }
    return f;
}

// Calls fn(fileIndex, fileOffset, bufOffset, len) for each file overlapping [offset, offset+len).
template <typename Fn>
static bool forEachSpan(const MetaInfo *meta, qint64 offset, qint64 len, Fn fn)
{
    const QList<FileEntry> &files = meta->files;
    // binary search the first file containing offset
    int lo = 0, hi = files.size() - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (files.at(mid).offset <= offset) lo = mid; else hi = mid - 1;
    }
    qint64 pos = offset, end = offset + len;
    for (int i = lo; i < files.size() && pos < end; ++i) {
        const FileEntry &f = files.at(i);
        qint64 fEnd = f.offset + f.length;
        if (fEnd <= pos) continue;
        qint64 n = qMin(end, fEnd) - pos;
        if (n > 0 && !fn(i, pos - f.offset, int(pos - offset), int(n))) return false;
        pos += n;
    }
    return true;
}

struct StorageWriteOp {
    Storage *self; const QByteArray *data; QString *error;
    bool operator()(int fi, qint64 foff, int boff, int n) const
    {
        if (self->m_meta->files.at(fi).pad) return true;
        QFile *f = self->open(fi, true, error);
        if (!f) return false;
        // Extending a file by seeking past its end is not portable on Symbian:
        // grow it explicitly (FAT fills the gap).
        if (f->size() < foff && !f->resize(foff)) {
            if (error) *error = QObject::tr("cannot grow %1 (disk full?)").arg(f->fileName());
            return false;
        }
        if (!f->seek(foff) || f->write(data->constData() + boff, n) != n) {
            if (error) *error = QObject::tr("write failed on %1: %2").arg(f->fileName(), f->errorString());
            return false;
        }
        return true;
    }
};

struct StorageReadOp {
    Storage *self; QByteArray *out; QString *error;
    bool operator()(int fi, qint64 foff, int boff, int n) const
    {
        if (self->m_meta->files.at(fi).pad) return true;
        QFile *f = self->open(fi, false, error);
        if (!f) return true;                  // not created yet: zeros
        if (foff >= f->size() || !f->seek(foff)) return true;
        if (f->read(out->data() + boff, n) < 0) {
            if (error) *error = QObject::tr("read failed on %1").arg(f->fileName());
            return false;
        }
        return true;
    }
};

bool Storage::write(qint64 offset, const QByteArray &data, QString *error)
{
    StorageWriteOp w = { this, &data, error };
    return forEachSpan(m_meta, offset, data.size(), w);
}

bool Storage::read(qint64 offset, int length, QByteArray *out, QString *error)
{
    out->fill(0, length);
    StorageReadOp r = { this, out, error };
    return forEachSpan(m_meta, offset, length, r);
}

bool Storage::readPiece(int piece, QByteArray *out, QString *error)
{
    return read(qint64(piece) * m_meta->pieceLength, m_meta->pieceSize(piece), out, error);
}

qint64 Storage::fileSizeOnDisk(int index) const
{
    QFileInfo fi(filePath(index));
    return fi.exists() ? fi.size() : -1;
}

bool Storage::fileComplete(int index) const
{
    const FileEntry &f = m_meta->files.at(index);
    return f.pad || fileSizeOnDisk(index) >= f.length;
}

bool Storage::removeFiles()
{
    closeAll();
    bool ok = true;
    QStringList dirs;
    for (int i = 0; i < m_meta->files.size(); ++i) {
        QString p = filePath(i);
        if (QFile::exists(p) && !QFile::remove(p)) ok = false;
        QString d = QFileInfo(p).absolutePath();
        while (d.length() > m_dir.length() && !dirs.contains(d)) {
            dirs << d;
            d = QFileInfo(d).absolutePath();
        }
    }
    // deepest first
    qSort(dirs.begin(), dirs.end());
    for (int i = dirs.size() - 1; i >= 0; --i) QDir().rmdir(dirs.at(i));
    return ok;
}

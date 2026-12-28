// Maps the torrent's byte stream onto files under the save folder.
// Files are created lazily (only when a block lands in them), so skipped
// files cost nothing unless a piece straddles into them.
#ifndef STORAGE_H
#define STORAGE_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QVector>
#include "metainfo.h"

class QFile;

class Storage
{
public:
    Storage();
    ~Storage();

    void setup(const MetaInfo *meta, const QString &saveDir);
    QString saveDir() const { return m_dir; }

    bool write(qint64 offset, const QByteArray &data, QString *error);
    // Missing files/regions read as zeros; returns false only on I/O errors.
    bool read(qint64 offset, int length, QByteArray *out, QString *error);
    bool readPiece(int piece, QByteArray *out, QString *error);

    // Whether a file exists with at least its full size (fast-resume sanity check).
    bool fileComplete(int index) const;
    qint64 fileSizeOnDisk(int index) const;
    QString filePath(int index) const;
    void closeAll();
    bool removeFiles();   // deletes the torrent's files and empty folders

private:
    friend struct StorageWriteOp;
    friend struct StorageReadOp;
    QFile *open(int index, bool forWrite, QString *error);

    const MetaInfo *m_meta;
    QString m_dir;
    struct Handle { int index; QFile *file; bool writable; };
    QList<Handle> m_open;   // most recently used first
};

#endif

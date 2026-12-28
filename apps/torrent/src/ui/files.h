#ifndef TORRENT_FILES_H
#define TORRENT_FILES_H

#include <QObject>
#include <QVariant>

// Folder listing for the in-app browser (Qt 4.7 on Symbian has no FolderListModel).
class Files : public QObject
{
    Q_OBJECT
public:
    explicit Files(QObject *parent = 0) : QObject(parent) {}
    // [{name, path, icon}]: drives and likely places for .torrent files
    Q_INVOKABLE QVariantList roots() const;
    // [{name, path, dir, size}]; filter: "torrent" (folders + .torrent), "dirs", "" (all)
    Q_INVOKABLE QVariantList list(const QString &path, const QString &filter) const;
    Q_INVOKABLE QString parentOf(const QString &path) const;
    Q_INVOKABLE bool isRoot(const QString &path) const;
    Q_INVOKABLE QString nativePath(const QString &path) const;
    Q_INVOKABLE bool makeDir(const QString &path) const;
};

#endif

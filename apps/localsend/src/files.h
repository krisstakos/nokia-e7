#ifndef LS_FILES_H
#define LS_FILES_H

#include <QObject>
#include <QVariant>
#include <QStringList>

// Folder listing for the file picker (Qt 4.7 on Symbian has no FolderListModel).
class Files : public QObject
{
    Q_OBJECT
public:
    explicit Files(QObject *parent = 0) : QObject(parent) {}

    // [{name, path, icon}] for the phone's drives and common folders.
    Q_INVOKABLE QVariantList roots() const;
    // [{name, path, dir, size, mime}], folders first, hidden and system entries left out.
    Q_INVOKABLE QVariantList list(const QString &path) const;
    Q_INVOKABLE QString parentOf(const QString &path) const;
    Q_INVOKABLE bool isRoot(const QString &path) const;
    Q_INVOKABLE double size(const QString &path) const;
    Q_INVOKABLE QString kind(const QString &name) const;   // image | video | audio | doc | app | other
    Q_INVOKABLE QString nativePath(const QString &path) const;
};

#endif

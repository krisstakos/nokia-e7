#ifndef LIBRARY_H
#define LIBRARY_H

#include <QObject>
#include <QVariant>
#include <QStringList>

// Browses folders and reads the tags of the music files in them.
class Library : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList roots READ roots CONSTANT)
    Q_PROPERTY(QString defaultFolder READ defaultFolder CONSTANT)
public:
    explicit Library(QObject *parent = 0) : QObject(parent) {}
    QVariantList roots() const;                  // [{name, path}]
    QString defaultFolder() const;

    // Sub-folders of path: [{name, path, tracks (music files directly inside), folders}]
    Q_INVOKABLE QVariantList listDir(const QString &path) const;
    // Music in path (and below, if recursive): [{path, file, title, artist, album, duration (s)}]
    Q_INVOKABLE QVariantList scan(const QString &path, bool recursive) const;
    Q_INVOKABLE QString parentOf(const QString &path) const;
    Q_INVOKABLE QString displayName(const QString &path) const;
    Q_INVOKABLE bool exists(const QString &path) const;

    static QStringList audioFilters();
};

#endif

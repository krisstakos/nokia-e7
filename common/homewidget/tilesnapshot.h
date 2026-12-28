#ifndef TILE_SNAPSHOT_H
#define TILE_SNAPSHOT_H

#include <QObject>
#include <QVariant>

class TileRefreshListener;

class TileSnapshot : public QObject
{
    Q_OBJECT

public:
    struct Config {
        const char *folder;
        const char *filename;
        const char *mutex;
        const char *name;
        const char *id;
        const char *description;
        const char *icon;
        const char *publishArgument;
    };

    explicit TileSnapshot(const Config &config, const QString &catalogFolder = QString());
    ~TileSnapshot();

    Q_INVOKABLE void save(QObject *tile);
    Q_INVOKABLE bool saveEntry(const QString &entry, QObject *tile);
    Q_INVOKABLE void saveCatalog(const QVariantMap &entries);
    // [x, y, screenWidth, screenHeight] of the last tap on the widget, or [].
    Q_INVOKABLE QVariantList lastTap() const;
    void listenForRefresh();
    static int publishNative(const Config &config, const QString &catalogFolder = QString());

signals:
    void refreshRequested();
    void entrySelected(const QString &entry);

private:
    friend class TileRefreshListener;

    const Config m_config;
    const QString m_catalogFolder;
    TileRefreshListener *m_refresh;
    TileRefreshListener *m_entryListener;
};

#endif

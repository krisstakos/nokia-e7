// QML-facing side of E7 Torrent: the torrent list model and one controller
// object ("app" in QML) with actions, details and settings.
#ifndef TORRENTAPP_H
#define TORRENTAPP_H

#include <QAbstractListModel>
#include <QObject>
#include <QStringList>
#include <QVariantMap>

class Session;
class Torrent;
class QNetworkSession;
class QNetworkConfigurationManager;

class TorrentModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
public:
    enum Roles {
        HashRole = Qt::UserRole + 1, NameRole, StateRole, StateTextRole, ProgressRole, SizeRole, DoneRole,
        DownRateRole, UpRateRole, PeersRole, SeedsRole, EtaRole, RatioRole, ErrorRole, PausedRole,
        HasMetaRole, MetaProgressRole, SequentialRole, QueuedRole
    };
    explicit TorrentModel(Session *s, QObject *parent = 0);
    int rowCount(const QModelIndex &parent = QModelIndex()) const;
    QVariant data(const QModelIndex &index, int role) const;
    int count() const { return m_list.size(); }
    void refresh();
    Torrent *at(int i) const { return m_list.value(i); }

signals:
    void countChanged();

private slots:
    void added(Torrent *t);
    void removed(const QString &hex);

private:
    Session *m_session;
    QList<Torrent *> m_list;
};

class TorrentApp : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject *torrents READ torrents CONSTANT)
    Q_PROPERTY(double downRate READ downRate NOTIFY ticked)
    Q_PROPERTY(double upRate READ upRate NOTIFY ticked)
    Q_PROPERTY(QString status READ status NOTIFY ticked)
    Q_PROPERTY(bool online READ online NOTIFY networkChanged)
    Q_PROPERTY(QString networkName READ networkName NOTIFY networkChanged)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QString upnpStatus READ upnpStatus NOTIFY upnpChanged)
public:
    explicit TorrentApp(const QString &dataDir, QObject *parent = 0);
    ~TorrentApp();

    void start();
    bool eventFilter(QObject *o, QEvent *e);   // QFileOpenEvent: .torrent opened from elsewhere

    QObject *torrents() const;
    double downRate() const;
    double upRate() const;
    QString status() const;
    bool online() const { return m_online; }
    QString networkName() const { return m_networkName; }
    QVariantMap settings() const;
    QString upnpStatus() const;

    Q_INVOKABLE void add(const QString &text);
    Q_INVOKABLE void pause(const QString &hash);
    Q_INVOKABLE void resume(const QString &hash);
    Q_INVOKABLE void pauseAll();
    Q_INVOKABLE void resumeAll();
    Q_INVOKABLE void remove(const QString &hash, bool deleteFiles);
    Q_INVOKABLE void recheck(const QString &hash);
    Q_INVOKABLE void announce(const QString &hash);
    Q_INVOKABLE void setSequential(const QString &hash, bool on);
    Q_INVOKABLE QVariantMap details(const QString &hash) const;
    Q_INVOKABLE QVariantList files(const QString &hash) const;
    Q_INVOKABLE QVariantList trackers(const QString &hash) const;
    Q_INVOKABLE QVariantList peers(const QString &hash) const;
    Q_INVOKABLE void setFileWanted(const QString &hash, int index, bool wanted);
    Q_INVOKABLE void setAllFilesWanted(const QString &hash, bool wanted);
    Q_INVOKABLE void addTracker(const QString &hash, const QString &url);
    Q_INVOKABLE void saveSettings(const QVariantMap &s);
    Q_INVOKABLE QString clipboardText() const;
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE bool openPath(const QString &path);
    Q_INVOKABLE QString tlsInfo() const;
    Q_INVOKABLE void connectNetwork();

signals:
    void ticked();
    void toast(const QString &text);
    void networkChanged();
    void settingsChanged();
    void upnpChanged();
    void torrentAdded(const QString &hash);

private slots:
    void onTick();
    void onAdded(Torrent *t);
    void onSessionOpened();
    void onSessionError();

private:
    Torrent *find(const QString &hash) const;

    Session *m_session;
    TorrentModel *m_model;
    QNetworkConfigurationManager *m_mgr;
    QNetworkSession *m_net;
    bool m_online;
    QString m_networkName;
    bool m_started;
};

#endif

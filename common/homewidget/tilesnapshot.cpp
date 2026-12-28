#include "tilesnapshot.h"
#include "homewidget.h"
#include "hspublisher.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QRegExp>
#include <QTemporaryFile>
#include <QTimer>
#include <QtAlgorithms>
#include <apacmdln.h>
#include <apgcli.h>
#include <apgtask.h>
#include <e32property.h>
#include <e32std.h>
#include <f32file.h>
#include <w32std.h>

namespace {

const TUint KRefreshKey = 1;
const TUint KEntryKey = 2;
// Where the last tap on the widget was, for widgets with several buttons: the
// home screen only says "selected", so the publisher asks the window server
// for the pointer position as the event arrives. (x << 16 | y), (w << 16 | h).
const TUint KTapKey = 3;
const TUint KTapScreenKey = 4;

TUid refreshCategory()
{
    return TUid::Uid(RProcess().SecureId().iId);
}

TInt defineRefreshProperty(TUint key)
{
    const TUid sid = refreshCategory();
    const TSecurityPolicy policy(TSecureId(sid.iUid), ECapability_None);
    const RProperty::TType type = key == KEntryKey ? RProperty::EByteArray : RProperty::EInt;
    const TInt result = RProperty::Define(sid, key, type, policy, policy);
    return result == KErrAlreadyExists ? KErrNone : result;
}

void recordTap()
{
    RWsSession ws;
    if (ws.Connect() != KErrNone)
        return;
    const TPoint p = ws.PointerCursorPosition();
    TSize size;
    CWsScreenDevice *screen = new CWsScreenDevice(ws);
    if (screen && screen->Construct() == KErrNone)
        size = screen->SizeInPixels();
    delete screen;
    ws.Close();
    if (defineRefreshProperty(KTapKey) == KErrNone)
        RProperty::Set(refreshCategory(), KTapKey, TInt((p.iX & 0xffff) << 16 | (p.iY & 0xffff)));
    if (defineRefreshProperty(KTapScreenKey) == KErrNone)
        RProperty::Set(refreshCategory(), KTapScreenKey,
                       TInt((size.iWidth & 0xffff) << 16 | (size.iHeight & 0xffff)));
}

void startRefreshAppL(bool foreground)
{
    RWsSession ws;
    User::LeaveIfError(ws.Connect());
    TApaTask task = TApaTaskList(ws).FindApp(refreshCategory());
    const bool running = task.Exists();
    if (running && foreground)
        task.BringToForeground();
    ws.Close();
    if (running)
        return;

    RApaLsSession appList;
    User::LeaveIfError(appList.Connect());
    CleanupClosePushL(appList);
    CApaCommandLine *command = CApaCommandLine::NewLC();
    command->SetExecutableNameL(RProcess().FileName());
    command->SetCommandL(foreground ? EApaCommandRun : EApaCommandBackground);
    User::LeaveIfError(appList.StartApp(*command));
    CleanupStack::PopAndDestroy(command);
    CleanupStack::PopAndDestroy(&appList);
}

QString sharedTile(const TileSnapshot::Config &config)
{
    return QString("%1/%2").arg(config.folder).arg(config.filename);
}

QString entryTile(const TileSnapshot::Config &config, const QString &entry)
{
    return QString("%1/entry-%2.png").arg(config.folder).arg(entry);
}

bool validEntry(const QString &entry)
{
    return QRegExp("[a-z0-9]{1,32}").exactMatch(entry);
}

bool storeData(const QByteArray &data, const QString &path)
{
    QString source;
    {
        QTemporaryFile file(QFileInfo(path).path() + "/tile-XXXXXX");
        if (!file.open() || file.write(data) != data.size() || !file.flush())
            return false;
        source = QDir::toNativeSeparators(file.fileName());
        file.setAutoRemove(false);
    }
    const QString target = QDir::toNativeSeparators(path);

    // The widget must see a complete PNG when it reads the file.
    RFs files;
    TInt result = files.Connect();
    if (result == KErrNone) {
        const TPtrC from(reinterpret_cast<const TUint16 *>(source.utf16()), source.size());
        const TPtrC to(reinterpret_cast<const TUint16 *>(target.utf16()), target.size());
        result = files.Replace(from, to);
        files.Close();
    }
    if (result != KErrNone) {
        QFile::remove(source);
        qWarning("Could not save widget image: %d", result);
    }
    return result == KErrNone;
}

bool storeTile(const QImage &image, const QString &path)
{
    QByteArray data;
    QBuffer png(&data);
    return !image.isNull() && png.open(QIODevice::WriteOnly) &&
        image.save(&png, "PNG") && storeData(data, path);
}

class TilePublisher : public QObject, public HsPublisher::Listener
{
    Q_OBJECT

public:
    explicit TilePublisher(const TileSnapshot::Config &config, const QString &entry = QString(),
                           const QString &name = QString(), bool foreground = false)
        : m_config(config), m_entry(entry),
          m_name(entry.isEmpty() ? QByteArray(config.name) : name.toUtf8()),
          m_id(entry.isEmpty() ? QByteArray(config.id)
                              : QByteArray(config.id) + "." + entry.toLatin1()),
          m_foreground(foreground), m_publisher(0), m_nextImage(0), m_republish(false) {}

    ~TilePublisher() { delete m_publisher; }

    bool start()
    {
        m_publisher = HsPublisher::create(this, m_name.constData(), m_id.constData(),
                                          m_config.description, m_config.icon);
        if (!m_publisher)
            return false;

        m_update.setSingleShot(true);
        m_update.setInterval(150);
        connect(&m_update, SIGNAL(timeout()), this, SLOT(publish()));
        m_refresh.setSingleShot(true);
        m_refresh.setInterval(150);
        connect(&m_refresh, SIGNAL(timeout()), this, SLOT(requestRefresh()));
        if (m_entry.isEmpty()) {
            connect(&m_watch, SIGNAL(directoryChanged(QString)), &m_update, SLOT(start()));
            m_watch.addPath(m_config.folder);
            if (m_watch.directories().isEmpty()) {
                // No directory watch: poll, but slowly (each poll re-reads the tile).
                connect(&m_poll, SIGNAL(timeout()), &m_update, SLOT(start()));
                m_poll.start(60000);
            }
        }

        const QFileInfo first(tilePath(0));
        const QFileInfo second(tilePath(1));
        m_nextImage = !first.exists() ||
            (second.exists() && first.lastModified() <= second.lastModified()) ? 0 : 1;
        m_update.start();
        return true;
    }

    void schedulePublish() { m_update.start(); }

    bool removeEntry()
    {
        m_update.stop();
        m_refresh.stop();
        QFile::remove(tilePath(0));
        QFile::remove(tilePath(1));
        return m_publisher->remove();
    }

private slots:
    void requestRefresh() { requestRefresh(true); }

private:
    void requestRefresh(bool launch)
    {
        const TUint key = m_entry.isEmpty() ? KRefreshKey : KEntryKey;
        TInt result = defineRefreshProperty(key);
        if (result == KErrNone) {
            const QByteArray id = m_entry.toLatin1();
            const TPtrC8 value(reinterpret_cast<const TUint8 *>(id.constData()), id.size());
            result = m_entry.isEmpty() ? RProperty::Set(refreshCategory(), key, 1)
                                       : RProperty::Set(refreshCategory(), key, value);
        }
        if (result == KErrNone && launch) {
            TRAP(result, startRefreshAppL(m_foreground));
        }
        if (result != KErrNone)
            qWarning("Could not request widget refresh: %d", result);
    }

private slots:
    void publish()
    {
        QFile source(m_entry.isEmpty() ? sharedTile(m_config) : entryTile(m_config, m_entry));
        if (!source.open(QIODevice::ReadOnly))
            return;
        const QByteArray png = source.readAll();
        source.close();
        const bool changed = png != m_currentPng;
        if (!changed && !m_republish)
            return;
        m_republish = false;

        if (changed) {
            const QString path = tilePath(m_nextImage);
            if (!storeTile(QImage::fromData(png, "PNG"), path))
                return;
            m_currentPng = png;
            m_currentPath = QDir::toNativeSeparators(path).toLatin1();
            m_nextImage ^= 1;
        }
        if (!m_publisher->publishImage(m_currentPath.constData())) {
            m_republish = true;
            qWarning("Could not publish widget image");
        }
    }

private:
    QString tilePath(int index) const
    {
        // Change paths because Belle caches the images by filename.
        return m_entry.isEmpty() ? QString("%1/native-tile-%2.png").arg(m_config.folder).arg(index)
             : QString("%1/entry-%2-tile-%3.png").arg(m_config.folder).arg(m_entry).arg(index);
    }

    void widgetSelected()
    {
        if (m_entry.isEmpty())
            recordTap();
        m_refresh.start();
    }

    void widgetShown()
    {
        // Schedule the refresh after the ROM observer returns.
        m_republish = true;
        m_update.start();
        // Someone is looking at the home screen: ask a running app for fresh data
        // (at most every 10 min, and without starting it). Apps can then refresh
        // rarely in the background instead of on a short timer.
        const QDateTime now = QDateTime::currentDateTime();
        if (!m_lastShownRefresh.isValid() || m_lastShownRefresh.secsTo(now) >= 600) {
            m_lastShownRefresh = now;
            requestRefresh(false);
        }
    }

    const TileSnapshot::Config &m_config;
    const QString m_entry;
    const QByteArray m_name;
    const QByteArray m_id;
    const bool m_foreground;
    HsPublisher *m_publisher;
    QFileSystemWatcher m_watch;
    QTimer m_update;
    QTimer m_refresh;
    QTimer m_poll;
    QByteArray m_currentPng;
    QByteArray m_currentPath;
    int m_nextImage;
    bool m_republish;
    QDateTime m_lastShownRefresh;
};

bool readCatalog(const QString &path, QVariantMap &entries)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QDataStream input(&file);
    input >> entries;
    return input.status() == QDataStream::Ok;
}

bool writeCatalog(const QString &path, const QVariantMap &entries)
{
    QByteArray bytes;
    QDataStream output(&bytes, QIODevice::WriteOnly);
    output << entries;
    return output.status() == QDataStream::Ok && storeData(bytes, path);
}

class TileCatalog : public QObject
{
    Q_OBJECT

public:
    TileCatalog(const TileSnapshot::Config &config, const QString &folder)
        : m_config(config), m_folder(folder)
    {
        QDir().mkpath(folder);
        readCatalog(folder + "/registered", m_registered);
        m_update.setSingleShot(true);
        m_update.setInterval(150);
        connect(&m_update, SIGNAL(timeout()), this, SLOT(sync()));
        m_watch.addPath(folder);
        m_watch.addPath(config.folder);
        connect(&m_watch, SIGNAL(directoryChanged(QString)), &m_update, SLOT(start()));
        // The watch catches changes; this is only a safety net. Every sync makes each
        // entry re-read its tile file, so a 5 s poll kept the phone busy for nothing.
        connect(&m_poll, SIGNAL(timeout()), this, SLOT(sync()));
        m_poll.start(m_watch.directories().isEmpty() ? 30000 : 5 * 60000);
        m_update.start();
    }

    ~TileCatalog() { qDeleteAll(m_publishers); }

private slots:
    void sync()
    {
        QVariantMap desired;
        if (!readCatalog(m_folder + "/desired", desired))
            return;
        QVariantMap registered = m_registered;
        foreach (const QString &entry, registered.keys()) {
            if (desired.contains(entry) || !validEntry(entry))
                continue;
            TilePublisher *publisher = getPublisher(entry, registered.value(entry).toString());
            if (publisher && publisher->removeEntry())
                registered.remove(entry);
            delete m_publishers.take(entry);
        }

        for (QVariantMap::const_iterator it = desired.constBegin(); it != desired.constEnd(); ++it) {
            const QString &entry = it.key();
            if (!validEntry(entry))
                continue;
            // Keep the native name stable so edits do not displace a widget.
            const QString name = registered.value(entry, it.value()).toString();
            if (TilePublisher *publisher = getPublisher(entry, name)) {
                registered.insert(entry, name);
                publisher->schedulePublish();
            }
        }
        if (registered != m_registered && writeCatalog(m_folder + "/registered", registered))
            m_registered = registered;
    }

private:
    TilePublisher *getPublisher(const QString &entry, const QString &name)
    {
        TilePublisher *publisher = m_publishers.value(entry);
        if (!publisher) {
            publisher = new TilePublisher(m_config, entry, name, true);
            if (!publisher->start()) {
                delete publisher;
                return 0;
            }
            m_publishers.insert(entry, publisher);
        }
        return publisher;
    }

    const TileSnapshot::Config &m_config;
    const QString m_folder;
    QVariantMap m_registered;
    QMap<QString, TilePublisher *> m_publishers;
    QFileSystemWatcher m_watch;
    QTimer m_update;
    QTimer m_poll;
};

} // namespace

class TileRefreshListener : public CActive
{
public:
    explicit TileRefreshListener(TileSnapshot *owner, TUint key = KRefreshKey)
        : CActive(CActive::EPriorityStandard), m_owner(owner), m_key(key)
    {
        CActiveScheduler::Add(this);
    }

    ~TileRefreshListener()
    {
        Cancel();
        m_property.Close();
    }

    TInt start()
    {
        TInt result = defineRefreshProperty(m_key);
        if (result != KErrNone)
            return result;
        result = m_property.Attach(refreshCategory(), m_key);
        if (result == KErrNone)
            RunL();
        return result;
    }

private:
    void RunL()
    {
        m_property.Subscribe(iStatus);
        SetActive();
        if (m_key == KEntryKey) {
            TBuf8<32> value;
            if (m_property.Get(value) == KErrNone && value.Length() &&
                m_property.Set(KNullDesC8) == KErrNone) {
                const QString entry = QString::fromLatin1(
                    reinterpret_cast<const char *>(value.Ptr()), value.Length());
                if (validEntry(entry))
                    emit m_owner->entrySelected(entry);
            }
            return;
        }
        TInt pending = 0;
        if (m_property.Get(pending) == KErrNone && pending &&
            m_property.Set(0) == KErrNone)
            emit m_owner->refreshRequested();
    }

    void DoCancel() { m_property.Cancel(); }

    TileSnapshot *m_owner;
    const TUint m_key;
    RProperty m_property;
};

TileSnapshot::TileSnapshot(const Config &config, const QString &catalogFolder)
    : m_config(config), m_catalogFolder(catalogFolder), m_refresh(0), m_entryListener(0)
{
}

TileSnapshot::~TileSnapshot()
{
    delete m_refresh;
    delete m_entryListener;
}

void TileSnapshot::listenForRefresh()
{
    m_refresh = new TileRefreshListener(this);
    const TInt status = m_refresh->start();
    if (status != KErrNone)
        qWarning("Could not listen for widget refresh: %d", status);
    if (!m_catalogFolder.isEmpty()) {
        m_entryListener = new TileRefreshListener(this, KEntryKey);
        const TInt result = m_entryListener->start();
        if (result != KErrNone)
            qWarning("Could not listen for widget selections: %d", result);
    }
}

QVariantList TileSnapshot::lastTap() const
{
    TInt tap = 0, screen = 0;
    QVariantList result;
    if (RProperty::Get(refreshCategory(), KTapKey, tap) == KErrNone &&
        RProperty::Get(refreshCategory(), KTapScreenKey, screen) == KErrNone)
        result << int((TUint(tap) >> 16) & 0xffff) << int(tap & 0xffff)
               << int((TUint(screen) >> 16) & 0xffff) << int(screen & 0xffff);
    return result;
}

bool TileSnapshot::saveEntry(const QString &entry, QObject *tile)
{
    if (m_catalogFolder.isEmpty() || !validEntry(entry) || !QDir().mkpath(m_config.folder))
        return false;
    return storeTile(HomeWidget::renderTile(tile), entryTile(m_config, entry));
}

void TileSnapshot::saveCatalog(const QVariantMap &entries)
{
    if (m_catalogFolder.isEmpty() || !QDir().mkpath(m_catalogFolder))
        return;
    const QString path = m_catalogFolder + "/desired";
    QVariantMap previous;
    if (readCatalog(path, previous) && previous == entries)
        return;
    if (!writeCatalog(path, entries))
        return;
    foreach (const QString &entry, previous.keys()) {
        if (validEntry(entry) && !entries.contains(entry))
            QFile::remove(entryTile(m_config, entry));
    }
}

void TileSnapshot::save(QObject *tile)
{
    if (!QDir().mkpath(m_config.folder) ||
        !storeTile(HomeWidget::renderTile(tile), sharedTile(m_config)))
        return;

    const QString mutexName = m_config.mutex;
    const TPtrC mutex(reinterpret_cast<const TUint16 *>(mutexName.utf16()), mutexName.size());
    RMutex publisher;
    if (publisher.OpenGlobal(mutex) == KErrNone) {
        publisher.Close();
        return;
    }

    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 QStringList() << m_config.publishArgument))
        qWarning("Could not start widget publisher");
}

int TileSnapshot::publishNative(const Config &config, const QString &catalogFolder)
{
    const QString mutexName = config.mutex;
    const TPtrC mutex(reinterpret_cast<const TUint16 *>(mutexName.utf16()), mutexName.size());
    RMutex instance;
    const TInt status = instance.CreateGlobal(mutex);
    if (status != KErrNone)
        return status == KErrAlreadyExists ? 0 : 1;
    int result;
    {
        TilePublisher publisher(config, QString(), QString(), !catalogFolder.isEmpty());
        if (!publisher.start())
            result = 2;
        else if (catalogFolder.isEmpty())
            result = QCoreApplication::exec();
        else {
            TileCatalog catalog(config, catalogFolder);
            result = QCoreApplication::exec();
        }
    }
    instance.Close();
    return result;
}

#include "tilesnapshot.moc"

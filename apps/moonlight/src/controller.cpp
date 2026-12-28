#include "controller.h"
#include "identity.h"
#include "session.h"
#include "streamview.h"
#include "videodecoder.h"
#include "gamepadoverlay.h"
#include "audiooutput.h"
#include "rumble.h"
extern "C" {
#include "Limelight.h"
}

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <qmath.h>
#include <QVariantMap>
#include <psa/crypto.h>

static const int kMaxLogLines = 200;

// ---------------------------------------------------------------------------
void Job::run()
{
    switch (m_op) {
    case LoadIdentity: {
        emit log("loading client identity (first run generates an RSA-2048 key; this takes a while)");
        psa_crypto_init();
        m_ok = m_c->m_identity->loadOrCreate(m_c->dataDir(), &m_error);
        break;
    }
    case Connect: {
        GameStream gs(m_c->m_host, m_c->m_identity, m_c->m_serverCert);
        m_ok = gs.serverInfo(&server, &m_error);
        tls = gs.lastTlsVersion();
        if (m_ok && server.paired) {
            QString e;
            if (!gs.appList(&apps, &e))
                emit log("applist failed: " + e);
            else
                fetchArt(gs);
        }
        break;
    }
    case Pair: {
        GameStream gs(m_c->m_host, m_c->m_identity, QByteArray());
        m_ok = gs.pair(m_c->m_pin, &serverCert, &m_error);
        tls = gs.lastTlsVersion();
        if (m_ok) {
            GameStream gs2(m_c->m_host, m_c->m_identity, serverCert);
            gs2.serverInfo(&server, &m_error);
            if (gs2.appList(&apps, &m_error))
                fetchArt(gs2);
        }
        break;
    }
    case Launch: {
        // m_arg: app index, bit 16 = quit the running game first
        const bool quitFirst = m_arg & 0x10000;
        const AppEntry &app = m_c->m_apps.at(m_arg & 0xffff);
        GameStream gs(m_c->m_host, m_c->m_identity, m_c->m_serverCert);
        if (quitFirst) {
            emit log("quitting the running game first");
            if (!gs.quitApp(&m_error)) {
                m_error = "could not quit the running game: " + m_error;
                break;
            }
        }
        // Fresh state: the list may be stale (game started/quit on the PC itself).
        if (!gs.serverInfo(&server, &m_error))
            break;
        if (server.currentGame != 0 && server.currentGame != app.id) {
            conflict = true;
            m_error = "another game is running";
            break;
        }
        QStringList wh = m_c->m_resolution.split('x');
        StreamParams p;
        p.host = m_c->m_host;
        p.server = server;
        p.width = wh.value(0).toInt();
        p.height = wh.value(1).toInt();
        p.fps = m_c->m_fps;
        p.bitrateKbps = m_c->m_bitrate;
        p.packetSize = 1024;
        emit log(QString("launching \"%1\" (id %2) at %3x%4@%5").arg(app.title).arg(app.id).arg(p.width).arg(p.height).arg(p.fps));
        if (!gs.launch(server, app.id, p.width, p.height, p.fps, &p.launch, &m_error))
            break;
        tls = gs.lastTlsVersion();
        emit log("session URL: " + p.launch.rtspUrl);
        m_ok = m_c->m_session->start(p, &m_error);
        break;
    }
    case Quit: {
        m_c->m_session->stop();
        GameStream gs(m_c->m_host, m_c->m_identity, m_c->m_serverCert);
        m_ok = gs.quitApp(&m_error);
        break;
    }
    case StopStream:
        m_c->m_session->stop();
        m_ok = true;
        break;
    case Poll: {
        GameStream gs(m_c->m_host, m_c->m_identity, m_c->m_serverCert);
        server = m_c->m_server;
        m_ok = gs.quickStatus(&server, &m_error);
        break;
    }
    case Wake:
        m_ok = wakeOnLan(m_c->m_mac, m_c->m_host, &m_error);
        break;
    case Discover:
        emit log("mDNS: looking for _nvstream._tcp hosts...");
        hosts = discoverHosts(3500, &m_error);
        foreach (const DiscoveredHost &h, hosts)
            emit log(QString("mDNS: found \"%1\" at %2:%3").arg(h.name).arg(h.address).arg(h.port));
        m_ok = m_error.isEmpty();
        break;
    }
}

// Box art is cached per host and app id; fetched once.
void Job::fetchArt(GameStream &gs)
{
    QDir().mkpath(m_c->dataDir() + "/art");
    int fetched = 0;
    foreach (const AppEntry &a, apps) {
        QString path = m_c->artPath(a.id);
        if (QFile::exists(path))
            continue;
        QByteArray png;
        QString e;
        if (!gs.boxArt(a.id, &png, &e)) {
            emit log(QString("box art for \"%1\": %2").arg(a.title).arg(e));
            continue;
        }
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(png);
            fetched++;
        }
    }
    if (fetched)
        emit log(QString("fetched %1 box art image(s)").arg(fetched));
}

// ---------------------------------------------------------------------------
Controller::Controller(QObject *parent)
    : QObject(parent), m_fps(30), m_bitrate(4000), m_identity(new Identity), m_identityReady(false),
      m_searching(false), m_logPending(false), m_online(false), m_pendingOp(-1), m_pendingArg(0), m_logFile(0), m_job(0), m_toastUntil(0), m_audioTest(0)
{
    QSettings s;
    m_host = s.value("host").toString();
    m_serverCert = s.value("servercert").toByteArray();
    m_mac = s.value("mac").toString();
    m_savedName = s.value("hostname").toString();
    m_resolution = s.value("resolution", "640x360").toString();
    m_fps = s.value("fps", 30).toInt();
    m_bitrate = s.value("bitrate", 4000).toInt();

#ifdef Q_OS_SYMBIAN
    m_logFile = new QFile("C:/Data/moonlight-log.txt");
#else
    m_logFile = new QFile(QDir::homePath() + "/moonlight-log.txt");
#endif
    m_logFile->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);

    m_view = new StreamView;
    m_view->setWindowTitle("Moonlight stream");
    m_decoder = new VideoDecoder(m_view, this);
    m_session = new Session(m_decoder, this);
    m_view->setSession(m_session);
    m_audio = new AudioOutput(this);
    m_session->setAudio(m_audio);
    m_rumble = new Rumble(this);

    connect(m_decoder, SIGNAL(log(QString)), this, SLOT(addLog(QString)), Qt::QueuedConnection);
    connect(m_decoder, SIGNAL(fatal(QString)), this, SLOT(decoderFatal(QString)), Qt::QueuedConnection);
    connect(m_session, SIGNAL(log(QString)), this, SLOT(addLog(QString)), Qt::QueuedConnection);
    connect(m_session, SIGNAL(stage(QString)), this, SLOT(setStage(QString)), Qt::QueuedConnection);
    connect(m_session, SIGNAL(started()), this, SLOT(streamStarted()), Qt::QueuedConnection);
    connect(m_session, SIGNAL(terminated(int)), this, SLOT(streamTerminated(int)), Qt::QueuedConnection);
    connect(m_view, SIGNAL(exitRequested()), this, SLOT(stopStream()));
    connect(m_view, SIGNAL(quitRequested()), this, SLOT(quitApp()));
    connect(m_view, SIGNAL(editFinished()), this, SLOT(editFinished()));
    connect(m_decoder, SIGNAL(surfaceShown(bool)), m_view, SLOT(setVideoShown(bool)));
    connect(m_audio, SIGNAL(log(QString)), this, SLOT(addLog(QString)), Qt::QueuedConnection);
    connect(m_audio, SIGNAL(volumeChanged(int)), this, SLOT(volumeChanged(int)));
    connect(m_rumble, SIGNAL(log(QString)), this, SLOT(addLog(QString)));
    connect(m_session, SIGNAL(rumble(int,int)), m_rumble, SLOT(set(int,int)), Qt::QueuedConnection);

    // Like Moonlight: leaving the app (task switcher, a call, the home key)
    // ends the stream; the game keeps running on the PC and can be resumed.
    // The grace period ignores brief focus blips.
    m_background = new QTimer(this);
    m_background->setSingleShot(true);
    m_background->setInterval(1000);
    connect(m_background, SIGNAL(timeout()), this, SLOT(backgrounded()));
    qApp->installEventFilter(this);

    // Like Moonlight: keep checking the PC while the menu is up (online state,
    // running game). Plain HTTP, no TLS, so it is cheap.
    QTimer *poller = new QTimer(this);
    connect(poller, SIGNAL(timeout()), this, SLOT(poll()));
    poller->start(5000);

    QTimer *stats = new QTimer(this);
    connect(stats, SIGNAL(timeout()), this, SLOT(showStats()));
    stats->start(1000);
}

Controller::~Controller()
{
    if (m_job)
        m_job->wait();
    delete m_session;
    m_session = 0;
    delete m_view;
    delete m_identity;
}

QString Controller::dataDir() const
{
#ifdef Q_OS_SYMBIAN
    return QCoreApplication::applicationDirPath(); // C:/private/<uid>
#else
    return QDir::homePath() + "/.moonlight-e7";
#endif
}

void Controller::addLog(const QString &line)
{
    QString l = QDateTime::currentDateTime().toString("hh:mm:ss ") + line;
    qDebug("[moonlight] %s", qPrintable(line));
    if (m_logFile && m_logFile->isOpen()) {
        m_logFile->write(l.toUtf8() + "\n");
        m_logFile->flush();
    }
    m_log.append(l);
    while (m_log.size() > kMaxLogLines)
        m_log.removeFirst();
    // The QML log view re-lays out all of it on every change: batch updates.
    if (!m_logPending) {
        m_logPending = true;
        QTimer::singleShot(300, this, SLOT(flushLog()));
    }
}

void Controller::setStatus(const QString &s)
{
    m_status = s;
    addLog("status: " + s);
    emit statusChanged();
}

void Controller::setHost(const QString &h)
{
    QString t = h.trimmed();
    if (t == m_host)
        return;
    m_host = t;
    m_serverCert.clear(); // a new host needs its own pairing
    QSettings s;
    s.setValue("host", m_host);
    s.remove("servercert");
    m_server = ServerInfo();
    emit pairedChanged();
    emit hostChanged();
}

void Controller::setResolution(const QString &r) { m_resolution = r; QSettings().setValue("resolution", r); emit settingsChanged(); }
void Controller::setFps(int f) { m_fps = f; QSettings().setValue("fps", f); emit settingsChanged(); }
void Controller::setBitrate(int b) { m_bitrate = b; QSettings().setValue("bitrate", b); emit settingsChanged(); }
int Controller::volume() const { return m_audio->volume(); }
void Controller::setVolume(int percent) { m_audio->setVolume(percent); }
bool Controller::rumbleEnabled() const { return m_rumble->enabled(); }
void Controller::setRumbleEnabled(bool on) { m_rumble->setEnabled(on); emit settingsChanged(); }

void Controller::volumeChanged(int percent)
{
    emit settingsChanged();
    m_toast = QString("Volume %1%").arg(percent);
    m_toastUntil = QDateTime::currentMSecsSinceEpoch() + 1500;
    refreshOverlay();
}

bool Controller::eventFilter(QObject *o, QEvent *e)
{
    if (o == qApp) {
        if (e->type() == QEvent::ApplicationDeactivate) {
            if (m_session->running())
                m_background->start();
        } else if (e->type() == QEvent::ApplicationActivate) {
            m_background->stop();
        }
    }
    return QObject::eventFilter(o, e);
}

// debug/audioTest=true in the app's settings: a 2 s 440 Hz tone at start-up,
// through the same path as stream audio (ring buffer, DevSound).
void Controller::audioTestTick()
{
    if (m_audioTest == 0) {
        if (!m_audio->start(48000, 2))
            return;
        addLog("audio test: 2 s tone");
        m_audioTest = 100;
    }
    static int phase = 0;
    qint16 pcm[960 * 2];
    for (int i = 0; i < 960; ++i, ++phase)
        pcm[2 * i] = pcm[2 * i + 1] = qint16(8000 * qSin(2 * M_PI * 440 * phase / 48000.0));
    m_audio->push(pcm, 960);
    if (--m_audioTest > 0) {
        QTimer::singleShot(20, this, SLOT(audioTestTick()));
    } else {
        QTimer::singleShot(500, m_audio, SLOT(stop()));
        addLog("audio test: done");
    }
}

void Controller::backgrounded()
{
    if (!m_session->running())
        return;
    addLog("app went to the background: closing the stream");
    m_rumble->stop();
    stopStream();
    setStatus("Stream closed when the app went to the background. Tap the game to resume.");
}

QString Controller::artPath(int appId) const
{
    QString host = m_host;
    host.replace(QRegExp("[^A-Za-z0-9.-]"), "_");
    return QString("%1/art/%2_%3.png").arg(dataDir()).arg(host).arg(appId);
}

QVariantList Controller::appModel() const
{
    QVariantList l;
    foreach (const AppEntry &a, m_apps) {
        QVariantMap m;
        m["title"] = a.title;
        m["id"] = a.id;
        QString art = artPath(a.id);
        m["art"] = QFile::exists(art) ? QUrl::fromLocalFile(art).toString() : QString();
        m["running"] = m_server.currentGame != 0 && m_server.currentGame == a.id;
        l << m;
    }
    return l;
}

QStringList Controller::discovered() const
{
    QStringList l;
    foreach (const DiscoveredHost &h, m_discovered)
        l << QString("%1 (%2)").arg(h.name).arg(h.address);
    return l;
}

void Controller::discover()
{
    if (busy())
        return;
    m_searching = true;
    emit discoveredChanged();
    setStatus("Searching the network for gaming PCs...");
    runJob(Job::Discover);
}

void Controller::useDiscovered(int index)
{
    if (index < 0 || index >= m_discovered.size())
        return;
    setHost(m_discovered.at(index).address);
    connectHost();
}

QStringList Controller::apps() const
{
    QStringList l;
    foreach (const AppEntry &a, m_apps)
        l << a.title;
    return l;
}

void Controller::runJob(int op, int arg)
{
    if (m_job) {
        // A tap during the background poll runs right after it.
        if (m_job->op() == Job::Poll && op != Job::Poll) {
            m_pendingOp = op;
            m_pendingArg = arg;
            emit busyChanged();
        }
        return;
    }
    m_job = new Job(this, op, arg);
    connect(m_job, SIGNAL(log(QString)), this, SLOT(addLog(QString)), Qt::QueuedConnection);
    connect(m_job, SIGNAL(finished()), this, SLOT(jobDone()));
    m_job->setStackSize(0x20000);
    m_job->start();
    emit busyChanged();
}

void Controller::start()
{
    addLog(QString("Moonlight for E7 - data in %1").arg(dataDir()));
    setStatus("Preparing client identity...");
    runJob(Job::LoadIdentity);
    if (QSettings().value("debug/audioTest", false).toBool())
        QTimer::singleShot(3000, this, SLOT(audioTestTick()));
}

void Controller::connectHost()
{
    if (m_host.isEmpty()) {
        setStatus("Enter the PC's address");
        return;
    }
    if (!m_identityReady) {
        setStatus("Client identity not ready yet");
        return;
    }
    setStatus("Contacting " + m_host + "...");
    runJob(Job::Connect);
}

void Controller::pair()
{
    if (!m_identityReady || m_host.isEmpty())
        return;
    m_pin = QString::number(1000 + (randomBytes(2).toHex().toInt(0, 16) % 9000));
    emit pinChanged();
    setStatus("Enter PIN " + m_pin + " in Sunshine's web UI (PIN tab)");
    runJob(Job::Pair);
}

QString Controller::runningTitle() const
{
    foreach (const AppEntry &a, m_apps)
        if (a.id == m_server.currentGame)
            return a.title;
    return m_server.currentGame ? QString("the running game") : QString();
}

void Controller::launch(int index)
{
    if (index < 0 || index >= m_apps.size() || m_session->running() || busy())
        return;
    if (m_server.currentGame != 0 && m_server.currentGame != m_apps.at(index).id) {
        emit confirmQuitAndLaunch(index, runningTitle(), m_apps.at(index).title);
        return;
    }
    startLaunch(index, false);
}

void Controller::quitAndLaunch(int index)
{
    if (index < 0 || index >= m_apps.size() || m_session->running() || busy())
        return;
    startLaunch(index, true);
}

void Controller::startLaunch(int index, bool quitFirst)
{
    bool resume = m_server.currentGame == m_apps.at(index).id;
    QStringList wh = m_resolution.split('x');
    m_view->setStreamSize(wh.value(0).toInt(), wh.value(1).toInt());
    m_view->setOverlay((resume ? "Resuming " : "Starting ") + m_apps.at(index).title + "...");
    m_view->makeNative();
    m_view->present();
    setStatus((resume ? "Resuming " : "Starting ") + m_apps.at(index).title + "...");
    runJob(Job::Launch, index | (quitFirst ? 0x10000 : 0));
}

void Controller::quitApp()
{
    setStatus("Quitting the app on the PC...");
    m_view->hide();
    runJob(Job::Quit);
}

void Controller::stopStream()
{
    m_rumble->stop();
    m_view->hide();
    if (!m_session->running())
        return;
    setStatus("Disconnecting...");
    runJob(Job::StopStream);
}

void Controller::jobDone()
{
    Job *j = m_job;
    m_job = 0;
    if (!j) {
        emit busyChanged();
        return;
    }
    if (m_pendingOp >= 0) {
        // A user action was waiting for this poll; it supersedes the result.
        int op = m_pendingOp, arg = m_pendingArg;
        m_pendingOp = -1;
        j->deleteLater();
        runJob(op, arg);
        return;
    }
    emit busyChanged();
    if (!j->tls.isEmpty())
        addLog("TLS: " + j->tls);

    switch (j->op()) {
    case Job::LoadIdentity:
        if (j->ok()) {
            m_identityReady = true;
            setStatus("Ready");
            if (!m_host.isEmpty())
                connectHost();
            else
                discover();
        } else {
            setStatus("Identity error: " + j->error());
        }
        break;
    case Job::Connect:
    case Job::Pair:
        if (j->op() == Job::Pair) {
            m_pin.clear();
            emit pinChanged();
            if (j->ok()) {
                m_serverCert = j->serverCert;
                QSettings().setValue("servercert", m_serverCert);
            }
        }
        setOnline(j->ok());
        if (j->ok()) {
            m_server = j->server;
            m_apps = j->apps;
            QSettings st;
            if (!m_server.mac.isEmpty() && m_server.mac != m_mac) {
                m_mac = m_server.mac;
                st.setValue("mac", m_mac);
            }
            if (!m_server.hostname.isEmpty() && m_server.hostname != m_savedName) {
                m_savedName = m_server.hostname;
                st.setValue("hostname", m_savedName);
            }
            addLog(QString("server \"%1\" version %2, state %3, codecs 0x%4, paired %5, current game %6")
                       .arg(m_server.hostname).arg(m_server.appVersion).arg(m_server.state)
                       .arg(m_server.codecModeSupport, 0, 16).arg(m_server.paired).arg(m_server.currentGame));
            setStatus(m_server.paired ? QString("Connected to %1").arg(m_server.hostname)
                                      : QString("%1 found - not paired").arg(m_server.hostname));
        } else {
            if (j->op() == Job::Pair)
                setStatus("Pairing failed: " + j->error());
            else
                setStatus(QString("%1 is offline or not reachable%2")
                              .arg(serverName().isEmpty() ? m_host : serverName())
                              .arg(m_mac.isEmpty() ? QString() : QString(" - tap Wake PC")));
        }
        emit pairedChanged();
        emit appsChanged();
        break;
    case Job::Launch: {
        if (j->ok())
            break;
        m_view->hide();
        if (!j->server.hostname.isEmpty() && m_server.currentGame != j->server.currentGame) {
            m_server = j->server;   // badge follows what the PC says now
            emit appsChanged();
        }
        int index = j->arg() & 0xffff;
        QString title = m_apps.value(index).title;
        if (j->conflict) {
            setStatus(runningTitle() + " is running on " + m_server.hostname);
            emit confirmQuitAndLaunch(index, runningTitle(), title);
            break;
        }
        setStatus("Could not start " + title);
        emit errorDialog("Could not start " + title, j->error());
        QTimer::singleShot(0, this, SLOT(connectHost()));
        break;
    }
    case Job::Quit:
        setStatus(j->ok() ? "Game closed on the PC" : "Quit failed: " + j->error());
        if (!j->ok())
            emit errorDialog("Could not quit the game", j->error());
        if (j->ok())
            QTimer::singleShot(0, this, SLOT(connectHost())); // refresh the "running" badge
        break;
    case Job::StopStream:
        setStatus("Disconnected");
        break;
    case Job::Poll: {
        bool was = m_online;
        if (!j->ok()) {
            if (was) {
                addLog(QString("%1 stopped answering: %2").arg(serverName()).arg(j->error()));
                setStatus(serverName() + " went offline");
            }
            setOnline(false);
            break;
        }
        setOnline(true);
        if (!was || (m_apps.isEmpty() && m_server.paired)) {
            // Came (back) online: full refresh (pairing state, app list, art).
            j->deleteLater();
            addLog(serverName() + " is online");
            connectHost();
            return;
        }
        if (j->server.currentGame != m_server.currentGame) {
            m_server.currentGame = j->server.currentGame;
            m_server.state = j->server.state;
            emit appsChanged();     // running badge
        }
        break;
    }
    case Job::Wake:
        if (j->ok()) {
            setStatus(QString("Wake-on-LAN sent. Waiting for %1 to start...").arg(serverName()));
            addLog("Wake-on-LAN packet sent to " + m_mac);
        } else {
            setStatus("Wake-on-LAN failed: " + j->error());
        }
        break;
    case Job::Discover:
        m_discovered = j->hosts;
        m_searching = false;
        emit discoveredChanged();
        if (!j->ok())
            setStatus("Search failed: " + j->error());
        else if (m_discovered.isEmpty())
            setStatus("No gaming PCs found - is Sunshine running? You can type the address instead.");
        else
            setStatus(QString("Found %1 gaming PC(s)").arg(m_discovered.size()));
        // Exactly one PC and none chosen yet: just use it.
        if (m_discovered.size() == 1 && m_host.isEmpty()) {
            j->deleteLater();
            useDiscovered(0);
            return;
        }
        break;
    }
    j->deleteLater();
}

bool Controller::padEnabled() const { return m_view->gamepad()->enabled(); }
void Controller::setPadEnabled(bool on) { m_view->gamepad()->setEnabled(on); emit settingsChanged(); }
int Controller::padOpacity() const { return int(m_view->gamepad()->opacity() * 100 + 0.5); }
void Controller::setPadOpacity(int percent) { m_view->gamepad()->setOpacity(percent / 100.0); emit settingsChanged(); }

void Controller::attachStreamView(QWidget *mainWindow)
{
    m_view->attachTo(mainWindow);
}

bool Controller::busy() const
{
    return m_pendingOp >= 0 || (m_job && m_job->op() != Job::Poll);
}

void Controller::setOnline(bool on)
{
    if (on == m_online)
        return;
    m_online = on;
    emit onlineChanged();
}

void Controller::poll()
{
    if (m_job || !m_identityReady || m_host.isEmpty() || m_session->running() || m_view->isVisible())
        return;
    // The first answer after a Wake-on-LAN flips it online.
    runJob(Job::Poll);
}

void Controller::wake()
{
    if (busy() || m_mac.isEmpty())
        return;
    setStatus("Sending Wake-on-LAN to " + serverName() + "...");
    runJob(Job::Wake);
}

void Controller::editControls()
{
    addLog("opening the touch layout editor");
    m_view->editControls();
}

void Controller::editFinished()
{
    emit settingsChanged();         // opacity may have changed in the editor
    if (!m_session->running())
        m_view->hide();
}

void Controller::streamStarted()
{
    setStatus("Streaming");
    if (m_view->gamepad()->enabled())
        m_session->gamepadArrived(GamepadOverlay::supportedButtons());
}

void Controller::streamTerminated(int code)
{
    m_rumble->stop();
    m_background->stop();
    m_view->hide();
    setStatus(code == 0 ? "Stream ended" : QString("Stream ended with error %1").arg(code));
    if (code != 0) {
        QString why;
        switch (code) {
        case ML_ERROR_NO_VIDEO_TRAFFIC:
            why = "No video arrived from the PC. Check that its firewall allows UDP 47998-48000.";
            break;
        case ML_ERROR_NO_VIDEO_FRAME:
            why = "The video stream could not be decoded.";
            break;
        case ML_ERROR_UNEXPECTED_EARLY_TERMINATION:
            why = "The PC ended the stream right after it started. Check the Sunshine log on the PC.";
            break;
        default:
            why = QString("The connection to %1 was lost (error %2).").arg(m_server.hostname).arg(code);
        }
        emit errorDialog("Stream ended", why);
    }
    m_session->stop();
    QTimer::singleShot(0, this, SLOT(connectHost())); // refresh the "running" badge
}

void Controller::decoderFatal(const QString &reason)
{
    // Like Moonlight: without a decoder there is nothing to show, so end the
    // stream instead of asking the PC for key frames forever.
    addLog("video decoder failed: " + reason);
    if (!m_session->running())
        return;
    if (QSettings().value("debug/keepStreamWithoutVideo", false).toBool()) {
        addLog("debug/keepStreamWithoutVideo is set: streaming on without video");
        return;
    }
    stopStream();
    QString hint = reason.contains("-5")
        ? "The hardware decoder does not support this stream (KErrNotSupported). Try 640x360 at 30 fps. "
          "In the EKA2L1 emulator this is expected: it does not emulate the BCM2727 video chip."
        : "Try a lower resolution or frame rate.";
    emit errorDialog("Video decoder error", reason + ".\n" + hint);
}

void Controller::refreshOverlay()
{
    if (!m_session->running())
        return;
    bool toast = QDateTime::currentMSecsSinceEpoch() < m_toastUntil;
    m_view->setOverlay(toast ? m_toast + " | " + m_stats : m_stats);
}

void Controller::showStats()
{
    if (!m_session->running())
        return;
    static int lastIn = 0;
    int in = m_decoder->framesIn();
    QString s = QString("%1 | %2 fps in | written %3, dropped %4 | Ctrl+Backspace exits")
                    .arg(m_status).arg(in - lastIn).arg(m_decoder->framesWritten()).arg(m_decoder->framesDropped());
    lastIn = in;
    if (m_audio->underruns())
        s += QString(" | audio underruns %1").arg(m_audio->underruns());
    m_stats = s;
    refreshOverlay();
    static int n = 0;
    if (++n % 5 == 0)
        addLog("stats: " + s);
}

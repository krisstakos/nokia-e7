#include "streamplayer.h"
#include "radiolog.h"
#ifdef Q_OS_SYMBIAN
#include "../tls/tlsreply.h"      // the phone's own TLS is too old for most servers
#endif
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTextCodec>
#include <QStringList>
#ifdef Q_OS_SYMBIAN
#include <QNetworkConfigurationManager>
#include <QNetworkSession>
#endif

namespace {
// Seconds of audio collected before playback starts, and before it restarts after
// the network fell behind (then more, as the connection has shown it is shaky).
// Everything received is queued for the decoder at once, so this is also how long
// a network drop can last without a gap in the sound.
const int KStartSeconds = 5;
const int KRebufferSeconds = 10;
const int KChunk = 4096;              // what the sink gets per write
const int KMaxRedirects = 5;
const int KMaxRetries = 4;            // before the stream ever played
const int KMaxReconnects = 40;        // once it has: about 3 minutes of trying
const int KMaxSinkErrors = 3;         // decoder failures in a row before giving up
const int KNetworkWaitMs = 45000;     // for Wi-Fi/data to come up
const int KFirstDataMs = 20000;       // a new connection's first bytes (slow servers, TLS)

bool looksLikePlaylist(const QUrl &url, const QByteArray &type)
{
    const QString path = url.path().toLower();
    return type.contains("scpls") || type.contains("mpegurl") || type.contains("x-pls")
        || path.endsWith(".pls") || path.endsWith(".m3u") || path.endsWith(".m3u8");
}

// Song titles come in UTF-8, or Latin-1/Windows-1251 from older servers.
QString decodeTitle(const QByteArray &raw)
{
    QTextCodec::ConverterState st;
    QString s = QTextCodec::codecForName("UTF-8")->toUnicode(raw.constData(), raw.size(), &st);
    if (st.invalidChars == 0)
        return s;
    QTextCodec *cp1251 = QTextCodec::codecForName("Windows-1251");
    return cp1251 ? cp1251->toUnicode(raw) : QString::fromLatin1(raw);
}
}

StreamPlayer::StreamPlayer(QObject *parent)
    : QObject(parent), m_net(new QNetworkAccessManager(this)), m_reply(0), m_sink(AudioSink::create(this)),
      m_state(Stopped), m_bitrate(0), m_volume(70), m_buffer(0), m_redirects(0), m_retries(0),
      m_playlist(false), m_metaInt(0), m_untilMeta(0), m_metaLeft(-1), m_sinkOpen(false),
      m_received(0), m_lastReceived(0), m_connectedAt(0), m_prebuffer(0), m_reconnecting(false), m_resync(false),
      m_everPlayed(false), m_sinkErrors(0), m_speaker(false), m_pageNet(0), m_session(0), m_waitingNet(false)
{
    m_netTimer.setSingleShot(true);
    m_netTimer.setInterval(KNetworkWaitMs);
    connect(&m_netTimer, SIGNAL(timeout()), this, SLOT(networkFailed()));
    m_retryTimer.setSingleShot(true);
    connect(&m_retryTimer, SIGNAL(timeout()), this, SLOT(retry()));
    m_watchdog.setInterval(8000);
    connect(&m_watchdog, SIGNAL(timeout()), this, SLOT(watchdog()));
}

StreamPlayer::~StreamPlayer()
{
    closeReply();
    delete m_sink;
}

void StreamPlayer::setVolume(int v)
{
    v = qBound(0, v, 100);
    if (v == m_volume) return;
    m_volume = v;
    m_sink->setVolume(v);
    emit volumeChanged();
}

void StreamPlayer::play(const QString &url)
{
    stop();
    m_original = url;
    m_retries = 0;
    m_everPlayed = false;
    m_sinkErrors = 0;
    m_prebuffer = 0;
    m_title.clear(); m_name.clear(); m_bitrate = 0;
    emit nowPlayingChanged(); emit infoChanged();
    m_redirects = 0;
    open(QUrl(url));
}

void StreamPlayer::stop()
{
    m_pendingUrl = QUrl();
    m_waitingNet = false;
    m_netTimer.stop();
    m_retryTimer.stop();
    m_watchdog.stop();
    closeReply();
    m_sink->close();
    m_sinkOpen = false;
    m_audio.clear();
    m_resyncBuf.clear();
    m_resync = false;
    m_reconnecting = false;
    m_buffer = 0;
    emit bufferChanged();
    setState(Stopped);
}

// True when the phone's internet connection is up. Otherwise starts it and returns
// false; networkUp() / networkFailed() follow. A stream request made while Wi-Fi is
// still connecting got cancelled by the watchdog (the log's "net error 5").
bool StreamPlayer::networkReady()
{
#ifdef Q_OS_SYMBIAN
    QNetworkSession *s = static_cast<QNetworkSession *>(m_session);
    if (s && s->state() == QNetworkSession::Connected)
        return true;
    if (!s) {
        QNetworkConfigurationManager manager;
        const QNetworkConfiguration config = manager.defaultConfiguration();
        if (!config.isValid())
            return true;                 // nothing to wait for: let the request try
        s = new QNetworkSession(config, this);
        m_session = s;
        connect(s, SIGNAL(opened()), this, SLOT(networkUp()));
        connect(s, SIGNAL(error(QNetworkSession::SessionError)), this, SLOT(networkFailed()));
        if (s->state() == QNetworkSession::Connected) {
            s->open();
            return true;
        }
    }
    if (!m_waitingNet) {
        m_waitingNet = true;
        radioLog("stream: waiting for the network");
        m_netTimer.start();
        s->open();
        if (m_state != Buffering && m_state != Playing) setState(Connecting);
        else emit stateChanged();
    }
    return false;
#else
    return true;
#endif
}

void StreamPlayer::networkUp()
{
    if (!m_waitingNet) return;
    m_waitingNet = false;
    m_netTimer.stop();
    radioLog("stream: network up");
    emit stateChanged();
    const QUrl url = m_pendingUrl;
    m_pendingUrl = QUrl();
    if (url.isValid()) open(url);
}

void StreamPlayer::networkFailed()
{
    if (!m_waitingNet) return;           // a session error while playing: onFinished handles it
    m_waitingNet = false;
    m_netTimer.stop();
    radioLog("stream: no network");
    // Start over with a new session next time.
    if (m_session) { m_session->disconnect(this); m_session->deleteLater(); m_session = 0; }
    m_pendingUrl = QUrl();
    if (m_everPlayed && m_retries < KMaxReconnects) {
        m_retries++;
        m_retryTimer.start(5000);
        setReconnecting(true);
        return;
    }
    m_sink->close();
    m_sinkOpen = false;
    m_reconnecting = false;
    setState(Error, "No internet connection");
}

void StreamPlayer::setNetworkAllowed(bool allowed)
{
    if (m_pageNet)
        m_pageNet->setNetworkAccessible(allowed ? QNetworkAccessManager::Accessible
                                                : QNetworkAccessManager::NotAccessible);
    if (allowed) return;
    radioLog("stream: network off (FM)");
    if (m_state != Stopped) stop();
    // Let go of the connection: our session, and the manager's own one.
    if (m_session) {
#ifdef Q_OS_SYMBIAN
        static_cast<QNetworkSession *>(m_session)->close();
#endif
        m_session->disconnect(this);
        m_session->deleteLater();
        m_session = 0;
    }
    m_net->deleteLater();
    m_net = new QNetworkAccessManager(this);
}

void StreamPlayer::open(const QUrl &url)
{
    closeReply();
    if (!networkReady()) { m_pendingUrl = url; return; }
    m_url = url;
    m_playlist = false;
    m_metaInt = 0; m_untilMeta = 0; m_metaLeft = -1; m_meta.clear();
    radioLog("stream: GET " + url.toString());
#ifdef Q_OS_SYMBIAN
    if (url.scheme() == "https") {
        QList<QPair<QByteArray, QByteArray> > h;
        h << qMakePair(QByteArray("Icy-MetaData"), QByteArray("1"))
          << qMakePair(QByteArray("User-Agent"), QByteArray("E7Radio/1.0 (Symbian)"));
        m_reply = new TlsReply(url, h, this);
    } else
#endif
    {
        QNetworkRequest req(url);
        req.setRawHeader("Icy-MetaData", "1");
        req.setRawHeader("User-Agent", "E7Radio/1.0 (Symbian)");
        m_reply = m_net->get(req);
    }
    connect(m_reply, SIGNAL(metaDataChanged()), this, SLOT(onMetaData()));
    connect(m_reply, SIGNAL(readyRead()), this, SLOT(onData()));
    connect(m_reply, SIGNAL(finished()), this, SLOT(onFinished()));
    if (m_state != Buffering && m_state != Playing)
        setState(Connecting);
    m_lastReceived = m_connectedAt = m_received;
    m_openedAt.start();
    m_watchdog.start();
}

void StreamPlayer::closeReply()
{
    if (!m_reply) return;
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply = 0;
}

void StreamPlayer::setState(State s, const QString &error)
{
    if (s == m_state && error == m_error) return;
    radioLog(QString("stream: state %1 %2").arg(s).arg(error));
    m_state = s;
    m_error = error;
    emit stateChanged();
}

void StreamPlayer::onMetaData()
{
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 300 && status < 400) return;          // handled in onFinished
    const QByteArray type = m_reply->rawHeader("Content-Type").toLower();
    m_playlist = looksLikePlaylist(m_url, type);
    m_metaInt = m_reply->rawHeader("icy-metaint").toInt();
    m_untilMeta = m_metaInt;
    const QByteArray name = m_reply->rawHeader("icy-name");
    if (!name.isEmpty()) m_name = decodeTitle(name).trimmed();
    m_bitrate = m_reply->rawHeader("icy-br").split(',').first().toInt();
    radioLog(QString("stream: HTTP %1 type '%2' br %3 metaint %4").arg(status).arg(QString(type)).arg(m_bitrate).arg(m_metaInt));
    emit infoChanged();
    if (!m_playlist && !type.isEmpty() && !type.contains("mpeg") && !type.contains("mp3")
        && !type.contains("octet") && !type.contains("audio/x-mp3")) {
        // AAC/Ogg would need another decoder path.
        closeReply();
        setState(Error, type.contains("aac") ? "AAC streams aren't supported yet" : "Unsupported stream format");
    }
}

void StreamPlayer::onData()
{
    if (!m_reply || m_playlist) return;          // playlists are read whole in onFinished
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 300 && status < 400) return;
    const QByteArray data = m_reply->readAll();
    if (m_received / (64 * 1024) != (m_received + data.size()) / (64 * 1024))
        radioLog(QString("stream: received %1 KB, sink open %2, waiting %3 KB of %4").arg((m_received + data.size()) / 1024)
                 .arg(m_sinkOpen).arg(m_audio.size() / 1024).arg(m_prebuffer / 1024));
    m_received += data.size();
    if (!data.isEmpty()) {
        setReconnecting(false);
        if (m_received - m_connectedAt > 64 * 1024) m_retries = 0;     // the connection is good again
    }
    const char *p = data.constData();
    int n = data.size();
    // Split audio and metadata: every m_metaInt audio bytes comes one length
    // byte (x16) and that much metadata.
    while (n > 0) {
        if (m_metaInt <= 0) { feed(p, n); break; }
        if (m_metaLeft >= 0) {
            if (m_metaLeft == 0) {          // reading the length byte
                m_metaLeft = (unsigned char)*p * 16;
                p++; n--;
                if (m_metaLeft == 0) { m_metaLeft = -1; m_untilMeta = m_metaInt; }
                continue;
            }
            const int take = qMin(n, m_metaLeft);
            m_meta.append(p, take);
            p += take; n -= take; m_metaLeft -= take;
            if (m_metaLeft == 0) {
                handleMeta(m_meta);
                m_meta.clear();
                m_metaLeft = -1;
                m_untilMeta = m_metaInt;
            }
            continue;
        }
        const int take = qMin(n, m_untilMeta);
        feed(p, take);
        p += take; n -= take; m_untilMeta -= take;
        if (m_untilMeta == 0) m_metaLeft = 0;
    }
}

void StreamPlayer::handleMeta(const QByteArray &meta)
{
    // StreamTitle='Artist - Song';StreamUrl='';
    const int i = meta.indexOf("StreamTitle='");
    if (i < 0) return;
    const int start = i + 13;
    int end = meta.indexOf("';", start);
    if (end < 0) end = meta.lastIndexOf('\'');
    if (end < start) return;
    const QString t = decodeTitle(meta.mid(start, end - start)).trimmed();
    if (t != m_title) { m_title = t; emit nowPlayingChanged(); }
}

void StreamPlayer::feed(const char *data, int len)
{
    if (m_resync && len > 0) {
        // A new connection starts wherever the server is: skip to the first whole
        // MP3 frame so the decoder doesn't get a torn one.
        m_resyncBuf.append(data, len);
        int rate, channels, offset;
        if (!frameInfo(m_resyncBuf, &rate, &channels, &offset)) {
            if (m_resyncBuf.size() > 16 * 1024) m_resyncBuf.clear();
            return;
        }
        m_resync = false;
        m_audio.append(m_resyncBuf.constData() + offset, m_resyncBuf.size() - offset);
        m_resyncBuf.clear();
    } else {
        m_audio.append(data, len);
    }
    if (!m_sinkOpen) {
        if (m_prebuffer <= 0) {
            const int kbps = m_bitrate > 0 ? m_bitrate : 128;
            m_prebuffer = qBound(32 * 1024, kbps * 125 * (m_everPlayed ? KRebufferSeconds : KStartSeconds), 320 * 1024);
        }
        m_buffer = qMin(100, m_audio.size() * 100 / m_prebuffer);
        emit bufferChanged();
        if (m_state == Connecting) setState(Buffering);
        if (m_audio.size() >= m_prebuffer) startSink();
        return;
    }
    while (m_audio.size() >= KChunk) {
        m_sink->write(m_audio.left(KChunk));
        m_audio.remove(0, KChunk);
    }
}

void StreamPlayer::startSink()
{
    int rate = 44100, channels = 2, offset = 0;
    const bool found = frameInfo(m_audio, &rate, &channels, &offset);
    radioLog(QString("stream: startSink %1 KB, frame %2 at %3, %4 Hz %5 ch").arg(m_audio.size() / 1024).arg(found).arg(offset).arg(rate).arg(channels));
    if (!found) {
        setState(Error, "Not an MP3 stream");
        closeReply();
        return;
    }
    m_audio.remove(0, offset);          // start on a frame boundary
    if (!m_sink->open(rate, channels)) {
        setState(Error, "The audio device is busy");
        closeReply();
        return;
    }
    m_sink->setVolume(m_volume);
    m_sink->setSpeaker(m_speaker);
    m_sinkOpen = true;
    m_everPlayed = true;
    m_prebuffer = 0;
    m_playingFor.start();
    m_buffer = 100;
    emit bufferChanged();
    setState(Playing);
    feed(0, 0);
}

// Find the first plausible MPEG audio frame header (two in a row) and read
// its sample rate and channel mode.
bool StreamPlayer::frameInfo(const QByteArray &d, int *rate, int *channels, int *offset)
{
    static const int rates[4][3] = { {11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000} };
    static const int br1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int br2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    const unsigned char *b = reinterpret_cast<const unsigned char *>(d.constData());
    for (int i = 0; i + 4 < d.size(); i++) {
        if (b[i] != 0xFF || (b[i + 1] & 0xE0) != 0xE0) continue;
        const int ver = (b[i + 1] >> 3) & 3, layer = (b[i + 1] >> 1) & 3;
        const int bri = b[i + 2] >> 4, sri = (b[i + 2] >> 2) & 3, pad = (b[i + 2] >> 1) & 1;
        if (ver == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3) continue;   // Layer III only
        const int sr = rates[ver][sri];
        const int kbps = ver == 3 ? br1[bri] : br2[bri];
        const int len = (ver == 3 ? 144 : 72) * kbps * 1000 / sr + pad;
        if (i + len + 1 < d.size() && !(b[i + len] == 0xFF && (b[i + len + 1] & 0xE0) == 0xE0)) continue;
        *rate = sr;
        *channels = ((b[i + 3] >> 6) == 3) ? 1 : 2;
        *offset = i;
        return true;
    }
    return false;
}

void StreamPlayer::onFinished()
{
    QNetworkReply *r = m_reply;
    if (!r) return;
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 300 && status < 400) {
        const QUrl to = r->url().resolved(r->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
        if (++m_redirects > KMaxRedirects || !to.isValid()) { closeReply(); setState(Error, "Too many redirects"); return; }
        open(to);
        return;
    }
    if (m_playlist && r->error() == QNetworkReply::NoError) {
        // .pls: FileN=http://...   .m3u: one URL per line
        const QStringList lines = QString::fromUtf8(r->readAll()).split('\n');
        QString next;
        foreach (QString line, lines) {
            line = line.trimmed();
            if (line.startsWith("File", Qt::CaseInsensitive) && line.contains('=')) line = line.section('=', 1);
            if (line.startsWith("http")) { next = line; break; }
        }
        closeReply();
        if (next.isEmpty()) { setState(Error, "Empty playlist"); return; }
        const QUrl u(next);
        if (++m_redirects > KMaxRedirects) { setState(Error, "Too many redirects"); return; }
        open(u);
        return;
    }
    // The stream ended or dropped: reconnect a few times (servers restart,
    // phones change cells).
    radioLog(QString("stream: finished, net error %1 status %2").arg(int(r->error())).arg(status));
    const QString why = r->error() == QNetworkReply::NoError ? QString("Stream ended")
                      : status ? QString("HTTP %1").arg(status) : QString("No connection");
    closeReply();
    if (m_state == Error) return;
    // Once the stream has played, keep trying for a few minutes (tunnels, cell
    // changes, Wi-Fi to mobile); the buffer covers the first seconds.
    const int limit = m_everPlayed ? KMaxReconnects : KMaxRetries;
    if (m_retries < limit && (m_everPlayed || m_sinkOpen || status == 0)) {
        m_retries++;
        m_retryTimer.start(m_retries == 1 ? 300 : qMin(1000 * m_retries, 5000));
        if (m_everPlayed) setReconnecting(true);
    } else {
        m_sink->close();
        m_sinkOpen = false;
        m_reconnecting = false;
        setState(Error, m_everPlayed ? QString("Lost the connection") : why);
    }
}

void StreamPlayer::setReconnecting(bool on)
{
    if (on == m_reconnecting) return;
    m_reconnecting = on;
    emit stateChanged();
}

void StreamPlayer::retry()
{
    m_redirects = 0;
    m_resync = m_everPlayed;           // continue mid-stream: realign on a frame
    m_resyncBuf.clear();
    open(QUrl(m_original));
}

void StreamPlayer::watchdog()
{
    // No data for 15 s: treat as a dropped connection.
    // A new connection gets longer for its first bytes (DNS, TLS, slow servers).
    if (m_received == m_connectedAt && m_openedAt.isValid() && m_openedAt.elapsed() < KFirstDataMs)
        return;
    if (m_received == m_lastReceived && m_reply) {
        m_reply->abort();
        return;
    }
    m_lastReceived = m_received;
}

void StreamPlayer::sinkStarved()
{
    radioLog("stream: decoder starved");
    // Network slower than playback: rebuffer (longer this time) before reopening
    // the decoder.
    rebuffer();
}

// Called from the sink's own callbacks, so the sink isn't closed here: open()
// replaces it when enough audio has arrived.
void StreamPlayer::rebuffer()
{
    m_sinkOpen = false;
    m_prebuffer = 0;
    m_buffer = 0;
    emit bufferChanged();
    if (m_state != Stopped && m_state != Error) setState(Buffering);
}

void StreamPlayer::sinkError(int code)
{
    // The decoder gives up on gaps and torn frames after a dropout (-5 and the
    // like). Restart it from a frame boundary instead of stopping; only a stream
    // that fails over and over is reported.
    radioLog(QString("stream: sink error %1 (#%2)").arg(code).arg(m_sinkErrors + 1));
    if (m_playingFor.isValid() && m_playingFor.elapsed() > 30000) m_sinkErrors = 0;
    if (m_state == Stopped || m_state == Error) return;
    if (++m_sinkErrors <= KMaxSinkErrors) {
        rebuffer();
        return;
    }
    m_sinkOpen = false;
    closeReply();
    setState(Error, m_everPlayed ? "The stream keeps breaking up" : "The phone can't play this stream");
}

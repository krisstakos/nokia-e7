#include "hlsclient.h"
#include "aes128.h"
#include "log.h"
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTimer>
#include <QRegExp>
#include <QStringList>

static const int kMaxLiveQueue = 6;     // segments waiting to be fetched (live)

QString HlsClient::Variant::describe() const
{
    QString s;
    if (height) s += QString("%1p").arg(height);
    else if (!name.isEmpty()) s += name;
    else s += "?p";
    if (bandwidth) s += QString("  %1 kbps").arg(bandwidth / 1000);
    if (!codecs.isEmpty()) s += "  " + codecs;
    return s;
}

HlsClient::HlsClient(QObject *parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)), m_reload(new QTimer(this)),
      m_nextSeq(-1), m_lastQueued(-1), m_targetDuration(10), m_endList(false), m_loading(false),
      m_downloading(false), m_credit(false), m_running(false), m_pendingDisc(false),
      m_retries(0), m_kbps(0), m_segmentsDone(0), m_generation(0)
{
    m_reload->setSingleShot(true);
    connect(m_reload, SIGNAL(timeout()), this, SLOT(reloadPlaylist()));
}

QNetworkReply *HlsClient::get(const QUrl &url, Kind kind, int redirects)
{
    QNetworkRequest req(url);
    if (!m_userAgent.isEmpty()) req.setRawHeader("User-Agent", m_userAgent);
    QNetworkReply *r = m_nam->get(req);
    r->setProperty("kind", (int)kind);
    r->setProperty("gen", m_generation);
    r->setProperty("redirects", redirects);
    connect(r, SIGNAL(finished()), this, SLOT(onReply()));
    return r;
}

void HlsClient::loadMaster(const QUrl &url)
{
    stop();
    m_variants.clear();
    Log::msg("HLS: loading " + url.toString());
    get(url, Master);
}

void HlsClient::startMedia(const QUrl &url)
{
    stop();
    m_running = true;
    m_mediaUrl = url;
    m_nextSeq = m_lastQueued = -1;
    m_endList = false;
    m_segmentsDone = 0;
    m_credit = true;
    Log::msg("HLS: media playlist " + url.toString());
    reloadPlaylist();
}

void HlsClient::stop()
{
    ++m_generation;                         // replies still in flight are ignored
    m_running = m_loading = m_downloading = m_credit = m_pendingDisc = false;
    m_queue.clear();
    m_reload->stop();
    m_retries = 0;
}

void HlsClient::requestNext()
{
    if (m_downloading) return;              // asked again once this segment is in
    m_credit = true;
    pump();
}

void HlsClient::reloadPlaylist()
{
    if (!m_running || m_loading) return;
    m_loading = true;
    get(m_mediaUrl, Media);
}

void HlsClient::onReply()
{
    QNetworkReply *r = qobject_cast<QNetworkReply *>(sender());
    if (!r) return;
    r->deleteLater();
    if (r->property("gen").toInt() != m_generation) return;
    const Kind kind = (Kind)r->property("kind").toInt();

    QVariant redirect = r->attribute(QNetworkRequest::RedirectionTargetAttribute);
    if (redirect.isValid()) {
        int n = r->property("redirects").toInt();
        if (n < 5) {
            QNetworkReply *next = get(r->url().resolved(redirect.toUrl()), kind, n + 1);
            next->setProperty("tag", r->property("tag"));
            return;
        }
    }

    if (r->error() != QNetworkReply::NoError) {
        QString err = QString("%1 (HTTP %2) %3").arg(r->errorString())
                      .arg(r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
                      .arg(r->url().toString());
        switch (kind) {
        case Master:
            Log::msg("HLS: playlist failed: " + err);
            emit error("Playlist failed: " + r->errorString());
            break;
        case Media:
            m_loading = false;
            Log::msg("HLS: media playlist failed: " + err);
            if (++m_retries > 5) { emit error("Media playlist keeps failing: " + r->errorString()); break; }
            m_reload->start(2000);
            break;
        case Key:
        case Segment:
            Log::msg("HLS: segment/key failed: " + err);
            if (++m_retries <= 2) {
                QNetworkReply *again = get(r->url(), kind);
                again->setProperty("tag", r->property("tag"));
            } else {
                Log::msg(QString("HLS: skipping segment %1").arg(m_current.seq));
                m_retries = 0;
                m_downloading = false;
                m_pendingDisc = true;
                pump();
            }
            break;
        }
        return;
    }

    QByteArray data = r->readAll();
    switch (kind) {
    case Master: {
        QString text = QString::fromUtf8(data);
        if (!text.startsWith("#EXTM3U")) { emit error("Not an HLS playlist"); return; }
        if (text.contains("#EXT-X-STREAM-INF")) {
            parseMaster(text, r->url());
        } else {
            Variant v;
            v.name = "single stream";
            v.url = r->url();
            m_variants.append(v);
        }
        Log::msg(QString("HLS: %1 variant(s)").arg(m_variants.size()));
        emit variantsReady();
        break;
    }
    case Media:
        m_loading = false;
        m_retries = 0;
        parseMedia(QString::fromUtf8(data), r->url());
        pump();
        break;
    case Key:
        if (data.size() < 16) { Log::msg("HLS: bad key"); emit error("Bad AES key"); return; }
        m_keys.insert(r->property("tag").toString(), data.left(16));
        get(m_current.url, Segment);
        break;
    case Segment:
        m_retries = 0;
        segmentDone(data);
        break;
    }
}

static QMap<QString, QString> attributes(const QString &line)
{
    QMap<QString, QString> m;
    QRegExp rx("([A-Z0-9-]+)=(\"[^\"]*\"|[^,]*)");
    int pos = line.indexOf(':') + 1;
    while ((pos = rx.indexIn(line, pos)) != -1) {
        QString v = rx.cap(2);
        if (v.startsWith('"')) v = v.mid(1, v.size() - 2);
        m.insert(rx.cap(1), v);
        pos += rx.matchedLength();
    }
    return m;
}

void HlsClient::parseMaster(const QString &text, const QUrl &base)
{
    QStringList lines = text.split(QRegExp("[\r\n]+"), QString::SkipEmptyParts);
    Variant pending;
    bool have = false;
    foreach (QString line, lines) {
        line = line.trimmed();
        if (line.startsWith("#EXT-X-STREAM-INF")) {
            QMap<QString, QString> a = attributes(line);
            pending = Variant();
            pending.bandwidth = a.value("BANDWIDTH").toInt();
            pending.codecs = a.value("CODECS");
            pending.name = a.value("NAME");
            QStringList res = a.value("RESOLUTION").split('x');
            if (res.size() == 2) { pending.width = res[0].toInt(); pending.height = res[1].toInt(); }
            have = true;
        } else if (!line.startsWith('#') && have) {
            pending.url = base.resolved(QUrl(line));
            m_variants.append(pending);
            have = false;
        }
    }
    // lowest bandwidth first
    for (int i = 0; i < m_variants.size(); ++i)
        for (int j = i + 1; j < m_variants.size(); ++j)
            if (m_variants[j].bandwidth < m_variants[i].bandwidth) m_variants.swap(i, j);
}

static QByteArray ivFromHex(QString hex)
{
    if (hex.startsWith("0x") || hex.startsWith("0X")) hex = hex.mid(2);
    QByteArray iv = QByteArray::fromHex(hex.toLatin1());
    while (iv.size() < 16) iv.prepend('\0');
    return iv.right(16);
}

void HlsClient::parseMedia(const QString &text, const QUrl &base)
{
    QStringList lines = text.split(QRegExp("[\r\n]+"), QString::SkipEmptyParts);
    qint64 seq = 0;
    double dur = 0;
    bool disc = false, enc = false;
    QUrl keyUrl;
    QByteArray iv;
    QList<Seg> segs;
    m_endList = false;
    foreach (QString line, lines) {
        line = line.trimmed();
        if (line.startsWith("#EXT-X-TARGETDURATION:")) m_targetDuration = qMax(1.0, line.mid(22).toDouble());
        else if (line.startsWith("#EXT-X-MEDIA-SEQUENCE:")) seq = line.mid(22).toLongLong();
        else if (line.startsWith("#EXTINF:")) dur = line.mid(8).section(',', 0, 0).toDouble();
        else if (line.startsWith("#EXT-X-DISCONTINUITY") && !line.startsWith("#EXT-X-DISCONTINUITY-SEQUENCE")) disc = true;
        else if (line.startsWith("#EXT-X-ENDLIST")) m_endList = true;
        else if (line.startsWith("#EXT-X-KEY")) {
            QMap<QString, QString> a = attributes(line);
            QString method = a.value("METHOD");
            enc = method == "AES-128";
            if (method != "NONE" && !enc) {
                Log::msg("HLS: unsupported encryption " + method);
                emit error("Unsupported encryption: " + method);
            }
            keyUrl = base.resolved(QUrl(a.value("URI")));
            iv = a.contains("IV") ? ivFromHex(a.value("IV")) : QByteArray();
        } else if (!line.startsWith('#')) {
            Seg s;
            s.seq = seq++;
            s.url = base.resolved(QUrl(line));
            s.duration = dur;
            s.disc = disc;
            s.encrypted = enc;
            s.keyUrl = keyUrl;
            s.iv = iv;
            segs.append(s);
            dur = 0;
            disc = false;
        }
    }
    if (segs.isEmpty()) {
        if (!m_endList) m_reload->start((int)(m_targetDuration * 500));
        return;
    }
    if (m_nextSeq < 0) {
        // live: start three segments from the end, like most players
        m_nextSeq = m_endList ? segs.first().seq : qMax(segs.first().seq, segs.last().seq - 2);
        m_lastQueued = m_nextSeq - 1;
        Log::msg(QString("HLS: %1, %2 segments, target %3 s, starting at #%4%5")
                 .arg(m_endList ? "VOD" : "live").arg(segs.size()).arg(m_targetDuration)
                 .arg(m_nextSeq).arg(segs.first().encrypted ? ", AES-128" : ""));
    }
    if (segs.first().seq > m_lastQueued + 1) {
        Log::msg(QString("HLS: fell out of the live window (%1 -> %2)").arg(m_lastQueued + 1).arg(segs.first().seq));
        m_lastQueued = segs.first().seq - 1;
        m_pendingDisc = true;
    }
    int added = 0;
    foreach (Seg s, segs) {
        if (s.seq <= m_lastQueued) continue;
        if (m_pendingDisc) { s.disc = true; m_pendingDisc = false; }
        m_queue.append(s);
        m_lastQueued = s.seq;
        ++added;
    }
    while (!m_endList && m_queue.size() > kMaxLiveQueue) {
        m_queue.removeFirst();
        if (!m_queue.isEmpty()) m_queue.first().disc = true;
    }
    if (!m_endList)
        m_reload->start((int)(m_targetDuration * (added ? 1000 : 500)));
}

void HlsClient::pump()
{
    if (!m_running || m_downloading || !m_credit) return;
    if (m_queue.isEmpty()) {
        if (m_endList && !m_loading) { m_running = false; emit finished(); }
        return;
    }
    m_current = m_queue.takeFirst();
    m_credit = false;
    m_downloading = true;
    m_segTimer.start();
    if (m_current.encrypted && !m_keys.contains(m_current.keyUrl.toString())) {
        QNetworkReply *r = get(m_current.keyUrl, Key);
        r->setProperty("tag", m_current.keyUrl.toString());
    } else {
        get(m_current.url, Segment);
    }
}

void HlsClient::segmentDone(const QByteArray &raw)
{
    int ms = qMax(1, m_segTimer.elapsed());
    m_kbps = (int)((qint64)raw.size() * 8 / ms);
    QByteArray data = raw;
    if (m_current.encrypted) {
        QByteArray iv = m_current.iv;
        if (iv.isEmpty()) {
            iv = QByteArray(16, 0);
            for (int i = 0; i < 8; ++i) iv[15 - i] = (char)((m_current.seq >> (8 * i)) & 0xFF);
        }
        data = aes128CbcDecrypt(raw, m_keys.value(m_current.keyUrl.toString()), iv);
        if (data.isEmpty()) Log::msg(QString("HLS: decrypt failed for #%1").arg(m_current.seq));
    }
    m_downloading = false;
    ++m_segmentsDone;
    if (!data.isEmpty())
        emit segment(data, m_current.disc, m_current.seq, m_current.duration);
    pump();
}

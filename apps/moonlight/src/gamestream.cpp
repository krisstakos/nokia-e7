// x509 signature bytes are a "private" field in mbedTLS 3.x
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "gamestream.h"
#include "httpclient.h"
#include "identity.h"

#include <QtEndian>
#include <string.h>
#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

extern "C" {
#include <Limelight.h>
}

static const int kHttpPort = 47989;

QString xmlValue(const QByteArray &xml, const char *tag)
{
    QByteArray open = QByteArray("<") + tag + ">", close = QByteArray("</") + tag + ">";
    int a = xml.indexOf(open);
    if (a < 0)
        return QString();
    a += open.size();
    int b = xml.indexOf(close, a);
    if (b < 0)
        return QString();
    QString s = QString::fromUtf8(xml.mid(a, b - a));
    s.replace("&amp;", "&").replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&apos;", "'");
    return s;
}

// <root status_code="200" status_message="...">
static bool rootOk(const QByteArray &xml, QString *error)
{
    int i = xml.indexOf("status_code=\"");
    if (i < 0)
        return true;
    int code = xml.mid(i + 13, 3).toInt();
    if (code == 200)
        return true;
    int m = xml.indexOf("status_message=\"");
    QString msg = m >= 0 ? QString::fromUtf8(xml.mid(m + 16, xml.indexOf('"', m + 16) - m - 16)) : QString();
    *error = QString("server error %1 %2").arg(code).arg(msg);
    return false;
}

static QByteArray pemToDer(const QByteArray &pem)
{
    if (pem.isEmpty())
        return QByteArray();
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    QByteArray der;
    QByteArray z = pem;
    if (mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char *>(z.constData()), size_t(z.size()) + 1) == 0)
        der = QByteArray(reinterpret_cast<const char *>(crt.raw.p), int(crt.raw.len));
    mbedtls_x509_crt_free(&crt);
    return der;
}

GameStream::GameStream(const QString &host, const Identity *id, const QByteArray &serverCertPem)
    : m_host(host), m_httpsPort(47984), m_id(id), m_serverCertDer(pemToDer(serverCertPem))
{
}

QByteArray GameStream::query(const QByteArray &extra) const
{
    QByteArray q = "uniqueid=" + m_id->uniqueId() + "&uuid=" + randomBytes(16).toHex();
    if (!extra.isEmpty())
        q += "&" + extra;
    return q;
}

bool GameStream::httpGet(const QByteArray &path, const QByteArray &extra, QByteArray *xml, QString *error, int timeoutSec)
{
    HttpResult r = HttpClient::get(m_host, kHttpPort, path + "?" + query(extra), false, m_id, timeoutSec);
    if (r.status == 0) {
        *error = r.error;
        return false;
    }
    *xml = r.body;
    if (!r.ok()) {
        *error = QString("HTTP %1").arg(r.status);
        return false;
    }
    return rootOk(r.body, error);
}

bool GameStream::httpsGet(const QByteArray &path, const QByteArray &extra, QByteArray *xml, QString *error, int timeoutSec)
{
    HttpResult r = HttpClient::get(m_host, m_httpsPort, path + "?" + query(extra), true, m_id, timeoutSec);
    m_tlsVersion = r.tlsVersion;
    if (r.status == 0) {
        *error = r.error;
        return false;
    }
    if (!m_serverCertDer.isEmpty() && r.peerCert != m_serverCertDer) {
        *error = "server certificate does not match the paired one";
        return false;
    }
    *xml = r.body;
    if (!r.ok()) {
        *error = QString("HTTPS %1").arg(r.status);
        return false;
    }
    return rootOk(r.body, error);
}

bool GameStream::serverInfo(ServerInfo *out, QString *error)
{
    QByteArray xml;
    // HTTPS answers only for paired clients; it also reports the pairing state.
    bool viaHttps = !m_serverCertDer.isEmpty() && httpsGet("/serverinfo", QByteArray(), &xml, error);
    if (!viaHttps && !httpGet("/serverinfo", QByteArray(), &xml, error))
        return false;
    out->hostname = xmlValue(xml, "hostname");
    out->appVersion = xmlValue(xml, "appversion");
    out->gfeVersion = xmlValue(xml, "GfeVersion");
    out->state = xmlValue(xml, "state");
    QString hp = xmlValue(xml, "HttpsPort");
    if (!hp.isEmpty())
        m_httpsPort = out->httpsPort = hp.toInt();
    out->currentGame = xmlValue(xml, "currentgame").toInt();
    out->codecModeSupport = xmlValue(xml, "ServerCodecModeSupport").toInt();
    out->paired = viaHttps && xmlValue(xml, "PairStatus") == "1";
    out->mac = xmlValue(xml, "mac");
    return true;
}

bool GameStream::quickStatus(ServerInfo *out, QString *error)
{
    QByteArray xml;
    if (!httpGet("/serverinfo", QByteArray(), &xml, error, 4))
        return false;
    out->hostname = xmlValue(xml, "hostname");
    out->state = xmlValue(xml, "state");
    out->currentGame = xmlValue(xml, "currentgame").toInt();
    QString mac = xmlValue(xml, "mac");
    if (!mac.isEmpty())
        out->mac = mac;
    return true;
}

namespace {
QByteArray hashBytes(const QByteArray &in, bool sha256)
{
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(sha256 ? MBEDTLS_MD_SHA256 : MBEDTLS_MD_SHA1);
    QByteArray out(mbedtls_md_get_size(md), 0);
    mbedtls_md(md, reinterpret_cast<const unsigned char *>(in.constData()), size_t(in.size()),
               reinterpret_cast<unsigned char *>(out.data()));
    return out;
}

QByteArray aesEcb(const QByteArray &key, const QByteArray &in, bool encrypt)
{
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    if (encrypt)
        mbedtls_aes_setkey_enc(&aes, reinterpret_cast<const unsigned char *>(key.constData()), 128);
    else
        mbedtls_aes_setkey_dec(&aes, reinterpret_cast<const unsigned char *>(key.constData()), 128);
    QByteArray padded = in;
    while (padded.size() % 16)
        padded.append('\0');
    QByteArray out(padded.size(), 0);
    for (int i = 0; i < padded.size(); i += 16)
        mbedtls_aes_crypt_ecb(&aes, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT,
                              reinterpret_cast<const unsigned char *>(padded.constData()) + i,
                              reinterpret_cast<unsigned char *>(out.data()) + i);
    mbedtls_aes_free(&aes);
    return out;
}
} // namespace

bool GameStream::pair(const QString &pin, QByteArray *serverCertPem, QString *error)
{
    ServerInfo si;
    if (!serverInfo(&si, error))
        return false;
    bool sha256 = si.appVersion.section('.', 0, 0).toInt() >= 7;
    int hashLen = sha256 ? 32 : 20;
    const QByteArray base = "devicename=roth&updateState=1";
    QByteArray xml;

    // 1. Exchange certificates. Blocks until the user types the PIN on the server.
    QByteArray salt = randomBytes(16);
    QByteArray aesKey = hashBytes(salt + pin.toUtf8(), sha256).left(16);
    if (!httpGet("/pair", base + "&phrase=getservercert&salt=" + salt.toHex() + "&clientcert="
                     + m_id->certPem().toHex(), &xml, error, 120))
        return false;
    if (xmlValue(xml, "paired") != "1") {
        *error = "server refused pairing (already pairing with another client?)";
        return false;
    }
    QByteArray certPem = QByteArray::fromHex(xmlValue(xml, "plaincert").toLatin1());
    mbedtls_x509_crt serverCrt;
    mbedtls_x509_crt_init(&serverCrt);
    QByteArray z = certPem;
    if (mbedtls_x509_crt_parse(&serverCrt, reinterpret_cast<const unsigned char *>(z.constData()), size_t(z.size()) + 1)) {
        *error = "cannot parse the server certificate";
        mbedtls_x509_crt_free(&serverCrt);
        return false;
    }
    QByteArray serverSig(reinterpret_cast<const char *>(serverCrt.sig.p), int(serverCrt.sig.len));
    bool ok = false;

    do {
        // 2. Our challenge.
        QByteArray challenge = randomBytes(16);
        if (!httpGet("/pair", base + "&clientchallenge=" + aesEcb(aesKey, challenge, true).toHex(), &xml, error))
            break;
        if (xmlValue(xml, "paired") != "1") {
            *error = "pairing failed at the client challenge";
            break;
        }
        QByteArray resp = aesEcb(aesKey, QByteArray::fromHex(xmlValue(xml, "challengeresponse").toLatin1()), false);
        QByteArray serverResponse = resp.left(hashLen);
        QByteArray serverChallenge = resp.mid(hashLen, 16);

        // 3. Answer the server's challenge.
        QByteArray clientSecret = randomBytes(16);
        QByteArray answer = hashBytes(serverChallenge + m_id->certSignature() + clientSecret, sha256);
        if (!httpGet("/pair", base + "&serverchallengeresp=" + aesEcb(aesKey, answer, true).toHex(), &xml, error))
            break;
        if (xmlValue(xml, "paired") != "1") {
            *error = "pairing failed at the server challenge";
            break;
        }
        QByteArray pairingSecret = QByteArray::fromHex(xmlValue(xml, "pairingsecret").toLatin1());
        QByteArray serverSecret = pairingSecret.left(16);
        QByteArray serverSecretSig = pairingSecret.mid(16);

        // The server proves it holds its key and knew the PIN.
        QByteArray h = hashBytes(serverSecret, true);
        if (mbedtls_pk_verify(&serverCrt.pk, MBEDTLS_MD_SHA256, reinterpret_cast<const unsigned char *>(h.constData()),
                              size_t(h.size()), reinterpret_cast<const unsigned char *>(serverSecretSig.constData()),
                              size_t(serverSecretSig.size())) != 0) {
            *error = "server signature check failed (MITM?)";
            break;
        }
        if (hashBytes(challenge + serverSig + serverSecret, sha256) != serverResponse) {
            *error = "wrong PIN";
            break;
        }

        // 4. Our secret, signed.
        QByteArray clientPairingSecret = clientSecret + m_id->sign(clientSecret);
        if (!httpGet("/pair", base + "&clientpairingsecret=" + clientPairingSecret.toHex(), &xml, error))
            break;
        if (xmlValue(xml, "paired") != "1") {
            *error = "server rejected our pairing secret";
            break;
        }

        // 5. Prove the pairing over TLS with our client certificate.
        m_serverCertDer = QByteArray(reinterpret_cast<const char *>(serverCrt.raw.p), int(serverCrt.raw.len));
        if (!httpsGet("/pair", base + "&phrase=pairchallenge", &xml, error))
            break;
        if (xmlValue(xml, "paired") != "1") {
            *error = "pairing challenge over TLS failed";
            break;
        }
        *serverCertPem = certPem;
        ok = true;
    } while (0);

    if (!ok) {
        QString ignored;
        httpGet("/unpair", QByteArray(), &xml, &ignored);
        m_serverCertDer.clear();
    }
    mbedtls_x509_crt_free(&serverCrt);
    return ok;
}

bool GameStream::appList(QList<AppEntry> *out, QString *error)
{
    QByteArray xml;
    if (!httpsGet("/applist", QByteArray(), &xml, error))
        return false;
    out->clear();
    int pos = 0;
    for (;;) {
        int a = xml.indexOf("<App>", pos);
        if (a < 0)
            break;
        int b = xml.indexOf("</App>", a);
        if (b < 0)
            break;
        QByteArray app = xml.mid(a, b - a);
        AppEntry e;
        e.id = xmlValue(app, "ID").toInt();
        e.title = xmlValue(app, "AppTitle");
        out->append(e);
        pos = b;
    }
    return true;
}

bool GameStream::launch(const ServerInfo &si, int appId, int width, int height, int fps,
                        LaunchInfo *out, QString *error)
{
    out->riKey = randomBytes(16);
    out->riIv = randomBytes(4) + QByteArray(12, '\0');
    int keyId = qFromBigEndian<qint32>(reinterpret_cast<const uchar *>(out->riIv.constData()));
    bool resume = si.currentGame != 0 && si.currentGame == appId;
    QByteArray q = "appid=" + QByteArray::number(appId)
                   + "&mode=" + QByteArray::number(width) + "x" + QByteArray::number(height) + "x" + QByteArray::number(fps)
                   + "&additionalStates=1&sops=0&rikey=" + out->riKey.toHex()
                   + "&rikeyid=" + QByteArray::number(keyId)
                   + "&localAudioPlayMode=0&surroundAudioInfo=196610&remoteControllersBitmap=0&gcmap=0"
                   + LiGetLaunchUrlQueryParameters();
    QByteArray xml;
    if (!httpsGet(resume ? "/resume" : "/launch", q, &xml, error, 30))
        return false;
    out->rtspUrl = xmlValue(xml, "sessionUrl0");
    QString gs = xmlValue(xml, resume ? "resume" : "gamesession");
    if (gs == "0" || (out->rtspUrl.isEmpty() && gs.isEmpty())) {
        *error = "the server could not start the app";
        return false;
    }
    return true;
}

bool GameStream::boxArt(int appId, QByteArray *png, QString *error)
{
    HttpResult r = HttpClient::get(m_host, m_httpsPort,
                                   "/appasset?" + query("appid=" + QByteArray::number(appId) + "&AssetType=2&AssetIdx=0"),
                                   true, m_id, 15);
    if (r.status != 200) {
        *error = r.status ? QString("HTTPS %1").arg(r.status) : r.error;
        return false;
    }
    if (!m_serverCertDer.isEmpty() && r.peerCert != m_serverCertDer) {
        *error = "server certificate does not match the paired one";
        return false;
    }
    *png = r.body;
    return !png->isEmpty();
}

bool GameStream::quitApp(QString *error)
{
    QByteArray xml;
    return httpsGet("/cancel", QByteArray(), &xml, error, 30);
}

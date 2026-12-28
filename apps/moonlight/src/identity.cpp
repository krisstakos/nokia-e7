// x509 signature bytes are a "private" field in mbedTLS 3.x
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "identity.h"

#include <QDir>
#include <QFile>
#include <string.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/md.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

static QString mbedErr(const char *what, int rc)
{
    char buf[128];
    mbedtls_strerror(rc, buf, sizeof buf);
    return QString("%1: %2 (-0x%3)").arg(what).arg(buf).arg(-rc, 0, 16);
}

QByteArray randomBytes(int n)
{
    QByteArray out(n, 0);
    psa_crypto_init();
    psa_generate_random(reinterpret_cast<uint8_t *>(out.data()), n);
    return out;
}

Identity::Identity()
{
    mbedtls_x509_crt_init(&m_crt);
    mbedtls_pk_init(&m_key);
}

Identity::~Identity()
{
    mbedtls_x509_crt_free(&m_crt);
    mbedtls_pk_free(&m_key);
}

bool Identity::loadOrCreate(const QString &dir, QString *error)
{
    QDir().mkpath(dir);
    QFile c(dir + "/client.crt"), k(dir + "/client.key");
    if (c.open(QIODevice::ReadOnly) && k.open(QIODevice::ReadOnly)) {
        m_certPem = c.readAll();
        m_keyPem = k.readAll();
        if (parse(error))
            return true;
    }
    c.close();
    k.close();
    if (!generate(error))
        return false;
    if (!c.open(QIODevice::WriteOnly) || !k.open(QIODevice::WriteOnly)) {
        *error = "cannot write identity to " + dir;
        return false;
    }
    c.write(m_certPem);
    k.write(m_keyPem);
    return parse(error);
}

bool Identity::parse(QString *error)
{
    mbedtls_x509_crt_free(&m_crt);
    mbedtls_pk_free(&m_key);
    mbedtls_x509_crt_init(&m_crt);
    mbedtls_pk_init(&m_key);

    // The parsers want the trailing NUL counted in the length for PEM.
    QByteArray cert = m_certPem, key = m_keyPem;
    int rc = mbedtls_x509_crt_parse(&m_crt, reinterpret_cast<const unsigned char *>(cert.constData()),
                                    size_t(cert.size()) + 1);
    if (rc) {
        *error = mbedErr("parse client.crt", rc);
        return false;
    }
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context ent;
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, 0, 0);
    rc = mbedtls_pk_parse_key(&m_key, reinterpret_cast<const unsigned char *>(key.constData()),
                              size_t(key.size()) + 1, 0, 0, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
    if (rc) {
        *error = mbedErr("parse client.key", rc);
        return false;
    }
    return true;
}

bool Identity::generate(QString *error)
{
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context ent;
    mbedtls_pk_context key;
    mbedtls_x509write_cert crt;
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&crt);
    bool ok = false;
    int rc;
    static unsigned char buf[8192];
    const unsigned char serial[] = { 0x01 };

    if ((rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent,
                                    reinterpret_cast<const unsigned char *>("moonlight-e7"), 12))) {
        *error = mbedErr("drbg seed", rc);
        goto out;
    }
    if ((rc = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)))
        || (rc = mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &drbg, 2048, 65537))) {
        *error = mbedErr("RSA keygen", rc);
        goto out;
    }
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &key);
    if ((rc = mbedtls_x509write_crt_set_subject_name(&crt, "CN=NVIDIA GameStream Client"))
        || (rc = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=NVIDIA GameStream Client"))
        || (rc = mbedtls_x509write_crt_set_serial_raw(&crt, const_cast<unsigned char *>(serial), sizeof serial))
        || (rc = mbedtls_x509write_crt_set_validity(&crt, "20240101000000", "20440101000000"))) {
        *error = mbedErr("certificate fields", rc);
        goto out;
    }
    if ((rc = mbedtls_x509write_crt_pem(&crt, buf, sizeof buf, mbedtls_ctr_drbg_random, &drbg))) {
        *error = mbedErr("certificate write", rc);
        goto out;
    }
    m_certPem = QByteArray(reinterpret_cast<const char *>(buf));
    if ((rc = mbedtls_pk_write_key_pem(&key, buf, sizeof buf))) {
        *error = mbedErr("key write", rc);
        goto out;
    }
    m_keyPem = QByteArray(reinterpret_cast<const char *>(buf));
    ok = true;
out:
    memset(buf, 0, sizeof buf);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
    return ok;
}

QByteArray Identity::certSignature() const
{
    return QByteArray(reinterpret_cast<const char *>(m_crt.sig.p), int(m_crt.sig.len));
}

QByteArray Identity::sign(const QByteArray &data) const
{
    unsigned char hash[32];
    mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
               reinterpret_cast<const unsigned char *>(data.constData()), size_t(data.size()), hash);
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context ent;
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, 0, 0);
    unsigned char sig[MBEDTLS_PK_SIGNATURE_MAX_SIZE];
    size_t len = 0;
    int rc = mbedtls_pk_sign(key(), MBEDTLS_MD_SHA256, hash, sizeof hash, sig, sizeof sig, &len,
                             mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
    return rc ? QByteArray() : QByteArray(reinterpret_cast<const char *>(sig), int(len));
}

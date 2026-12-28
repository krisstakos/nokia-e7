// The client's pairing identity: an RSA-2048 key and a self-signed X.509
// certificate, as GameStream/Sunshine expects. Generated once (slow on the
// phone: run it off the GUI thread) and kept in the app's private folder.
#ifndef IDENTITY_H
#define IDENTITY_H

#include <QByteArray>
#include <QString>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

class Identity
{
public:
    Identity();
    ~Identity();

    // Load from dir, or generate and save. Returns false with error set.
    bool loadOrCreate(const QString &dir, QString *error);

    const QByteArray &certPem() const { return m_certPem; }  // NUL-free PEM text
    QByteArray certSignature() const;                        // raw signature bytes of our cert
    QByteArray sign(const QByteArray &data) const;           // RSA PKCS#1 v1.5, SHA-256
    QByteArray uniqueId() const { return "0123456789ABCDEF"; }

    // For the TLS client: our certificate chain and key.
    mbedtls_x509_crt *crt() const { return const_cast<mbedtls_x509_crt *>(&m_crt); }
    mbedtls_pk_context *key() const { return const_cast<mbedtls_pk_context *>(&m_key); }

private:
    bool parse(QString *error);
    bool generate(QString *error);

    QByteArray m_certPem, m_keyPem;
    mbedtls_x509_crt m_crt;
    mbedtls_pk_context m_key;
};

// Random bytes from the CSPRNG (same source mbedTLS uses).
QByteArray randomBytes(int n);

#endif

#include "mse.h"
#include "httpclient.h"
#include <QCryptographicHash>
#include <mbedtls/bignum.h>

// ---- RC4 ---------------------------------------------------------------------------------
void Rc4::init(const QByteArray &key)
{
    for (int i = 0; i < 256; ++i) m_s[i] = (unsigned char)i;
    unsigned char j = 0;
    const int n = key.size();
    for (int i = 0; i < 256; ++i) {
        j = (unsigned char)(j + m_s[i] + (unsigned char)key.at(i % n));
        unsigned char t = m_s[i]; m_s[i] = m_s[j]; m_s[j] = t;
    }
    m_i = m_j = 0;
    m_on = true;
    char drop[1024];
    crypt(drop, sizeof drop);
}

void Rc4::crypt(char *data, int len)
{
    unsigned char i = m_i, j = m_j;
    unsigned char *s = m_s;
    for (int k = 0; k < len; ++k) {
        i = (unsigned char)(i + 1);
        j = (unsigned char)(j + s[i]);
        unsigned char t = s[i]; s[i] = s[j]; s[j] = t;
        data[k] ^= char(s[(unsigned char)(s[i] + s[j])]);
    }
    m_i = i;
    m_j = j;
}

// ---- Diffie-Hellman ----------------------------------------------------------------------
namespace {
const char kPrimeHex[] =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74"
    "020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
    "4FE1356D6D51C245E485B576625E7EC6F44C42E9A63A36210000000000090563";

struct Mpi {
    mbedtls_mpi v;
    Mpi() { mbedtls_mpi_init(&v); }
    ~Mpi() { mbedtls_mpi_free(&v); }
};

QByteArray toBytes(const mbedtls_mpi &v)
{
    QByteArray b(Mse::KeyBytes, 0);
    if (mbedtls_mpi_write_binary(&v, reinterpret_cast<unsigned char *>(b.data()), size_t(b.size())) != 0) return QByteArray();
    return b;
}

// One cached "R" (Montgomery helper) per process would be faster; 2 modexps
// per connection are cheap enough even on the E7's ARM11.
bool modexp(const mbedtls_mpi &base, const QByteArray &exp, mbedtls_mpi *out)
{
    Mpi p, e;
    if (mbedtls_mpi_read_string(&p.v, 16, kPrimeHex) != 0) return false;
    if (mbedtls_mpi_read_binary(&e.v, reinterpret_cast<const unsigned char *>(exp.constData()), size_t(exp.size())) != 0) return false;
    return mbedtls_mpi_exp_mod(out, &base, &e.v, &p.v, 0) == 0;
}
}

namespace Mse {

void keyPair(QByteArray *priv, QByteArray *pub)
{
    *priv = HttpRequest::randomBytes(20);
    Mpi g, y;
    mbedtls_mpi_lset(&g.v, 2);
    if (!modexp(g.v, *priv, &y.v)) { pub->clear(); return; }
    *pub = toBytes(y.v);
}

QByteArray secret(const QByteArray &priv, const QByteArray &otherPub)
{
    if (otherPub.size() != KeyBytes) return QByteArray();
    Mpi y, s, p;
    if (mbedtls_mpi_read_binary(&y.v, reinterpret_cast<const unsigned char *>(otherPub.constData()), KeyBytes) != 0)
        return QByteArray();
    // reject 0, 1 and >= P-1 (degenerate keys)
    mbedtls_mpi_read_string(&p.v, 16, kPrimeHex);
    mbedtls_mpi_sub_int(&p.v, &p.v, 1);
    if (mbedtls_mpi_cmp_int(&y.v, 1) <= 0 || mbedtls_mpi_cmp_mpi(&y.v, &p.v) >= 0) return QByteArray();
    if (!modexp(y.v, priv, &s.v)) return QByteArray();
    return toBytes(s.v);
}

QByteArray sha1(const QByteArray &a, const QByteArray &b, const QByteArray &c)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    h.addData(a);
    h.addData(b);
    h.addData(c);
    return h.result();
}

QByteArray randomPad()
{
    QByteArray r = HttpRequest::randomBytes(2);
    int n = ((uchar(r.at(0)) << 8) | uchar(r.at(1))) % (MaxPad + 1);
    // the content is irrelevant; random keeps the stream from having a signature
    return HttpRequest::randomBytes(n);
}

QByteArray xor20(const QByteArray &a, const QByteArray &b)
{
    QByteArray r(20, 0);
    for (int i = 0; i < 20; ++i) r[i] = char(a.at(i) ^ b.at(i));
    return r;
}

} // namespace Mse

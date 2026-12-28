// Message Stream Encryption (MSE/PE), the "protocol encryption" of
// uTorrent, qBittorrent, Transmission and libtorrent:
//   768-bit Diffie-Hellman (G = 2), SHA-1 derived keys, RC4 with the first
//   1024 bytes of keystream dropped. The info-hash is the shared secret that
//   ties the stream to a torrent (SKEY).
// PeerConnection drives the handshake; this file only has the primitives.
#ifndef MSE_H
#define MSE_H

#include <QByteArray>

class Rc4
{
public:
    Rc4() : m_i(0), m_j(0), m_on(false) {}
    void init(const QByteArray &key);     // also discards 1024 bytes, as MSE requires
    void crypt(char *data, int len);
    void crypt(QByteArray &b) { if (!b.isEmpty()) crypt(b.data(), b.size()); }
    bool isOn() const { return m_on; }
    void off() { m_on = false; }
private:
    unsigned char m_s[256];
    unsigned char m_i, m_j;
    bool m_on;
};

namespace Mse {
enum { KeyBytes = 96, MaxPad = 512 };
enum { CryptoPlain = 0x01, CryptoRc4 = 0x02 };

// A fresh DH key pair: private 160 bits, public Y = 2^X mod P (96 bytes, big-endian).
void keyPair(QByteArray *priv, QByteArray *pub);
// S = Y^X mod P, 96 bytes big-endian (empty if the other side's key is invalid).
QByteArray secret(const QByteArray &priv, const QByteArray &otherPub);
QByteArray sha1(const QByteArray &a, const QByteArray &b = QByteArray(), const QByteArray &c = QByteArray());
QByteArray randomPad();                 // 0..MaxPad random bytes
QByteArray xor20(const QByteArray &a, const QByteArray &b);
}

#endif

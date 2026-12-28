#ifndef AES128_H
#define AES128_H

#include <QByteArray>

// AES-128-CBC decryption for HLS "#EXT-X-KEY:METHOD=AES-128" segments.
// Returns an empty array if the input isn't a whole number of blocks or the
// PKCS#7 padding is bad.
QByteArray aes128CbcDecrypt(const QByteArray &data, const QByteArray &key16, const QByteArray &iv16);

#endif

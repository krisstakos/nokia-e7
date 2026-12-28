// Bencoding (BEP 3) on top of QVariant:
//   integer -> qlonglong, byte string -> QByteArray,
//   list -> QVariantList, dictionary -> QVariantMap (keys as Latin-1 QString,
//   so byte order == QString order and encoding round-trips exactly).
#ifndef BENCODE_H
#define BENCODE_H

#include <QByteArray>
#include <QVariant>
#include <QString>

namespace Bencode {

// Decodes `data`. If `infoStart`/`infoEnd` are given and the top level is a
// dictionary with an "info" key, they receive the byte span of its value
// (needed for the info-hash, which is over the exact original bytes).
// `consumed` (optional) receives how many bytes the value took; trailing
// data is an error unless `consumed` is given (ut_metadata appends a piece).
bool decode(const QByteArray &data, QVariant *out, QString *error = 0,
            int *infoStart = 0, int *infoEnd = 0, int *consumed = 0);

QByteArray encode(const QVariant &v);

// Helpers for reading decoded dictionaries.
inline QByteArray bytes(const QVariantMap &m, const char *key) { return m.value(QLatin1String(key)).toByteArray(); }
inline qlonglong integer(const QVariantMap &m, const char *key, qlonglong def = 0)
{
    QVariant v = m.value(QLatin1String(key));
    return v.type() == QVariant::LongLong ? v.toLongLong() : def;
}
inline QVariantMap dict(const QVariantMap &m, const char *key) { return m.value(QLatin1String(key)).toMap(); }
inline QVariantList list(const QVariantMap &m, const char *key) { return m.value(QLatin1String(key)).toList(); }

}

#endif

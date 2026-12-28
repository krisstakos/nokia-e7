#ifndef LS_JSON_H
#define LS_JSON_H

#include <QVariant>
#include <QByteArray>

// Minimal JSON for Qt 4.7 (which has none): objects -> QVariantMap, arrays ->
// QVariantList, integers -> qlonglong, other numbers -> double, null -> QVariant().
namespace Json {
QVariant parse(const QByteArray &text, bool *ok = 0);
QByteArray stringify(const QVariant &v);
}

#endif

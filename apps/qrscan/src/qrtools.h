#ifndef QRSCAN_QRTOOLS_H
#define QRSCAN_QRTOOLS_H

#include <QObject>
#include <QVariant>
#include <QStringList>

class CHWRMVibra;

// "qr" in QML: what's in a scanned text, and what to do with it.
class QrTools : public QObject
{
    Q_OBJECT
public:
    explicit QrTools(QObject *parent = 0);
    ~QrTools();

    // [{url, label}] for every link in the text: http(s), www., mailto:, tel:, sms:
    Q_INVOKABLE QVariantList links(const QString &text) const;
    // "Link", "Wi-Fi", "Contact", "Email", "Phone", "Event", "Location" or "Text"
    Q_INVOKABLE QString kind(const QString &text) const;
    // WIFI:S:<ssid>;T:<type>;P:<password>;; -> {ssid, type, password}; empty if not one
    Q_INVOKABLE QVariantMap wifi(const QString &text) const;

    Q_INVOKABLE bool open(const QString &url);
    Q_INVOKABLE void copy(const QString &text);
    Q_INVOKABLE void buzz();

    // Newest first: [{text, kind, when}]
    Q_INVOKABLE QVariantList history() const;
    Q_INVOKABLE void remember(const QString &text);
    Q_INVOKABLE void forget(int index);
    Q_INVOKABLE void clearHistory();

private:
    CHWRMVibra *m_vibra;
};

#endif

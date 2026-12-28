#ifndef HISTORY_H
#define HISTORY_H

#include <QObject>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QDateTime>

class HttpRequest;

// Daily closing prices for the charts. Sina's endpoint (plain HTTP, gzip) returns
// the whole history since listing, ~1 MB of JSON, which is far too much for
// QtScript on the phone, so it is parsed here, trimmed to 10 years and cached on
// disk for the day. Requests are queued and run one at a time.
class History : public QObject
{
    Q_OBJECT
    // Bumped whenever any series arrives, so QML bindings can re-read.
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
public:
    explicit History(const QString &cacheDir, QObject *parent = 0);
    int revision() const { return m_revision; }

    // Fetch (or load from cache) a symbol's series. Sina symbols: "AAPL", ".INX".
    Q_INVOKABLE void request(const QString &symbol, bool force = false, bool global = false);
    Q_INVOKABLE bool has(const QString &symbol) const { return m_series.contains(symbol); }
    Q_INVOKABLE bool failed(const QString &symbol) const { return m_failed.contains(symbol); }
    // The last `days` trading days (0 = all, ~10 years), at most `maxPoints`
    // points (evenly thinned, always keeping the last).
    Q_INVOKABLE QVariantList closes(const QString &symbol, int days, int maxPoints = 240) const;
    Q_INVOKABLE QStringList dates(const QString &symbol, int days, int maxPoints = 240) const;
    // Trading days since 1 January of the last bar's year (for YTD).
    Q_INVOKABLE int daysThisYear(const QString &symbol) const;
    Q_INVOKABLE QString lastDate(const QString &symbol) const;

signals:
    void revisionChanged();
    void loaded(const QString &symbol);

private slots:
    void finished(HttpRequest *request);
    void globalFinished(HttpRequest *request);

private:
    struct Series { QStringList dates; QList<qreal> closes; };
    void next();
    void complete(const Series &series);
    bool loadCache(const QString &symbol);
    void saveCache(const QString &symbol, const Series &s);
    static bool parse(const QByteArray &data, Series *out);
    QList<int> pick(int count, int days, int maxPoints) const;

    QString m_dir;
    QString m_current;
    QStringList m_queue;
    QSet<QString> m_globalSymbols;
    QHash<QString, Series> m_series;
    QHash<QString, QDateTime> m_fetched;
    QHash<QString, bool> m_failed;
    int m_revision;
};

#endif

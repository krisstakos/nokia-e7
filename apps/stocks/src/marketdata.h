#ifndef MARKETDATA_H
#define MARKETDATA_H

#include <QObject>
#include <QStringList>
#include <QVariantMap>

class HttpRequest;

class MarketTextRequest : public QObject
{
    Q_OBJECT

public:
    MarketTextRequest(const QString &url, QObject *parent);

signals:
    void completed(const QString &text, const QString &error);

private slots:
    void finished(HttpRequest *request);
};

class MarketData : public QObject
{
    Q_OBJECT

public:
    explicit MarketData(QObject *parent = 0);
    Q_INVOKABLE void requestQuotes(const QStringList &symbols);
    Q_INVOKABLE QObject *requestText(const QString &url);

    static void getChart(HttpRequest *request, const QString &symbol, const char *range, int timeoutMs);
    static QVariantMap chartResult(const QByteArray &body);

signals:
    void quotesReady(const QVariantMap &freshQuotes, const QString &failure);

private slots:
    void quoteFinished(HttpRequest *request);

private:
    void nextQuote();

    QStringList m_queue;
    QString m_symbol;
    QVariantMap m_quotes;
    QString m_error;
};

#endif

#include "marketdata.h"
#include "httpclient.h"
#include <QDateTime>
#include <QFile>
#include <QScriptEngine>
#include <QTextCodec>
#include <QUrl>

MarketTextRequest::MarketTextRequest(const QString &url, QObject *parent)
    : QObject(parent)
{
    HttpRequest *request = new HttpRequest(this);
    request->setUserAgent("Mozilla/5.0");
    connect(request, SIGNAL(finished(HttpRequest*)), this, SLOT(finished(HttpRequest*)));
    request->get(url.toLatin1(), 10000);
}

void MarketTextRequest::finished(HttpRequest *request)
{
    if (request->status() == 200) {
        QTextCodec *codec = QTextCodec::codecForName("GB18030");
        const QByteArray body = request->body();
        emit completed(codec ? codec->toUnicode(body) : QString::fromUtf8(body), QString());
    } else {
        const QString error = request->error();
        emit completed(QString(), error.isEmpty() ? QString("HTTP %1").arg(request->status()) : error);
    }
    deleteLater();
}

MarketData::MarketData(QObject *parent) : QObject(parent)
{
    QFile ca(":/market-ca.pem");
    if (ca.open(QIODevice::ReadOnly))
        HttpRequest::setCaBundle(ca.readAll());
}

QObject *MarketData::requestText(const QString &url)
{
    return new MarketTextRequest(url, this);
}

void MarketData::getChart(HttpRequest *request, const QString &symbol, const char *range, int timeoutMs)
{
    request->setUserAgent("Mozilla/5.0");
    request->get("https://query1.finance.yahoo.com/v8/finance/chart/" +
                 QUrl::toPercentEncoding(symbol) + "?interval=1d&range=" + range, timeoutMs);
}

QVariantMap MarketData::chartResult(const QByteArray &body)
{
    QScriptEngine engine;
    QScriptValue json = engine.globalObject().property("JSON");
    QScriptValue parse = json.property("parse");
    QScriptValue result = parse.call(json, QScriptValueList() << QScriptValue(QString::fromUtf8(body)));
    if (engine.hasUncaughtException())
        return QVariantMap();

    return result.property("chart").property("result").property(0).toVariant().toMap();
}

void MarketData::requestQuotes(const QStringList &symbols)
{
    if (!m_symbol.isEmpty())
        return;
    m_queue = symbols;
    m_quotes.clear();
    m_error.clear();
    nextQuote();
}

void MarketData::nextQuote()
{
    if (m_queue.isEmpty()) {
        m_symbol.clear();
        emit quotesReady(m_quotes, m_error);
        return;
    }

    m_symbol = m_queue.takeFirst();
    HttpRequest *request = new HttpRequest(this);
    connect(request, SIGNAL(finished(HttpRequest*)), this, SLOT(quoteFinished(HttpRequest*)));
    getChart(request, m_symbol, "1d", 10000);
}

void MarketData::quoteFinished(HttpRequest *request)
{
    const QVariantMap chart = request->status() == 200 ? chartResult(request->body()) : QVariantMap();
    const QVariantMap meta = chart.value("meta").toMap();
    const double price = meta.value("regularMarketPrice").toDouble();
    if (price > 0) {
        QVariantMap quote;
        quote["symbol"] = m_symbol;
        quote["price"] = price;
        quote["currency"] = meta.value("currency");
        const double previous = meta.value("previousClose", meta.value("chartPreviousClose")).toDouble();
        if (previous > 0) {
            quote["prevClose"] = previous;
            quote["change"] = price - previous;
            quote["changePct"] = (price - previous) / previous * 100;
        }
        quote["high"] = meta.value("regularMarketDayHigh");
        quote["low"] = meta.value("regularMarketDayLow");
        quote["volume"] = meta.value("regularMarketVolume");
        quote["high52"] = meta.value("fiftyTwoWeekHigh");
        quote["low52"] = meta.value("fiftyTwoWeekLow");
        const uint seconds = meta.value("regularMarketTime").toUInt();
        if (seconds) {
            const QDateTime exchangeTime = QDateTime::fromTime_t(seconds).toUTC()
                .addSecs(meta.value("gmtoffset").toInt());
            quote["date"] = exchangeTime.date().toString(Qt::ISODate);
            quote["time"] = exchangeTime.toString("yyyy-MM-dd hh:mm:ss");
        }
        const QVariantList bars = chart.value("indicators").toMap().value("quote").toList();
        if (!bars.isEmpty()) {
            const QVariantList open = bars.first().toMap().value("open").toList();
            if (!open.isEmpty())
                quote["open"] = open.last();
        }
        m_quotes.insert(m_symbol, quote);
    } else if (m_error.isEmpty()) {
        const QString detail = request->error();
        m_error = detail.isEmpty() ? QString("No quote for %1").arg(m_symbol) : detail;
    }
    request->deleteLater();
    nextQuote();
}

#include "history.h"
#include "httpclient.h"
#include "marketdata.h"
#include <QFile>
#include <QDir>
#include <QTextStream>
#include <QUrl>

static const int KMaxBars = 2600;          // ~10 years of trading days
static const int KCacheHours = 6;

History::History(const QString &cacheDir, QObject *parent)
    : QObject(parent), m_dir(cacheDir), m_revision(0)
{
    QDir().mkpath(m_dir);
}

void History::request(const QString &symbol, bool force, bool global)
{
    if (symbol.isEmpty())
        return;
    if (global)
        m_globalSymbols.insert(symbol);
    if (!force && m_series.contains(symbol)
        && m_fetched.value(symbol).secsTo(QDateTime::currentDateTime()) < KCacheHours * 3600)
        return;
    if (!force && !m_series.contains(symbol) && loadCache(symbol)) {
        ++m_revision;
        emit revisionChanged();
        emit loaded(symbol);
        if (m_fetched.value(symbol).secsTo(QDateTime::currentDateTime()) < KCacheHours * 3600)
            return;   // fresh enough; otherwise show the cache and refresh behind it
    }
    if (m_current == symbol || m_queue.contains(symbol))
        return;
    m_queue.append(symbol);
    if (m_current.isEmpty())
        next();
}

void History::next()
{
    if (!m_current.isEmpty() || m_queue.isEmpty())
        return;
    m_current = m_queue.takeFirst();
    HttpRequest *request = new HttpRequest(this);
    if (m_globalSymbols.contains(m_current)) {
        connect(request, SIGNAL(finished(HttpRequest*)), this, SLOT(globalFinished(HttpRequest*)));
        MarketData::getChart(request, m_current, "10y", 12000);
        return;
    }
    connect(request, SIGNAL(finished(HttpRequest*)), this, SLOT(finished(HttpRequest*)));
    request->setUserAgent("Mozilla/5.0");
    request->get("http://stock.finance.sina.com.cn/usstock/api/jsonp.php/var%20x=/US_MinKService.getDailyK?symbol=" +
                 QUrl::toPercentEncoding(m_current), 12000, "Referer: http://finance.sina.com.cn/\r\n");
}

void History::finished(HttpRequest *request)
{
    Series s;
    if (request->status() == 200)
        parse(request->body(), &s);
    request->deleteLater();
    complete(s);
}

void History::globalFinished(HttpRequest *request)
{
    Series series;
    if (request->status() == 200) {
        const QVariantMap chart = MarketData::chartResult(request->body());
        const QVariantList times = chart.value("timestamp").toList();
        const QVariantList bars = chart.value("indicators").toMap().value("quote").toList();
        const QVariantList closes = bars.isEmpty() ? QVariantList() : bars.first().toMap().value("close").toList();
        const int count = qMin(times.size(), closes.size());
        const int limit = m_current.endsWith("-USD") ? 3654 : KMaxBars;
        for (int i = qMax(0, count - limit); i < count; ++i) {
            const uint seconds = times.at(i).toUInt();
            const double close = closes.at(i).toDouble();
            if (!seconds || close <= 0)
                continue;
            series.dates.append(QDateTime::fromTime_t(seconds).toUTC().date().toString(Qt::ISODate));
            series.closes.append(close);
        }
    }
    request->deleteLater();
    complete(series);
}

void History::complete(const Series &series)
{
    const QString sym = m_current;
    m_current.clear();
    if (!series.closes.isEmpty()) {
        m_series.insert(sym, series);
        m_fetched.insert(sym, QDateTime::currentDateTime());
        m_failed.remove(sym);
        saveCache(sym, series);
    } else if (!m_series.contains(sym)) {
        m_failed.insert(sym, true);
    }
    ++m_revision;
    emit revisionChanged();
    emit loaded(sym);
    next();
}

// [{"d":"2026-11-06","o":"..","h":"..","l":"..","c":"342.37","v":"..","a":".."}, ...]
bool History::parse(const QByteArray &data, Series *out)
{
    // Find where the last KMaxBars records start without scanning all of it twice.
    QList<int> starts;
    int pos = 0;
    while ((pos = data.indexOf("{\"d\":\"", pos)) >= 0) {
        starts.append(pos);
        pos += 6;
    }
    if (starts.isEmpty())
        return false;
    for (int i = qMax(0, starts.size() - KMaxBars); i < starts.size(); ++i) {
        const int p = starts.at(i);
        const int c = data.indexOf("\"c\":\"", p);
        if (c < 0) continue;
        const int ce = data.indexOf('"', c + 5);
        bool ok = false;
        const qreal close = data.mid(c + 5, ce - c - 5).toDouble(&ok);
        if (!ok || close <= 0) continue;
        out->dates.append(QString::fromLatin1(data.mid(p + 6, 10)));
        out->closes.append(close);
    }
    return !out->closes.isEmpty();
}

static QString cacheName(const QString &dir, const QString &symbol)
{
    QString s = symbol;
    s.replace('.', '_');
    return dir + "/" + s + ".hist";
}

bool History::loadCache(const QString &symbol)
{
    QFile f(cacheName(m_dir, symbol));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QTextStream in(&f);
    const QDateTime fetched = QDateTime::fromString(in.readLine(), Qt::ISODate);
    Series s;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        const int sp = line.indexOf(' ');
        if (sp < 0) continue;
        s.dates.append(line.left(sp));
        s.closes.append(line.mid(sp + 1).toDouble());
    }
    if (s.closes.isEmpty())
        return false;
    m_series.insert(symbol, s);
    m_fetched.insert(symbol, fetched);
    return true;
}

void History::saveCache(const QString &symbol, const Series &s)
{
    QFile f(cacheName(m_dir, symbol));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return;
    QTextStream out(&f);
    out << QDateTime::currentDateTime().toString(Qt::ISODate) << '\n';
    for (int i = 0; i < s.closes.size(); ++i)
        out << s.dates.at(i) << ' ' << QString::number(s.closes.at(i), 'f', 4) << '\n';
}

QList<int> History::pick(int count, int days, int maxPoints) const
{
    QList<int> idx;
    const int n = (days <= 0 || days > count) ? count : days;
    const int first = count - n;
    if (n <= 0)
        return idx;
    if (maxPoints < 2 || n <= maxPoints) {
        for (int i = first; i < count; ++i) idx.append(i);
        return idx;
    }
    for (int k = 0; k < maxPoints; ++k)
        idx.append(first + int(qreal(k) * (n - 1) / (maxPoints - 1) + 0.5));
    return idx;
}

QVariantList History::closes(const QString &symbol, int days, int maxPoints) const
{
    QVariantList out;
    if (!m_series.contains(symbol))
        return out;
    const Series &s = m_series[symbol];
    foreach (int i, pick(s.closes.size(), days, maxPoints))
        out.append(s.closes.at(i));
    return out;
}

QStringList History::dates(const QString &symbol, int days, int maxPoints) const
{
    QStringList out;
    if (!m_series.contains(symbol))
        return out;
    const Series &s = m_series[symbol];
    foreach (int i, pick(s.dates.size(), days, maxPoints))
        out.append(s.dates.at(i));
    return out;
}

int History::daysThisYear(const QString &symbol) const
{
    if (!m_series.contains(symbol))
        return 0;
    const Series &s = m_series[symbol];
    const QString year = s.dates.last().left(4);
    int n = 0;
    for (int i = s.dates.size() - 1; i >= 0 && s.dates.at(i).startsWith(year); --i)
        ++n;
    return n + 1;   // + the last close of the previous year, the YTD baseline
}

QString History::lastDate(const QString &symbol) const
{
    return m_series.contains(symbol) ? m_series[symbol].dates.last() : QString();
}

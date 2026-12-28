#include "qrtools.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QRegExp>
#include <QSettings>
#include <QUrl>

#ifdef Q_OS_SYMBIAN
#include <hwrmvibra.h>
#endif

static const int HistoryMax = 50;

QrTools::QrTools(QObject *parent) : QObject(parent), m_vibra(0) {}

QrTools::~QrTools()
{
#ifdef Q_OS_SYMBIAN
    delete m_vibra;
#endif
}

QVariantList QrTools::links(const QString &text) const
{
    QVariantList out;
    QStringList seen;
    // A whole-text URL with an unusual scheme (geo:, market:, ...) counts too.
    QRegExp rx("((?:https?|ftp)://[^\\s<>\"]+|www\\.[^\\s<>\"]+\\.[^\\s<>\"]+|mailto:[^\\s<>\"]+"
               "|tel:[+0-9()\\- ]*[0-9]|sms(?:to)?:[+0-9]+[^\\s]*)",
               Qt::CaseInsensitive);
    int pos = 0;
    while ((pos = rx.indexIn(text, pos)) >= 0) {
        QString url = rx.cap(1);
        pos += rx.matchedLength();
        // Sentence punctuation after a link isn't part of it.
        while (!url.isEmpty() && QString(".,;:!?)]}'").contains(url.at(url.size() - 1))
               && !(url.endsWith(")") && url.contains("(")))
            url.chop(1);
        if (url.isEmpty()) continue;
        QString label = url;
        if (url.startsWith("www.", Qt::CaseInsensitive)) url.prepend("http://");
        if (url.startsWith("smsto:", Qt::CaseInsensitive)) {   // SMSTO:<number>:<message>
            QString rest = url.mid(6);
            url = "sms:" + rest.section(':', 0, 0);
            label = "SMS " + rest.section(':', 0, 0);
        }
        if (seen.contains(url)) continue;
        seen << url;
        QVariantMap m;
        m["url"] = url;
        m["label"] = label;
        out << m;
    }
    return out;
}

QString QrTools::kind(const QString &text) const
{
    const QString t = text.trimmed();
    if (t.startsWith("WIFI:", Qt::CaseInsensitive)) return "Wi-Fi";
    if (t.startsWith("BEGIN:VCARD", Qt::CaseInsensitive) || t.startsWith("MECARD:", Qt::CaseInsensitive)) return "Contact";
    if (t.startsWith("BEGIN:VEVENT", Qt::CaseInsensitive) || t.startsWith("BEGIN:VCALENDAR", Qt::CaseInsensitive)) return "Event";
    if (t.startsWith("mailto:", Qt::CaseInsensitive) || t.startsWith("MATMSG:", Qt::CaseInsensitive)) return "Email";
    if (t.startsWith("tel:", Qt::CaseInsensitive)) return "Phone";
    if (t.startsWith("sms", Qt::CaseInsensitive)) return "SMS";
    if (t.startsWith("geo:", Qt::CaseInsensitive)) return "Location";
    if (!links(t).isEmpty()) return "Link";
    return "Text";
}

// Fields are separated by ';', and \ escapes ; , : " and \ itself.
QVariantMap QrTools::wifi(const QString &text) const
{
    QVariantMap m;
    QString t = text.trimmed();
    if (!t.startsWith("WIFI:", Qt::CaseInsensitive)) return m;
    t = t.mid(5);
    QString key, value;
    bool inValue = false;
    for (int i = 0; i < t.size(); ++i) {
        QChar c = t.at(i);
        if (c == '\\' && i + 1 < t.size()) { (inValue ? value : key) += t.at(++i); continue; }
        if (!inValue && c == ':') { inValue = true; continue; }
        if (c == ';') {
            const QString k = key.trimmed().toUpper();
            if (k == "S") m["ssid"] = value;
            else if (k == "P") m["password"] = value;
            else if (k == "T") m["type"] = value;
            else if (k == "H") m["hidden"] = value;
            key.clear(); value.clear(); inValue = false;
            continue;
        }
        (inValue ? value : key) += c;
    }
    return m;
}

bool QrTools::open(const QString &url)
{
    return QDesktopServices::openUrl(QUrl::fromUserInput(url));
}

void QrTools::copy(const QString &text)
{
    QApplication::clipboard()->setText(text);
}

void QrTools::buzz()
{
#ifdef Q_OS_SYMBIAN
    if (!m_vibra) {
        TRAPD(err, m_vibra = CHWRMVibra::NewL());
        if (err != KErrNone) { m_vibra = 0; return; }
    }
    TRAP_IGNORE(m_vibra->StartVibraL(70, 60));
#endif
}

QVariantList QrTools::history() const
{
    QSettings s;
    QVariantList out;
    const QStringList texts = s.value("history/texts").toStringList();
    const QStringList times = s.value("history/times").toStringList();
    for (int i = 0; i < texts.size(); ++i) {
        QVariantMap m;
        m["text"] = texts.at(i);
        m["kind"] = kind(texts.at(i));
        m["when"] = i < times.size() ? times.at(i) : QString();
        out << m;
    }
    return out;
}

void QrTools::remember(const QString &text)
{
    QSettings s;
    QStringList texts = s.value("history/texts").toStringList();
    QStringList times = s.value("history/times").toStringList();
    while (times.size() < texts.size()) times << QString();
    const int old = texts.indexOf(text);
    if (old >= 0) { texts.removeAt(old); times.removeAt(old); }
    texts.prepend(text);
    times.prepend(QDateTime::currentDateTime().toString("d MMM hh:mm"));
    while (texts.size() > HistoryMax) { texts.removeLast(); times.removeLast(); }
    s.setValue("history/texts", texts);
    s.setValue("history/times", times);
}

void QrTools::forget(int index)
{
    QSettings s;
    QStringList texts = s.value("history/texts").toStringList();
    QStringList times = s.value("history/times").toStringList();
    if (index < 0 || index >= texts.size()) return;
    texts.removeAt(index);
    if (index < times.size()) times.removeAt(index);
    s.setValue("history/texts", texts);
    s.setValue("history/times", times);
}

void QrTools::clearHistory()
{
    QSettings s;
    s.remove("history");
}

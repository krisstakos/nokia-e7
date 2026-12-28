#include "safety.h"

#include <QDateTime>
#include <QFile>
#include <QSettings>
#include <QStringList>

#ifdef Q_OS_SYMBIAN
static const char LogPath[] = "E:/qrscan-log.txt";
#else
static const char LogPath[] = "qrscan-log.txt";
#endif
static const char Version[] = "1.2.1";   // a new version tries every feature again

static void writeLog(const QString &line, bool truncate)
{
    QFile f(LogPath);
    if (!f.open(truncate ? (QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)
                         : (QIODevice::Append | QIODevice::Text)))
        return;
    f.write(QString("%1 %2\n").arg(QTime::currentTime().toString("hh:mm:ss.zzz")).arg(line).toUtf8());
    f.close();   // flushed: survives a crash right after
}

void qrLog(const QString &line) { writeLog(line, false); }

void safetyStartup()
{
    QSettings s;
    if (s.value("safety/version").toString() != Version) {
        s.remove("safety");
        s.setValue("safety/version", Version);
    }
    writeLog(QString("QR Scanner %1 started").arg(Version), true);
    const QString pending = s.value("safety/pending").toString();
    if (!pending.isEmpty()) {
        s.setValue("safety/off/" + pending, true);
        s.remove("safety/pending");
        qrLog(QString("the last run died during '%1': it is now off").arg(pending));
    }
    const QString sum = guardSummary();
    if (!sum.isEmpty()) qrLog("off: " + sum);
    s.sync();
}

void guardBegin(const char *step)
{
    QSettings s;
    s.setValue("safety/pending", QString(step));
    s.sync();
    qrLog(QString("begin %1").arg(step));
}

void guardEnd(const char *step)
{
    QSettings s;
    if (s.value("safety/pending").toString() == step) {
        s.remove("safety/pending");
        s.sync();
    }
    qrLog(QString("ok %1").arg(step));
}

bool guardDisabled(const char *step)
{
    QSettings s;
    return s.value(QString("safety/off/") + step).toBool();
}

QString guardSummary()
{
    QSettings s;
    s.beginGroup("safety/off");
    QStringList off = s.childKeys();
    return off.isEmpty() ? QString() : off.join(", ") + " off (crashed before)";
}

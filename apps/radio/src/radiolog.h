#ifndef RADIOLOG_H
#define RADIOLOG_H

// Diagnostics: a plain text log the phone's USB mass storage exposes
// (E:\radio-log.txt), so problems on the real hardware can be read on the PC.
// Started fresh on every launch.
#include <QString>
#include <QFile>
#include <QTime>
#include <QTextStream>

inline QString &radioLogPath()
{
#ifdef Q_OS_SYMBIAN
    static QString p("E:/radio-log.txt");
#else
    static QString p("/tmp/radio-log.txt");
#endif
    return p;
}

inline void radioLog(const QString &line)
{
    QFile f(radioLogPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    if (f.size() > 512 * 1024) return;          // keep it small
    QTextStream(&f) << QTime::currentTime().toString("hh:mm:ss.zzz") << "  " << line << "\n";
}

inline void radioLogStart()
{
    QFile f(radioLogPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
#ifdef Q_OS_SYMBIAN
        radioLogPath() = "C:/data/radio-log.txt";
#endif
        return;
    }
    f.close();
    radioLog("radio started");
}

#endif

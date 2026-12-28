#include "log.h"
#include <QTime>
#include <QDir>
#include <QFileInfo>
#include <cstdio>

Log *Log::instance()
{
    static Log *s = 0;
    if (!s) s = new Log;
    return s;
}

void Log::setFile(const QString &path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    m_file.close();
    m_file.setFileName(path);
    m_file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
}

void Log::msg(const QString &line)
{
    Log *l = instance();
    QString s = QTime::currentTime().toString("hh:mm:ss.zzz") + " " + line;
    fprintf(stderr, "%s\n", s.toUtf8().constData());
    l->m_lines.append(s);
    while (l->m_lines.size() > 60) l->m_lines.removeFirst();
    if (l->m_file.isOpen()) {
        l->m_file.write(s.toUtf8());
        l->m_file.write("\n");
        l->m_file.flush();
    }
    emit l->changed();
}

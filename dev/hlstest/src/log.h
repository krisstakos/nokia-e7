#ifndef LOG_H
#define LOG_H

#include <QObject>
#include <QStringList>
#include <QFile>

// App-wide log: keeps the last lines for the on-screen diagnostics and
// mirrors everything to a file you can copy off the phone.
class Log : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString text READ text NOTIFY changed)
public:
    static Log *instance();
    static void msg(const QString &line);
    void setFile(const QString &path);
    QString filePath() const { return m_file.fileName(); }
    QString text() const { return m_lines.join("\n"); }

signals:
    void changed();

private:
    Log() {}
    QStringList m_lines;
    QFile m_file;
};

#endif

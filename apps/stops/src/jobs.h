// Work off the GUI thread: the screen never waits for the disk, a PNG or TLS.
// Two queues: `disk` (tile files, the timetable) and `net` (HTTPS, one request
// at a time over kept-open connections; mbedTLS lives in that thread only).
#ifndef JOBS_H
#define JOBS_H

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>
#include <QThread>
#include <QWaitCondition>

class HttpsClient;

class Job
{
public:
    explicit Job(int kind, int priority) : kind(kind), priority(priority), key(0) {}
    virtual ~Job() {}
    virtual void run(HttpsClient *http) = 0;    // in the worker thread
    const int kind;
    const int priority;     // higher first; same: newest first
    quint64 key;            // the owner's, e.g. a tile
};

class JobQueue : public QThread
{
    Q_OBJECT
public:
    explicit JobQueue(bool net, QObject *parent = 0);
    ~JobQueue();
    void add(Job *job);                 // takes it
    QList<Job *> takeDone();            // the caller deletes them
    // Drops the waiting jobs of a kind whose key is not in keep; returns their keys
    QList<quint64> prune(int kind, const QList<quint64> &keep);
signals:
    void done();
protected:
    void run();
private:
    const bool m_net;
    bool m_quit, m_told;
    QMutex m_lock;
    QWaitCondition m_wake;
    QList<Job *> m_todo, m_done;
    friend class HttpsClient;
};

// An HTTPS request; subclasses look at the answer in the worker thread too
class HttpJob : public Job
{
public:
    HttpJob(int kind, int priority, const QByteArray &url)
        : Job(kind, priority), url(url), timeoutMs(15000), status(0), serverTime(0) {}
    void run(HttpsClient *http);
    virtual void answered() {}

    QByteArray url, postBody;
    int timeoutMs;
    int status;             // 0: no answer, see error
    QByteArray body;
    QString error;
    qint64 serverTime;      // POSIX, from the Date header; 0: none
};

#endif

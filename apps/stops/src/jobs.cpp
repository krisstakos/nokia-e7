#include "jobs.h"
#include "https.h"
#ifdef Q_OS_SYMBIAN
#include <e32base.h>
#endif

JobQueue::JobQueue(bool net, QObject *parent)
    : QThread(parent), m_net(net), m_quit(false), m_told(false)
{
    setStackSize(160 * 1024);   // TLS handshakes; Symbian's default is 8 KB
}

JobQueue::~JobQueue()
{
    m_lock.lock();
    m_quit = true;
    m_wake.wakeAll();
    m_lock.unlock();
    if (!wait(4000)) {          // a socket that won't give up
        terminate();
        wait(1000);
    }
    qDeleteAll(m_todo);
    qDeleteAll(m_done);
}

void JobQueue::add(Job *job)
{
    QMutexLocker l(&m_lock);
    int i = 0;
    while (i < m_todo.size() && m_todo.at(i)->priority > job->priority)
        ++i;
    m_todo.insert(i, job);
    m_wake.wakeOne();
}

QList<Job *> JobQueue::takeDone()
{
    QMutexLocker l(&m_lock);
    QList<Job *> d = m_done;
    m_done.clear();
    m_told = false;
    return d;
}

QList<quint64> JobQueue::prune(int kind, const QList<quint64> &keep)
{
    QMutexLocker l(&m_lock);
    QList<quint64> dropped;
    for (int i = m_todo.size() - 1; i >= 0; --i) {
        Job *j = m_todo.at(i);
        if (j->kind == kind && !keep.contains(j->key)) {
            dropped.append(j->key);
            delete m_todo.takeAt(i);
        }
    }
    return dropped;
}

void JobQueue::run()
{
#ifdef Q_OS_SYMBIAN
    CTrapCleanup *trap = CTrapCleanup::New();   // TRandom in mbedTLS's entropy source
#endif
    HttpsClient *http = m_net ? new HttpsClient(&m_quit) : 0;
    for (;;) {
        m_lock.lock();
        while (m_todo.isEmpty() && !m_quit) {
            if (http && !m_wake.wait(&m_lock, 60000)) {
                m_lock.unlock();
                http->closeAll();       // idle: let the radio sleep
                m_lock.lock();
            } else if (!http) {
                m_wake.wait(&m_lock);
            }
        }
        Job *j = m_quit ? 0 : m_todo.takeFirst();
        m_lock.unlock();
        if (!j)
            break;
        j->run(http);
        m_lock.lock();
        m_done.append(j);
        const bool tell = !m_told;
        m_told = true;
        m_lock.unlock();
        if (tell)
            emit done();
    }
    delete http;
#ifdef Q_OS_SYMBIAN
    delete trap;
#endif
}

void HttpJob::run(HttpsClient *http)
{
    http->request(this);
    answered();
}

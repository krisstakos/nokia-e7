#ifndef DRIVER_H
#define DRIVER_H
#include <QObject>
#include <QStringList>
#include "streamengine.h"

// Picks a variant once the playlist is loaded (by index, default: the first
// one at most 576 lines high), like tapping it in the phone UI.
class Driver : public QObject
{
    Q_OBJECT
public:
    Driver(StreamEngine *e, int index) : m_e(e), m_index(index), m_done(false) {
        connect(e, SIGNAL(variantsChanged()), this, SLOT(pick()));
        connect(e, SIGNAL(autoPlay()), this, SLOT(pick()));
    }
public slots:
    void pick() {
        QStringList v = m_e->variants();
        if (v.isEmpty() || m_done) return;
        m_done = true;
        int i = m_index;
        if (i < 0) {
            i = 0;
            for (int k = 0; k < v.size(); ++k) if (v[k].section('p', 0, 0).toInt() <= 576) i = k;
        }
        m_e->playVariant(i);
    }
private:
    StreamEngine *m_e;
    int m_index;
    bool m_done;
};
#endif

#ifndef SIMHOOK_H
#define SIMHOOK_H

// Simulator-only test driver, started by setupSmoothView() when the
// environment variable SIM_HOOK names a directory. It polls <dir>/cmd for
// lines: "shot NAME" saves the view as <dir>/NAME.png, "tap X Y" clicks at
// view pixel X,Y, "wait MS" pauses, and anything else is evaluated as a
// QML expression on the root object. Results go to <dir>/log.
// Not built for the phone.
#include <QObject>
#include <QTimer>
#include <QFile>
#include <QPixmap>
#include <QStringList>
#include <QTextStream>
#include <QMouseEvent>
#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeExpression>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QGraphicsObject>

class SimHook : public QObject
{
    Q_OBJECT
public:
    SimHook(QDeclarativeView *v, const QString &dir)
        : QObject(v), m_view(v), m_dir(dir)
    {
        m_timer = new QTimer(this);
        m_timer->setSingleShot(true);
        connect(m_timer, SIGNAL(timeout()), this, SLOT(poll()));
        m_timer->start(300);
    }

private slots:
    void poll()
    {
        if (m_queue.isEmpty()) {
            QFile f(m_dir + "/cmd");
            if (f.open(QIODevice::ReadOnly)) {
                m_queue = QString::fromUtf8(f.readAll()).split('\n', QString::SkipEmptyParts);
                f.close();
                f.remove();
            }
        }
        int delay = 300;
        while (!m_queue.isEmpty()) {
            const QString l = m_queue.takeFirst().trimmed();
            const QStringList w = l.split(' ', QString::SkipEmptyParts);
            if (w.value(0) == "wait") {
                delay = w.value(1).toInt();
                break;
            }
            run(l, w);
        }
        m_timer->start(delay);
    }

private:
    void run(const QString &l, const QStringList &w)
    {
        QFile log(m_dir + "/log");
        log.open(QIODevice::Append);
        QTextStream out(&log);
        if (w.value(0) == "shot") {
            QPixmap::grabWidget(m_view->viewport()).save(m_dir + "/" + w.value(1) + ".png");
            out << "shot " << w.value(1) << "\n";
        } else if (w.value(0) == "tap") {
            const QPoint p(w.value(1).toInt(), w.value(2).toInt());
            QMouseEvent press(QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, p, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(m_view->viewport(), &press);
            QApplication::sendEvent(m_view->viewport(), &release);
            out << "tap " << p.x() << "," << p.y() << "\n";
        } else {
            QDeclarativeContext *ctx = QDeclarativeEngine::contextForObject(m_view->rootObject());
            QDeclarativeExpression e(ctx ? ctx : m_view->rootContext(), m_view->rootObject(), l);
            const QVariant r = e.evaluate();
            out << "> " << l << "\n= " << r.toString()
                << (e.hasError() ? " ERROR " + e.error().toString() : QString()) << "\n";
        }
    }

    QDeclarativeView *m_view;
    QString m_dir;
    QTimer *m_timer;
    QStringList m_queue;
};

#endif

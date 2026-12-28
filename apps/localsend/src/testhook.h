#ifndef LS_TESTHOOK_H
#define LS_TESTHOOK_H

// Simulator-only test driver: polls <dir>/cmd for QML expressions (one per
// line, evaluated on the root object; a line "shot NAME" saves NAME.png),
// and writes results to <dir>/log. Not built for the phone.
#include <QObject>
#include <QTimer>
#include <QFile>
#include <QPixmap>
#include <QDeclarativeView>
#include <QDeclarativeExpression>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QGraphicsObject>
#include <QTextStream>

class TestHook : public QObject
{
    Q_OBJECT
public:
    TestHook(QDeclarativeView *v, const QString &dir, QObject *parent)
        : QObject(parent), m_view(v), m_dir(dir)
    {
        QTimer *t = new QTimer(this);
        connect(t, SIGNAL(timeout()), this, SLOT(poll()));
        t->start(300);
    }
private slots:
    void poll()
    {
        QFile f(m_dir + "/cmd");
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) return;
        QStringList lines = QString::fromUtf8(f.readAll()).split('\n', QString::SkipEmptyParts);
        f.close();
        f.remove();
        QFile log(m_dir + "/log");
        log.open(QIODevice::Append);
        QTextStream out(&log);
        foreach (const QString &l, lines) {
            if (l.startsWith("shot ")) {
                QPixmap::grabWidget(m_view->viewport()).save(m_dir + "/" + l.mid(5).trimmed() + ".png");
                out << "shot " << l.mid(5).trimmed() << "\n";
                continue;
            }
            QDeclarativeContext *ctx = QDeclarativeEngine::contextForObject(m_view->rootObject());
            QDeclarativeExpression e(ctx ? ctx : m_view->rootContext(), m_view->rootObject(), l);
            QVariant r = e.evaluate();
            out << "> " << l << "\n= " << r.toString() << (e.hasError() ? " ERROR " + e.error().toString() : QString()) << "\n";
        }
    }
private:
    QDeclarativeView *m_view;
    QString m_dir;
};

#endif

#include "homewidget.h"
#include <QDeclarativeItem>
#include <QGraphicsScene>
#include <QPainter>
#include <QDir>
#include <QDebug>

#ifdef Q_OS_SYMBIAN
#include <apgtask.h>
#include <eikenv.h>
#include <w32std.h>
#endif

HomeWidget::HomeWidget(const QString &name, const QString &id, const QString &description,
                       const QString &appUid, const QString &folder, QObject *parent)
    : QObject(parent), m_publisher(0), m_folder(folder), m_flip(0), m_foregroundOnTap(true)
{
    Q_UNUSED(name); Q_UNUSED(id); Q_UNUSED(description); Q_UNUSED(appUid);
#ifdef Q_OS_SYMBIAN
    if (appUid.isEmpty())
        return;
    m_publisher = HsPublisher::create(this, name.toUtf8().constData(), id.toUtf8().constData(),
                                      description.toUtf8().constData(),
                                      QString("uid(%1)").arg(appUid).toUtf8().constData());
    if (!m_publisher)
        qWarning("no home screen publisher on this phone, widget disabled");
#endif
}

HomeWidget::~HomeWidget()
{
#ifdef Q_OS_SYMBIAN
    delete m_publisher;
#endif
}

QImage HomeWidget::renderTile(QObject *object)
{
    QDeclarativeItem *item = qobject_cast<QDeclarativeItem *>(object);
    if (!item || !item->scene())
        return QImage();
    const QRectF local(0, 0, item->width(), item->height());
    QImage img(local.size().toSize(), QImage::Format_ARGB32_Premultiplied);
    img.fill(0);
    {
        QPainter p(&img);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
        // The tile sits off-screen in the QML scene; render just its rectangle.
        item->scene()->render(&p, QRectF(QPointF(0, 0), local.size()), item->mapRectToScene(local));
    }
    return img;
}

void HomeWidget::publish(QObject *object)
{
    const QImage img = renderTile(object);
    if (img.isNull())
        return;
    m_image = img;
    push();
}

void HomeWidget::push()
{
    if (m_image.isNull())
        return;
#ifdef Q_OS_SYMBIAN
    if (!m_publisher)
        return;
    // A public folder: the home screen runs in another process and can't read
    // our private directory. Alternate two names so it doesn't show a cached copy.
    const QString dir = "C:/Data/" + m_folder;
    QDir().mkpath(dir);
    const QString path = QString("%1/widget%2.png").arg(dir).arg(m_flip);
    m_flip ^= 1;
    if (!m_image.save(path, "PNG"))
        return;
    QByteArray native = QDir::toNativeSeparators(path).toLatin1();
    if (!m_publisher->publishImage(native.constData()))
        qWarning("publishing the home screen widget failed");
#else
    m_image.save("widget.png", "PNG");
    qDebug("widget image -> %s/widget.png", qPrintable(QDir::currentPath()));
#endif
}

void HomeWidget::widgetShown()
{
    push();   // newly added to the home screen: give it the current picture
}

void HomeWidget::widgetSelected()
{
    if (m_foregroundOnTap)
        toForeground();
    emit activated();
}

void HomeWidget::toBackground()
{
#ifdef Q_OS_SYMBIAN
    TApaTask task(CEikonEnv::Static()->WsSession());
    task.SetWgId(CEikonEnv::Static()->RootWin().Identifier());
    task.SendToBackground();
#endif
}

void HomeWidget::toForeground()
{
#ifdef Q_OS_SYMBIAN
    TApaTask task(CEikonEnv::Static()->WsSession());
    task.SetWgId(CEikonEnv::Static()->RootWin().Identifier());
    task.BringToForeground();
#endif
}

#ifndef HOMEWIDGET_H
#define HOMEWIDGET_H

#include <QObject>
#include <QImage>
#include "hspublisher.h"

// The home-screen widget. QML hands over its WidgetTile item; it's rendered to
// a PNG and published through the Symbian^3 Home Screen Publishing API.
// Desktop/Simulator builds just save the PNG (widget.png in the build dir).
class HomeWidget : public QObject, private HsPublisher::Listener
{
    Q_OBJECT
    // false when the phone has no widget API (or in the Simulator).
    Q_PROPERTY(bool available READ available CONSTANT)
    // true (default): a tap on the widget brings the app to the front.
    // false: the app stays in the background and just gets activated().
    Q_PROPERTY(bool foregroundOnTap READ foregroundOnTap WRITE setForegroundOnTap)
public:
    // name: in the home screen's "Add content" list; id: unique per app;
    // appUid: for the catalogue icon, or empty to disable native publishing.
    // folder: public dir for the PNG (C:/Data/<folder>).
    HomeWidget(const QString &name, const QString &id, const QString &description,
               const QString &appUid, const QString &folder, QObject *parent = 0);
    ~HomeWidget();
    bool available() const { return m_publisher != 0; }
    bool foregroundOnTap() const { return m_foregroundOnTap; }
    void setForegroundOnTap(bool on) { m_foregroundOnTap = on; }

    static QImage renderTile(QObject *item);
    Q_INVOKABLE void publish(QObject *item);
    Q_INVOKABLE void toBackground();
    void toForeground();

signals:
    // The user tapped the widget: show its city.
    void activated();

private:
    void widgetSelected();
    void widgetShown();
    void push();

    HsPublisher *m_publisher;
    QImage m_image;
    QString m_folder;
    int m_flip;
    bool m_foregroundOnTap;
};

#endif

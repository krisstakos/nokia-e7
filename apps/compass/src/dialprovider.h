#ifndef DIALPROVIDER_H
#define DIALPROVIDER_H

#include <QDeclarativeImageProvider>

// "image://dial/<diameter>": the compass card (ticks, degree numbers, red north
// mark) painted once, so QML only has to rotate one pixmap per reading.
class DialProvider : public QDeclarativeImageProvider
{
public:
    DialProvider() : QDeclarativeImageProvider(QDeclarativeImageProvider::Pixmap) {}
    QPixmap requestPixmap(const QString &id, QSize *size, const QSize &requestedSize);
};

#endif

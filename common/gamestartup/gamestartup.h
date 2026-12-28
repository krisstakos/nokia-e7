#ifndef E7_GAMESTARTUP_H
#define E7_GAMESTARTUP_H

#include <QDir>
#include <QFile>
#include <QtOpenGL/QGLWidget>

namespace GameStartup {

inline void write(const char *game, const QByteArray &message,
                  QIODevice::OpenMode mode = QIODevice::Append)
{
#ifdef Q_OS_SYMBIAN
    const QString dir = QLatin1String("E:/data/GameStartup");
    if (!QDir().mkpath(dir))
        return;
    QFile file(dir + QLatin1Char('/') + QString::fromLatin1(game) + QLatin1String(".txt"));
    if (file.open(QIODevice::WriteOnly | mode)) {
        file.write(message);
        file.write("\n");
    }
#else
    Q_UNUSED(game);
    Q_UNUSED(message);
    Q_UNUSED(mode);
#endif
}

inline void window(const char *game, const QGLWidget &widget)
{
    const QGLFormat format = widget.format();
    write(game, QByteArray("OpenGL widget valid=") + QByteArray::number(int(widget.isValid()))
          + " RGB=" + QByteArray::number(format.redBufferSize())
          + "/" + QByteArray::number(format.greenBufferSize())
          + "/" + QByteArray::number(format.blueBufferSize())
          + " depth=" + QByteArray::number(format.depthBufferSize()));
}

} // namespace GameStartup

#endif

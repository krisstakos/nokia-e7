#ifndef E7_GAMEVOLUME_H
#define E7_GAMEVOLUME_H

#include <QApplication>
#include <QByteArray>
#include <QElapsedTimer>
#include <QIODevice>
#include <QKeyEvent>
#include <QSettings>
#include <QWidget>
#include <QtEndian>

#ifdef Q_OS_SYMBIAN
#include <e32keys.h>
#include <remconcoreapitarget.h>
#include <remconcoreapitargetobserver.h>
#include <remconinterfaceselector.h>
#endif

class GameVolume : public QObject
#ifdef Q_OS_SYMBIAN
    , private MRemConCoreApiTargetObserver
#endif
{
public:
    GameVolume() : percent(100), lastStep(0), lastNative(false)
#ifdef Q_OS_SYMBIAN
        , selector(0)
#endif
    {}

    ~GameVolume()
    {
#ifdef Q_OS_SYMBIAN
        delete selector;
#endif
    }

    void start(const QString &file)
    {
        settingsFile = file;
        QSettings settings(file, QSettings::IniFormat);
        percent = qBound(0, settings.value("audio/volume", 100).toInt(), 100);
        qApp->installEventFilter(this);
#ifdef Q_OS_SYMBIAN
        TRAPD(error, {
            selector = CRemConInterfaceSelector::NewL();
            CRemConCoreApiTarget::NewL(*selector, *this);
            selector->OpenTargetL();
        });
        if (error != KErrNone) {
            delete selector;
            selector = 0;
        }
#endif
    }

    qint64 write(QIODevice *device, const char *samples, int bytes)
    {
        if (percent == 100)
            return device->write(samples, bytes);
        // Keep the queued source at full volume, including any unwritten tail.
        scaled.resize(bytes);
        // 16.16 gain instead of a division per sample (the ARM11 has no
        // divide instruction); percent < 100 here, so the product fits
        const int gain = (percent * 65536 + 50) / 100;
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
        if ((quintptr(samples) & 1) == 0) {
            const qint16 *in = reinterpret_cast<const qint16 *>(samples);
            qint16 *out = reinterpret_cast<qint16 *>(scaled.data());
            const int n = bytes / 2;
            for (int i = 0; i < n; i++)
                out[i] = qint16((in[i] * gain) >> 16);
            return device->write(scaled.constData(), bytes);
        }
#endif
        for (int i = 0; i + 1 < bytes; i += 2) {
            const uchar *input = reinterpret_cast<const uchar *>(samples + i);
            const qint16 sample = qFromLittleEndian<qint16>(input);
            qToLittleEndian<qint16>(qint16((sample * gain) >> 16),
                                     reinterpret_cast<uchar *>(scaled.data() + i));
        }
        return device->write(scaled.constData(), bytes);
    }

protected:
    bool eventFilter(QObject *, QEvent *event)
    {
        if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
            return false;
        const QKeyEvent *key = static_cast<QKeyEvent *>(event);
        bool up = key->key() == Qt::Key_VolumeUp;
        bool down = key->key() == Qt::Key_VolumeDown;
#ifdef Q_OS_SYMBIAN
        up = up || key->nativeVirtualKey() == EKeyIncVolume ||
             key->nativeScanCode() == EStdKeyIncVolume;
        down = down || key->nativeVirtualKey() == EKeyDecVolume ||
               key->nativeScanCode() == EStdKeyDecVolume;
#endif
        if (!up && !down)
            return false;
        if (event->type() == QEvent::KeyPress)
            step(up ? 10 : -10, false);
        return true;
    }

private:
#ifdef Q_OS_SYMBIAN
    void MrccatoCommand(TRemConCoreApiOperationId operation, TRemConCoreApiButtonAction action)
    {
        if (action == ERemConCoreApiButtonRelease)
            return;
        if (operation == ERemConCoreApiVolumeUp)
            step(10, true);
        else if (operation == ERemConCoreApiVolumeDown)
            step(-10, true);
    }
#endif

    void step(int delta, bool native)
    {
        if (!QApplication::activeWindow())
            return;
        // A handset can deliver the same press both as a Qt key and via RemCon.
        if (lastEvent.isValid() && lastEvent.elapsed() < 60 &&
            lastStep == delta && lastNative != native)
            return;
        lastEvent.start();
        lastStep = delta;
        lastNative = native;
        const int next = qBound(0, percent + delta, 100);
        if (next != percent) {
            percent = next;
            QSettings settings(settingsFile, QSettings::IniFormat);
            settings.setValue("audio/volume", percent);
        }
    }

    QString settingsFile;
    QByteArray scaled;
    QElapsedTimer lastEvent;
    int percent;
    int lastStep;
    bool lastNative;
#ifdef Q_OS_SYMBIAN
    CRemConInterfaceSelector *selector;
#endif
};

#endif

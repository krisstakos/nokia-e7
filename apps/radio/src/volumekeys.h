#ifndef VOLUMEKEYS_H
#define VOLUMEKEYS_H

#include <QObject>
#include <QElapsedTimer>
#include <QTimer>

#ifdef Q_OS_SYMBIAN
#include <remconcoreapitargetobserver.h>
class CRemConInterfaceSelector;
#endif

// The phone's volume keys (same approach as common/gamevolume): they arrive as Qt
// key events and/or through RemCon, sometimes both for one press. Holding a key
// repeats. QML decides what the step changes.
class VolumeKeys : public QObject
#ifdef Q_OS_SYMBIAN
    , private MRemConCoreApiTargetObserver
#endif
{
    Q_OBJECT
public:
    explicit VolumeKeys(QObject *parent = 0);
    ~VolumeKeys();

signals:
    void step(int delta);               // +1 / -1

protected:
    bool eventFilter(QObject *, QEvent *event);

private slots:
    void repeat();

private:
#ifdef Q_OS_SYMBIAN
    void MrccatoCommand(TRemConCoreApiOperationId operation, TRemConCoreApiButtonAction action);
    CRemConInterfaceSelector *m_selector;
#endif
    void press(int delta, bool native);
    void release();
    QElapsedTimer m_last;
    int m_lastDelta, m_held;
    bool m_lastNative;
    QTimer m_repeat;
};

#endif

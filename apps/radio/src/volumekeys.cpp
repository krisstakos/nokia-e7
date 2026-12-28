#include "volumekeys.h"
#include <QApplication>
#include <QKeyEvent>

#ifdef Q_OS_SYMBIAN
#include <e32keys.h>
#include <remconcoreapitarget.h>
#include <remconinterfaceselector.h>
#endif

VolumeKeys::VolumeKeys(QObject *parent)
    : QObject(parent),
#ifdef Q_OS_SYMBIAN
      m_selector(0),
#endif
      m_lastDelta(0), m_held(0), m_lastNative(false)
{
    qApp->installEventFilter(this);
    m_repeat.setInterval(180);
    connect(&m_repeat, SIGNAL(timeout()), this, SLOT(repeat()));
#ifdef Q_OS_SYMBIAN
    TRAPD(err, {
        m_selector = CRemConInterfaceSelector::NewL();
        CRemConCoreApiTarget::NewL(*m_selector, *this);
        m_selector->OpenTargetL();
    });
    if (err != KErrNone) { delete m_selector; m_selector = 0; }
#endif
}

VolumeKeys::~VolumeKeys()
{
#ifdef Q_OS_SYMBIAN
    delete m_selector;
#endif
}

bool VolumeKeys::eventFilter(QObject *, QEvent *event)
{
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) return false;
    const QKeyEvent *key = static_cast<QKeyEvent *>(event);
    bool up = key->key() == Qt::Key_VolumeUp;
    bool down = key->key() == Qt::Key_VolumeDown;
#ifdef Q_OS_SYMBIAN
    up = up || key->nativeVirtualKey() == EKeyIncVolume || key->nativeScanCode() == EStdKeyIncVolume;
    down = down || key->nativeVirtualKey() == EKeyDecVolume || key->nativeScanCode() == EStdKeyDecVolume;
#endif
    if (!up && !down) return false;
    if (event->type() == QEvent::KeyPress) { if (!key->isAutoRepeat()) press(up ? 1 : -1, false); else emit step(up ? 1 : -1); }
    else if (!key->isAutoRepeat()) release();
    return true;
}

#ifdef Q_OS_SYMBIAN
void VolumeKeys::MrccatoCommand(TRemConCoreApiOperationId operation, TRemConCoreApiButtonAction action)
{
    if (operation != ERemConCoreApiVolumeUp && operation != ERemConCoreApiVolumeDown) return;
    const int delta = operation == ERemConCoreApiVolumeUp ? 1 : -1;
    if (action == ERemConCoreApiButtonRelease) { release(); return; }
    press(delta, true);
    if (action == ERemConCoreApiButtonPress) { m_held = delta; m_repeat.start(400); }   // held: repeat until release
}
#endif

void VolumeKeys::press(int delta, bool native)
{
    if (!QApplication::activeWindow()) return;
    // One press can come both as a Qt key and through RemCon.
    if (m_last.isValid() && m_last.elapsed() < 80 && m_lastDelta == delta && m_lastNative != native) return;
    m_last.start();
    m_lastDelta = delta;
    m_lastNative = native;
    emit step(delta);
}

void VolumeKeys::release() { m_held = 0; m_repeat.stop(); }

void VolumeKeys::repeat()
{
    if (!m_held || !QApplication::activeWindow()) { release(); return; }
    m_repeat.setInterval(180);
    emit step(m_held);
}

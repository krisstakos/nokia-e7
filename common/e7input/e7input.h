#ifndef E7_INPUT_H
#define E7_INPUT_H

// Keyboard helpers shared by the E7 Qt frontends.
//
// e7input_allow_parallel(): call once after QApplication is created. Avkon's
// default "key block" drops a key press while another key is held. Needs
// LIBS += -lavkon on Symbian. It does NOT give keys while the screen is
// touched: the E7 drops those below the window server (tested in sm64 with
// raw window server events and SwEvent key capture: no key down arrives
// while a finger is down, only scan code 168 when the touch starts).
//
// e7input_key(): the Qt key a QKeyEvent stands for. On the E7 Qt's key() is
// the Fn-layer character for some keys (K gives '+', J '-'), so letters and
// the modifier keys come from the Symbian scan code (TStdScanCode: letters
// are their ASCII codes), the rest from key(), then text(). The top letter
// row sends the scan codes of the digits printed on it (W = '2' ... P = '0',
// seen in the c2c log); the E7 has no other digit keys.

#include <QKeyEvent>
#include <QString>
#ifdef Q_OS_SYMBIAN
#include <AknUtils.h>
#endif

inline void e7input_allow_parallel()
{
#ifdef Q_OS_SYMBIAN
    SetKeyblockMode(ENoKeyBlock);
#endif
}

// the Qt key of a Symbian scan code (TStdScanCode), 0 if not one of ours;
// with arrows/Enter/Backspace/Tab too when 'all'
inline int e7input_scan_key(quint32 sc, bool all)
{
    static const int TOP_ROW[10] = { Qt::Key_P, Qt::Key_Q, Qt::Key_W, Qt::Key_E, Qt::Key_R,
                                     Qt::Key_T, Qt::Key_Y, Qt::Key_U, Qt::Key_I, Qt::Key_O };
    if (sc >= 'A' && sc <= 'Z') return Qt::Key_A + int(sc - 'A');
    if (sc >= '0' && sc <= '9') return TOP_ROW[sc - '0'];
    switch (sc) {
    case 5:  return Qt::Key_Space;              // EStdKeySpace
    case 18: case 19: return Qt::Key_Shift;     // EStdKeyLeft/RightShift
    case 20: case 21: return Qt::Key_Alt;       // EStdKeyLeft/RightAlt
    case 22: case 23: return Qt::Key_Control;   // EStdKeyLeft/RightCtrl
    }
    if (all) switch (sc) {
    case 1:  return Qt::Key_Backspace;
    case 2:  return Qt::Key_Tab;
    case 3:  return Qt::Key_Return;
    case 14: return Qt::Key_Left;
    case 15: return Qt::Key_Right;
    case 16: return Qt::Key_Up;
    case 17: return Qt::Key_Down;
    }
    return 0;
}

inline int e7input_key(const QKeyEvent *e)
{
#ifdef Q_OS_SYMBIAN
    if (const int k = e7input_scan_key(e->nativeScanCode(), false)) return k;
#endif
    int k = e->key();
    if ((k == 0 || k == Qt::Key_unknown) && !e->text().isEmpty()) {
        const QChar c = e->text().at(0).toUpper();
        if (c >= QChar('A') && c <= QChar('Z')) k = Qt::Key_A + (c.unicode() - 'A');
        else if (c >= QChar('0') && c <= QChar('9')) k = Qt::Key_0 + (c.unicode() - '0');
        else k = c.unicode();
    }
    return k;
}

#endif

#ifndef E7PAD_TIMER_H
#define E7PAD_TIMER_H

#include <QtGlobal>

namespace e7pad {

// Qt's Symbian clock can jump by 2^32 ms. Use the signed low word for
// short intervals and ignore any small backwards step.
inline qint32 elapsedMilliseconds(qint64 elapsed)
{
    return qMax<qint32>(0, qint32(quint32(elapsed)));
}

} // namespace e7pad

#endif

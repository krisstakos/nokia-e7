#ifndef E7PAD_SIXAXIS_H
#define E7PAD_SIXAXIS_H

#include <QtGlobal>
#include <math.h>
#include <string.h>

namespace e7pad {

// Factory trim and stationary gyro reading differ from pad to pad. The values below were measured on one
// Sixaxis over USB and apply only to the pad whose Bluetooth address is named in e7pad_local.h, a file of
// your own that git ignores:   #define E7PAD_SIXAXIS_ADDRESS "001122aabbcc"
#if __has_include("e7pad_local.h")
#include "e7pad_local.h"
#endif
#ifndef E7PAD_SIXAXIS_ADDRESS
#define E7PAD_SIXAXIS_ADDRESS "none"
#endif
inline bool hasSixaxisCalibration(const char *address)
{
    return strcmp(address, E7PAD_SIXAXIS_ADDRESS) == 0;
}

enum { KFactorySixaxisTrim = 0x73, KCalibratedSixaxisGyroZero = 649 };

inline bool sixaxisGyroUsable(int raw) { return raw > 8 && raw < 1015; }
inline float sixaxisYawRate(float raw, float center) { return (raw - center) / 1.4f; }

inline float sixaxisGravityTrust(float length)
{
    return qBound(0.0f, (55.0f - fabsf(length - 112.0f)) / 30.0f, 1.0f);
}

} // namespace e7pad

#endif

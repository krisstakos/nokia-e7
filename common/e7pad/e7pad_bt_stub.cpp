/* e7pad transport for desktop builds: no Bluetooth, only the demo pad. */
#include "e7pad.h"
#include "e7pad_internal.h"

bool e7pad::btAvailable() { return false; }
void e7pad::btPick() { coreLog("no Bluetooth in this build"); }
void e7pad::btConnect(const char *, const char *) { coreLog("no Bluetooth in this build"); }
void e7pad::btListen() { coreLog("no Bluetooth in this build"); }
void e7pad::btDisconnect() {}
void e7pad::btShutdown() {}
void e7pad::btOutput(int, int, int) {}
void e7pad::btDiagnose() { coreLog("no Bluetooth in this build"); }
void e7pad::btStopHid() { coreLog("no Bluetooth in this build"); }
#ifdef PADTEST_GYRO_PROBE
void e7pad::btProbeGyro() { coreLog("gyro test: Bluetooth unavailable"); }
#endif

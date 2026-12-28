/* Glue between the e7pad core (e7pad.cpp) and a transport
 * (e7pad_bt_symbian.cpp, e7pad_bt_stub.cpp). Everything here runs on the
 * transport owner thread (the one with the Qt event loop / active scheduler). */
#ifndef E7PAD_INTERNAL_H
#define E7PAD_INTERNAL_H

namespace e7pad {

/* which rumble/light format the connected pad takes */
enum { E7PAD_OUT_NONE = 0, E7PAD_OUT_DS3, E7PAD_OUT_DS4 };

/* core: called by the transport */
void coreStatus(int status);                        /* E7PAD_IDLE, E7PAD_CONNECTING, ... */
void coreDevice(const char *addr, const char *name); /* the device we talk to */
void coreConnected();                               /* both L2CAP channels up */
void coreDescriptor(const unsigned char *desc, int len, int vid, int pid); /* from SDP */
void coreReport(const unsigned char *report, int len); /* interrupt payload after the 0xA1 byte */
void coreOutputKind(int kind);                      /* E7PAD_OUT_*: pad identified / gone */
void coreLog(const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 1, 2)))
#endif
    ;

/* transport: called by the core */
bool btAvailable();
void btPick();
void btConnect(const char *addr, const char *name);
void btListen();
void btStopHid();                                   /* padtest: stop the Nokia HID server */
void btDiagnose();                                  /* padtest: processes, PSM probes, link watch -> log */
#ifdef PADTEST_GYRO_PROBE
void btProbeGyro();
#endif
void btDisconnect();                                /* -> coreStatus(E7PAD_IDLE) */
void btShutdown();
void btOutput(int strong, int weak, int player);    /* 0..255, 0..255, 1..4; sent when changed */

} // namespace e7pad

#endif

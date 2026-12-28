/*
 * HID report descriptor parser and input report decoder (no Bluetooth, no
 * Qt, no Symbian: plain C++ so it can be tested on the host).
 *
 * HidMap::parse() walks a report descriptor and records every Input field
 * (report ID, bit position, size, usage, logical range). HidMap::decode()
 * turns one input report into an e7pad_state (buttons, hat/D-pad, sticks,
 * triggers) plus the raw value of every field for the debug view.
 *
 * Stick/trigger assignment is a heuristic over the Generic Desktop and
 * Simulation usages (see assignAxes in the .cpp); pads whose descriptor
 * lies get an entry in the quirks table keyed by vendor/product ID.
 */
#ifndef E7PAD_HID_H
#define E7PAD_HID_H

#include "e7pad.h"

namespace e7pad {

enum {
    MAX_FIELDS = 64,
    MAX_ARRAY_USAGES = 32
};

struct HidField {
    unsigned char reportId;     /* 0 = descriptor has no report IDs */
    unsigned short bitPos;      /* from the first data byte (after the ID byte) */
    unsigned char bitSize;
    unsigned char count;        /* >1 only for array fields */
    unsigned short page, usage; /* variable field: its usage; array: first usage */
    unsigned short usageMax;    /* array field with a usage range: last usage */
    int logMin, logMax;
    bool array;                 /* value = index into usages, not a value */
    bool relative;
};

/* how a parsed field feeds the e7pad_state */
enum Role {
    ROLE_NONE = 0,
    ROLE_LX, ROLE_LY, ROLE_RX, ROLE_RY,
    ROLE_LT, ROLE_RT,
    ROLE_HAT, ROLE_BUTTON, ROLE_DPAD
};

struct Quirk {
    unsigned short vid, pid;
    const char *name;
    unsigned int flags;         /* QUIRK_* */
};
enum {
    QUIRK_SWAP_RIGHT_STICK = 1, /* right stick is Rx/Ry, triggers are Z/Rz */
    QUIRK_INVERT_LY = 2,
    QUIRK_INVERT_RY = 4,
    QUIRK_REPORT_PROTOCOL = 8   /* needs HID SET_PROTOCOL(report) after connect */
};
const Quirk *findQuirk(int vid, int pid);

/* Read motion from an identified Sixaxis/DS3. Report starts at the HID report ID. */
bool decodeSixaxisMotion(const unsigned char *report, int len, e7pad_state *st);
/* DualShock 3 analog L2/R2 pressure into triggers[]. */
bool decodeSixaxisTriggers(const unsigned char *report, int len, e7pad_state *st);
void applyStickResponse(float &x, float &y, float deadzone, float sensitivity);

class HidMap {
public:
    HidMap() { clear(); }
    void clear();
    /* false if nothing usable was found (raw dump only) */
    bool parse(const unsigned char *desc, int len);
    void applyQuirk(const Quirk *q);
    bool valid() const { return nfields > 0; }
    bool usesReportIds() const { return hasIds; }

    /* report = interrupt channel payload without the 0xA1 byte;
     * fills st and dbg, and returns a bit mask of complete stick-axis fields */
    unsigned decode(const unsigned char *report, int len, e7pad_state *st,
                    e7pad_debug *dbg, float deadzone) const;

    int nfields;
    HidField fields[MAX_FIELDS];
    unsigned char role[MAX_FIELDS];
    unsigned int quirkFlags;

private:
    bool hasIds;
    void assignAxes();
    bool reportHasRoles(int id) const;
};

/* a short label for a usage, for the debug view */
void usageName(unsigned short page, unsigned short usage, char *out, int outLen);

/* sample descriptor used by the demo pad: X/Y/Z/Rz, hat, 16 buttons,
 * Brake/Accelerator (the layout most Android-mode pads report) */
extern const unsigned char kDemoDescriptor[];
extern const int kDemoDescriptorLen;

} // namespace e7pad

#endif

/* HID report descriptor parser and report decoder: see e7pad_hid.h. */
#include "e7pad_hid.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace e7pad {

/* Pads whose descriptor needs help. Add entries from the padtest log
 * (it prints vid:pid); the iPega PG-9129 goes here once we have seen it. */
static const Quirk kQuirks[] = {
    { 0, 0, 0, 0 }
};

const Quirk *findQuirk(int vid, int pid)
{
    for (const Quirk *q = kQuirks; q->name; ++q)
        if (q->vid == vid && q->pid == pid) return q;
    return 0;
}

bool decodeSixaxisMotion(const unsigned char *report, int len, e7pad_state *st)
{
    if (len < 49 || report[0] != 0x01) return false;
    // The descriptor exposes these big-endian words as individual bytes.
    for (int axis = 0; axis < 3; ++axis) {
        const unsigned char *p = report + 41 + 2 * axis;
        st->accel[axis] = (p[0] << 8) | p[1];
    }
    st->gyro = (report[47] << 8) | report[48];
    return true;
}

bool decodeSixaxisTriggers(const unsigned char *report, int len, e7pad_state *st)
{
    // Report bytes 18 and 19 hold L2 and R2 pressure, 0..255. The descriptor
    // declares all 39 pressure bytes as generic Pointer usages.
    if (len < 20 || report[0] != 0x01) return false;
    st->triggers[E7PAD_LT] = report[18] / 255.0f;
    st->triggers[E7PAD_RT] = report[19] / 255.0f;
    return true;
}

const unsigned char kDemoDescriptor[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x05,       /* Usage (Game Pad) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x01,       /*   Report ID 1 */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01, 0x29, 0x10, /* Usage 1..16 */
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10,
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x05, 0x01,       /*   Usage Page (Generic Desktop) */
    0x09, 0x39,       /*   Usage (Hat switch) */
    0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65, 0x14,
    0x75, 0x04, 0x95, 0x01,
    0x81, 0x42,       /*   Input (Data,Var,Abs,Null) */
    0x75, 0x04, 0x95, 0x01, 0x81, 0x03, /* 4 bit padding */
    0x65, 0x00,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, /* X Y Z Rz */
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x04,
    0x81, 0x02,
    0x05, 0x02,       /*   Usage Page (Simulation) */
    0x09, 0xC5, 0x09, 0xC4, /* Brake, Accelerator */
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x02,
    0x81, 0x02,
    0xC0              /* End Collection */
};
const int kDemoDescriptorLen = sizeof(kDemoDescriptor);

void usageName(unsigned short page, unsigned short usage, char *out, int n)
{
    static const char *const gd[] = { "X", "Y", "Z", "Rx", "Ry", "Rz", "Slider", "Dial", "Wheel", "Hat" };
    if (page == 0x01 && usage >= 0x30 && usage <= 0x39) { snprintf(out, n, "%s", gd[usage - 0x30]); return; }
    if (page == 0x01 && usage >= 0x90 && usage <= 0x93) {
        static const char *const dp[] = { "DUp", "DDown", "DRight", "DLeft" };
        snprintf(out, n, "%s", dp[usage - 0x90]); return;
    }
    if (page == 0x02 && usage == 0xC4) { snprintf(out, n, "Accel"); return; }
    if (page == 0x02 && usage == 0xC5) { snprintf(out, n, "Brake"); return; }
    if (page == 0x09) { snprintf(out, n, "Btn %d", usage); return; }
    if (page == 0x07) { snprintf(out, n, "Keys"); return; }
    if (page == 0x0C) { snprintf(out, n, "Cons %03X", usage); return; }
    snprintf(out, n, "%02X:%04X", page & 0xFF, usage);
}

void HidMap::clear()
{
    nfields = 0;
    hasIds = false;
    quirkFlags = 0;
    memset(role, 0, sizeof(role));
}

namespace {

unsigned int readU(const unsigned char *p, int size)
{
    unsigned int v = 0;
    for (int i = 0; i < size; ++i) v |= (unsigned int)p[i] << (8 * i);
    return v;
}

int readS(const unsigned char *p, int size)
{
    unsigned int v = readU(p, size);
    if (size == 1) return (signed char)v;
    if (size == 2) return (short)v;
    return (int)v;
}

struct Globals {
    unsigned short page;
    int logMin, maxS;
    unsigned int maxU;
    int size, count, reportId;
};

} // namespace

bool HidMap::parse(const unsigned char *d, int len)
{
    clear();
    Globals g;
    memset(&g, 0, sizeof(g));
    Globals stack[4];
    int sp = 0;
    unsigned int usages[MAX_ARRAY_USAGES];
    int nusages = 0;
    unsigned int umin = 0, umax = 0;
    bool hasMin = false, hasMax = false;
    unsigned short offs[256];
    memset(offs, 0, sizeof(offs));

    int i = 0;
    while (i < len) {
        unsigned char b = d[i++];
        if (b == 0xFE) {                     /* long item: skip */
            if (i + 1 >= len) break;
            i += 2 + d[i];
            continue;
        }
        int size = b & 3; if (size == 3) size = 4;
        int type = (b >> 2) & 3, tag = b >> 4;
        if (i + size > len) break;
        const unsigned char *p = d + i;
        unsigned int u = readU(p, size);
        i += size;

        if (type == 1) {                     /* global */
            switch (tag) {
            case 0: g.page = (unsigned short)u; break;
            case 1: g.logMin = readS(p, size); break;
            case 2: g.maxS = readS(p, size); g.maxU = u; break;
            case 7: g.size = (int)u; break;
            case 8: g.reportId = (int)(u & 0xFF); hasIds = true; break;
            case 9: g.count = (int)u; break;
            case 10: if (sp < 4) stack[sp++] = g; break;
            case 11: if (sp > 0) g = stack[--sp]; break;
            default: break;
            }
        } else if (type == 2) {              /* local */
            unsigned int full = size == 4 ? u : (((unsigned int)g.page << 16) | (u & 0xFFFF));
            if (tag == 0) { if (nusages < MAX_ARRAY_USAGES) usages[nusages++] = full; }
            else if (tag == 1) { umin = full; hasMin = true; }
            else if (tag == 2) { umax = full; hasMax = true; }
        } else if (type == 0) {              /* main */
            if (tag == 0x8) {                /* Input */
                int logMax = (g.logMin >= 0 && g.maxS < g.logMin) ? (int)g.maxU : g.maxS;
                int rid = g.reportId;
                int size1 = g.size, count = g.count;
                if (size1 > 0 && size1 <= 32 && count > 0 && !(u & 1)) {
                    if (u & 2) {             /* variable: one field per value */
                        for (int k = 0; k < count && nfields < MAX_FIELDS; ++k) {
                            unsigned int us;
                            if (nusages) us = usages[k < nusages ? k : nusages - 1];
                            else if (hasMin) {
                                us = umin + k;
                                if (hasMax && us > umax) us = umax;
                            } else us = (unsigned int)g.page << 16;
                            HidField &f = fields[nfields++];
                            f.reportId = (unsigned char)rid;
                            f.bitPos = (unsigned short)(offs[rid] + k * size1);
                            f.bitSize = (unsigned char)size1;
                            f.count = 1;
                            f.page = (unsigned short)(us >> 16);
                            f.usage = (unsigned short)us;
                            f.usageMax = f.usage;
                            f.logMin = g.logMin; f.logMax = logMax;
                            f.array = false;
                            f.relative = (u & 4) != 0;
                        }
                    } else if (nfields < MAX_FIELDS) { /* array: values are usage indices */
                        unsigned int first = hasMin ? umin : (nusages ? usages[0] : (unsigned int)g.page << 16);
                        unsigned int last = hasMax ? umax : (nusages ? usages[nusages - 1] : first);
                        HidField &f = fields[nfields++];
                        f.reportId = (unsigned char)rid;
                        f.bitPos = offs[rid];
                        f.bitSize = (unsigned char)size1;
                        f.count = (unsigned char)(count > 255 ? 255 : count);
                        f.page = (unsigned short)(first >> 16);
                        f.usage = (unsigned short)first;
                        f.usageMax = (unsigned short)last;
                        f.logMin = g.logMin; f.logMax = logMax;
                        f.array = true;
                        f.relative = false;
                    }
                }
                offs[rid] = (unsigned short)(offs[rid] + size1 * count);
            } else if (tag == 0x9 || tag == 0xB) {
                /* Output / Feature: separate report spaces, nothing to do */
            }
            nusages = 0; hasMin = hasMax = false; umin = umax = 0;
        }
    }
    assignAxes();
    return nfields > 0;
}

void HidMap::applyQuirk(const Quirk *q)
{
    quirkFlags = q ? q->flags : 0;
    assignAxes();
}

void HidMap::assignAxes()
{
    int x = -1, y = -1, z = -1, rx = -1, ry = -1, rz = -1, brake = -1, accel = -1;
    for (int i = 0; i < nfields; ++i) {
        const HidField &f = fields[i];
        role[i] = ROLE_NONE;
        if (f.page == 0x09) { role[i] = ROLE_BUTTON; continue; }
        if (f.array) continue;
        if (f.page == 0x01) {
            switch (f.usage) {
            case 0x30: if (x < 0) x = i; break;
            case 0x31: if (y < 0) y = i; break;
            case 0x32: if (z < 0) z = i; break;
            case 0x33: if (rx < 0) rx = i; break;
            case 0x34: if (ry < 0) ry = i; break;
            case 0x35: if (rz < 0) rz = i; break;
            case 0x39: role[i] = ROLE_HAT; break;
            case 0x90: case 0x91: case 0x92: case 0x93: role[i] = ROLE_DPAD; break;
            default: break;
            }
        } else if (f.page == 0x02) {
            if (f.usage == 0xC5 && brake < 0) brake = i;
            if (f.usage == 0xC4 && accel < 0) accel = i;
        }
    }
    int lt = brake, rt = accel, sx = -1, sy = -1;
    if (quirkFlags & QUIRK_SWAP_RIGHT_STICK) {
        sx = rx; sy = ry;
        if (lt < 0) lt = z;
        if (rt < 0) rt = rz;
    } else if (z >= 0 && rz >= 0) {          /* Android / DirectInput style */
        sx = z; sy = rz;
        if (lt < 0) lt = rx;
        if (rt < 0) rt = ry;
    } else if (rx >= 0 && ry >= 0) {         /* XInput style */
        sx = rx; sy = ry;
        if (lt < 0) lt = z;
        if (rt < 0) rt = rz;
    }
    if (x >= 0) role[x] = ROLE_LX;
    if (y >= 0) role[y] = ROLE_LY;
    if (sx >= 0) role[sx] = ROLE_RX;
    if (sy >= 0) role[sy] = ROLE_RY;
    if (lt >= 0) role[lt] = ROLE_LT;
    if (rt >= 0) role[rt] = ROLE_RT;
}

namespace {

int extract(const unsigned char *data, int len, int bitPos, int bitSize, bool sign)
{
    unsigned int v = 0;
    for (int b = 0; b < bitSize; ++b) {
        int bit = bitPos + b, byte = bit >> 3;
        if (byte >= len) break;
        v |= (unsigned int)((data[byte] >> (bit & 7)) & 1) << b;
    }
    if (sign && bitSize < 32 && (v & (1u << (bitSize - 1))))
        v |= ~0u << bitSize;
    return (int)v;
}

float norm(int v, int mn, int mx)
{
    if (mx <= mn) return 0.0f;
    float f = 2.0f * (float)(v - mn) / (float)(mx - mn) - 1.0f;
    return f < -1.0f ? -1.0f : f > 1.0f ? 1.0f : f;
}

float norm01(int v, int mn, int mx)
{
    if (mx <= mn) return 0.0f;
    float f = (float)(v - mn) / (float)(mx - mn);
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

const unsigned int kHatDpad[8] = {
    E7PAD_UP, E7PAD_UP | E7PAD_RIGHT, E7PAD_RIGHT, E7PAD_DOWN | E7PAD_RIGHT,
    E7PAD_DOWN, E7PAD_DOWN | E7PAD_LEFT, E7PAD_LEFT, E7PAD_UP | E7PAD_LEFT
};

void addDebug(e7pad_debug *dbg, const char *name, int raw, int mn, int mx, int kind)
{
    if (!dbg || dbg->nfields >= E7PAD_DEBUG_FIELDS) return;
    e7pad_field &f = dbg->fields[dbg->nfields++];
    snprintf(f.name, sizeof(f.name), "%s", name);
    f.raw = raw; f.min = mn; f.max = mx; f.kind = kind;
}

} // namespace

void applyStickResponse(float &x, float &y, float dz, float sensitivity)
{
    const float magnitude = sqrtf(x * x + y * y);
    if (magnitude <= dz) { x = y = 0.0f; return; }
    const float travel = (magnitude - dz) / (1.0f - dz);
    // Keep full throw available even at low sensitivity, including for ports
    // that turn stick directions into digital buttons.
    const float unitTravel = travel < 1.0f ? travel : 1.0f;
    const float gain = sensitivity / (1.0f + (sensitivity - 1.0f) * unitTravel);
    const float scale = travel * gain / magnitude;
    x *= scale;
    y *= scale;
    x = x < -1.0f ? -1.0f : x > 1.0f ? 1.0f : x;
    y = y < -1.0f ? -1.0f : y > 1.0f ? 1.0f : y;
}

bool HidMap::reportHasRoles(int id) const
{
    for (int i = 0; i < nfields; ++i)
        if (fields[i].reportId == id && role[i] != ROLE_NONE) return true;
    return false;
}

unsigned HidMap::decode(const unsigned char *report, int len, e7pad_state *st,
                       e7pad_debug *dbg, float dz) const
{
    int id = 0;
    const unsigned char *data = report;
    if (hasIds) {
        if (len < 1) return 0;
        id = report[0]; data++; len--;
    }
    /* DualShock 4 full report (0x11, sent after GET_REPORT feature 0x02): two
     * extra bytes, then the same layout as report 0x01. Its descriptor
     * declares 0x11 as vendor bytes, so read it through the 0x01 fields. */
    if (hasIds && id == 0x11 && len >= 3 && !reportHasRoles(0x11) && reportHasRoles(0x01)) {
        id = 0x01; data += 2; len -= 2;
    }
    bool any = false;
    for (int i = 0; i < nfields; ++i) if (fields[i].reportId == id) { any = true; break; }
    if (!any) return 0;                      /* another report (battery, vendor...): keep state */

    st->buttons = 0; st->dpad = 0; st->hat = -1;
    for (int a = 0; a < E7PAD_AXES; ++a) st->axes[a] = 0.0f;
    st->triggers[0] = st->triggers[1] = 0.0f;
    if (dbg) dbg->nfields = 0;

    unsigned int btnBits = 0, stickAxes = 0; int btnLo = 99, btnHi = 0;
    for (int i = 0; i < nfields; ++i) {
        const HidField &f = fields[i];
        if (f.reportId != id) continue;
        bool sign = f.logMin < 0;
        if (f.array) {
            for (int k = 0; k < f.count; ++k) {
                int v = extract(data, len, f.bitPos + k * f.bitSize, f.bitSize, sign);
                if (v < f.logMin || v > f.logMax) continue;
                int us = f.usage + (v - f.logMin);
                if (us > f.usageMax || us == 0) continue;
                if (f.page == 0x09 && us <= 32) btnBits |= 1u << (us - 1);
                if (f.page == 0x07) {        /* keyboard-mode pads: arrows -> D-pad */
                    if (us == 0x52) st->dpad |= E7PAD_UP;
                    if (us == 0x51) st->dpad |= E7PAD_DOWN;
                    if (us == 0x50) st->dpad |= E7PAD_LEFT;
                    if (us == 0x4F) st->dpad |= E7PAD_RIGHT;
                }
                if (dbg) {
                    char nm[12]; usageName(f.page, (unsigned short)us, nm, sizeof(nm));
                    addDebug(dbg, nm, v, f.logMin, f.logMax, 3);
                }
            }
            if (f.page == 0x09) { if (f.usage < btnLo) btnLo = f.usage; if (f.usageMax > btnHi) btnHi = f.usageMax; }
            continue;
        }
        int v = extract(data, len, f.bitPos, f.bitSize, sign);
        switch (role[i]) {
        case ROLE_BUTTON:
            if (f.usage >= 1 && f.usage <= 32) {
                if (v) btnBits |= 1u << (f.usage - 1);
                if (f.usage < btnLo) btnLo = f.usage;
                if (f.usage > btnHi) btnHi = f.usage;
            }
            continue;                        /* summarised below */
        case ROLE_HAT: {
            int n = f.logMax - f.logMin + 1;
            if (v >= f.logMin && v <= f.logMax && (n == 8 || n == 4)) {
                int dir = (v - f.logMin) * (n == 4 ? 2 : 1);
                st->hat = dir;
                st->dpad |= kHatDpad[dir];
            }
            addDebug(dbg, "Hat", v, f.logMin, f.logMax, 1);
            continue;
        }
        case ROLE_DPAD:
            if (v) st->dpad |= f.usage == 0x90 ? E7PAD_UP : f.usage == 0x91 ? E7PAD_DOWN
                             : f.usage == 0x92 ? E7PAD_RIGHT : E7PAD_LEFT;
            break;
        case ROLE_LX: case ROLE_LY: case ROLE_RX: case ROLE_RY:
            if (f.bitPos + f.bitSize <= len * 8 && f.logMax > f.logMin) {
                const int axis = role[i] - ROLE_LX;
                st->axes[axis] = norm(v, f.logMin, f.logMax);
                stickAxes |= 1u << axis;
            }
            break;
        case ROLE_LT: st->triggers[E7PAD_LT] = norm01(v, f.logMin, f.logMax); break;
        case ROLE_RT: st->triggers[E7PAD_RT] = norm01(v, f.logMin, f.logMax); break;
        default: break;
        }
        if (dbg) {
            char nm[12]; usageName(f.page, f.usage, nm, sizeof(nm));
            addDebug(dbg, nm, v, f.logMin, f.logMax, role[i] == ROLE_NONE ? 3 : 0);
        }
    }
    if (quirkFlags & QUIRK_INVERT_LY) st->axes[E7PAD_LY] = -st->axes[E7PAD_LY];
    if (quirkFlags & QUIRK_INVERT_RY) st->axes[E7PAD_RY] = -st->axes[E7PAD_RY];
    if (dz > 0) {
        applyStickResponse(st->axes[E7PAD_LX], st->axes[E7PAD_LY], dz, 1.0f);
        applyStickResponse(st->axes[E7PAD_RX], st->axes[E7PAD_RY], dz, 1.0f);
    }
    st->buttons = btnBits;
    if (btnHi > 0 && dbg) {
        char nm[24]; snprintf(nm, sizeof(nm), "Btn %d-%d", btnLo, btnHi);
        addDebug(dbg, nm, (int)btnBits, 0, 0, 2);
    }
    return stickAxes;
}

} // namespace e7pad

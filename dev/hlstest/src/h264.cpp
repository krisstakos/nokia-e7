#include "h264.h"

QList<QByteArray> splitAnnexB(const QByteArray &au)
{
    QList<QByteArray> out;
    const unsigned char *p = (const unsigned char *)au.constData();
    const int n = au.size();
    int start = -1;
    int i = 0;
    while (i + 2 < n) {
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
            if (start >= 0) {
                int end = i;
                while (end > start && p[end - 1] == 0) --end;   // trailing zeros / 4-byte start code
                if (end > start) out.append(au.mid(start, end - start));
            }
            i += 3;
            start = i;
        } else {
            ++i;
        }
    }
    if (start >= 0 && start < n) out.append(au.mid(start));
    return out;
}

namespace {
class Bits {
public:
    explicit Bits(const QByteArray &d) : m_d(d), m_pos(0) {}
    bool more() const { return m_pos < m_d.size() * 8; }
    unsigned u(int n) {
        unsigned v = 0;
        for (int i = 0; i < n; ++i) {
            int byte = m_pos >> 3;
            unsigned bit = byte < m_d.size() ? (((unsigned char)m_d.at(byte)) >> (7 - (m_pos & 7))) & 1 : 0;
            v = (v << 1) | bit;
            ++m_pos;
        }
        return v;
    }
    unsigned ue() {
        int zeros = 0;
        while (more() && u(1) == 0 && zeros < 32) ++zeros;
        if (zeros == 0) return 0;
        return (1u << zeros) - 1 + u(zeros);
    }
    int se() { unsigned k = ue(); return (k & 1) ? (int)((k + 1) / 2) : -(int)(k / 2); }
private:
    QByteArray m_d;
    int m_pos;
};

void skipScalingList(Bits &b, int size)
{
    int last = 8, next = 8;
    for (int j = 0; j < size; ++j) {
        if (next != 0) next = (last + b.se() + 256) % 256;
        last = next == 0 ? last : next;
    }
}
}

SpsInfo parseSps(const QByteArray &nal)
{
    SpsInfo s;
    if (nal.size() < 4 || (nal.at(0) & 0x1F) != 7) return s;
    QByteArray rbsp;                                    // drop emulation-prevention bytes
    rbsp.reserve(nal.size());
    int zeros = 0;
    for (int i = 1; i < nal.size(); ++i) {
        unsigned char c = (unsigned char)nal.at(i);
        if (zeros >= 2 && c == 3) { zeros = 0; continue; }
        zeros = c == 0 ? zeros + 1 : 0;
        rbsp.append((char)c);
    }
    Bits b(rbsp);
    s.profile = b.u(8);
    s.constraints = b.u(8);
    s.level = b.u(8);
    b.ue();                                             // sps id
    const int p = s.profile;
    if (p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 ||
        p == 118 || p == 128 || p == 138 || p == 139 || p == 134 || p == 135) {
        s.chromaFormat = b.ue();
        if (s.chromaFormat == 3) b.u(1);
        s.bitDepth = 8 + b.ue();
        b.ue();
        b.u(1);
        if (b.u(1)) {
            int lists = s.chromaFormat != 3 ? 8 : 12;
            for (int i = 0; i < lists; ++i)
                if (b.u(1)) skipScalingList(b, i < 6 ? 16 : 64);
        }
    }
    b.ue();                                             // log2_max_frame_num
    unsigned pocType = b.ue();
    if (pocType == 0) {
        b.ue();
    } else if (pocType == 1) {
        b.u(1); b.se(); b.se();
        unsigned n = b.ue();
        for (unsigned i = 0; i < n && i < 256; ++i) b.se();
    }
    s.refFrames = b.ue();
    b.u(1);
    unsigned wMbs = b.ue() + 1;
    unsigned hMap = b.ue() + 1;
    unsigned frameMbsOnly = b.u(1);
    if (!frameMbsOnly) b.u(1);
    b.u(1);
    unsigned cl = 0, cr = 0, ct = 0, cb = 0;
    if (b.u(1)) { cl = b.ue(); cr = b.ue(); ct = b.ue(); cb = b.ue(); }
    int cropX = s.chromaFormat == 0 ? 1 : (s.chromaFormat == 3 ? 1 : 2);
    int cropY = (s.chromaFormat == 1 ? 2 : 1) * (2 - frameMbsOnly);
    s.width = wMbs * 16 - cropX * (cl + cr);
    s.height = (2 - frameMbsOnly) * hMap * 16 - cropY * (ct + cb);
    s.interlaced = !frameMbsOnly;
    s.valid = s.width > 0 && s.height > 0;
    return s;
}

QString SpsInfo::profileName() const
{
    switch (profile) {
    case 66: return (constraints & 0x40) ? "Constrained Baseline" : "Baseline";
    case 77: return "Main";
    case 88: return "Extended";
    case 100: return "High";
    case 110: return "High 10";
    case 122: return "High 4:2:2";
    case 244: return "High 4:4:4";
    default: return QString("profile %1").arg(profile);
    }
}

QString SpsInfo::describe() const
{
    if (!valid) return "unparsed SPS";
    return QString("H.264 %1@%2.%3 %4x%5 %6, %7 ref%8%9")
        .arg(profileName()).arg(level / 10).arg(level % 10)
        .arg(width).arg(height)
        .arg(interlaced ? "INTERLACED" : "progressive")
        .arg(refFrames).arg(refFrames == 1 ? "" : "s")
        .arg(bitDepth != 8 ? QString(", %1-bit").arg(bitDepth) : QString());
}

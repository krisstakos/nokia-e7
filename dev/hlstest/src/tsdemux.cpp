#include "tsdemux.h"

static const int TS = 188;

void TsDemuxer::reset()
{
    m_rest.clear();
    m_pmtPid = m_videoPid = m_audioPid = -1;
    m_videoType = m_audioType = 0;
    m_video.data.clear(); m_video.active = false;
    m_audio.data.clear(); m_audio.active = false;
    m_lastVideoPts = m_lastAudioPts = -1;
    m_packets = m_syncErrors = 0;
}

void TsDemuxer::feed(const QByteArray &in)
{
    QByteArray buf = m_rest.isEmpty() ? in : m_rest + in;
    m_rest.clear();
    const unsigned char *p = (const unsigned char *)buf.constData();
    const int n = buf.size();
    int i = 0;
    while (i + TS <= n) {
        if (p[i] != 0x47) {                       // lost sync: find the next packet start
            ++m_syncErrors;
            ++i;
            while (i + TS <= n && !(p[i] == 0x47 && (i + TS >= n || p[i + TS] == 0x47))) ++i;
            continue;
        }
        packet(p + i);
        i += TS;
    }
    if (i < n) m_rest = buf.mid(i);
}

void TsDemuxer::flush()
{
    emitPes(m_video, true);
    emitPes(m_audio, false);
}

void TsDemuxer::packet(const unsigned char *p)
{
    ++m_packets;
    const int pid = ((p[1] & 0x1F) << 8) | p[2];
    const bool pusi = p[1] & 0x40;
    const int afc = (p[3] >> 4) & 3;
    if (!(afc & 1)) return;                       // no payload
    int off = 4;
    if (afc & 2) off += 1 + p[4];
    if (off >= TS) return;
    const unsigned char *d = p + off;
    const int len = TS - off;

    if (pid == 0) {
        if (pusi) parsePat(d, len);
        return;
    }
    if (pid == m_pmtPid) {
        if (pusi) parsePmt(d, len);
        return;
    }
    Pes *pes = 0;
    bool video = false;
    if (pid == m_videoPid) { pes = &m_video; video = true; }
    else if (pid == m_audioPid) pes = &m_audio;
    else return;

    if (pusi) {
        emitPes(*pes, video);
        pes->active = true;
    }
    if (pes->active) pes->data.append((const char *)d, len);
}

void TsDemuxer::parsePat(const unsigned char *d, int n)
{
    int p = 1 + d[0];                             // pointer_field
    if (p + 8 > n || d[p] != 0x00) return;
    int sectionLen = ((d[p + 1] & 0x0F) << 8) | d[p + 2];
    int end = qMin(n, p + 3 + sectionLen - 4);
    for (int i = p + 8; i + 4 <= end; i += 4) {
        int program = (d[i] << 8) | d[i + 1];
        int pid = ((d[i + 2] & 0x1F) << 8) | d[i + 3];
        if (program != 0) { m_pmtPid = pid; return; }
    }
}

static int audioRank(int type)
{
    switch (type) {
    case 0x0F: return 4;   // AAC ADTS
    case 0x11: return 3;   // AAC LATM
    case 0x03: case 0x04: return 2;   // MPEG-1/2 audio
    case 0x81: case 0x87: return 1;   // AC-3 / E-AC-3
    default: return 0;
    }
}

void TsDemuxer::parsePmt(const unsigned char *d, int n)
{
    int p = 1 + d[0];
    if (p + 12 > n || d[p] != 0x02) return;
    int sectionLen = ((d[p + 1] & 0x0F) << 8) | d[p + 2];
    int end = qMin(n, p + 3 + sectionLen - 4);
    int progInfoLen = ((d[p + 10] & 0x0F) << 8) | d[p + 11];
    int vPid = -1, vType = 0, aPid = -1, aType = 0;
    for (int i = p + 12 + progInfoLen; i + 5 <= end;) {
        int type = d[i];
        int pid = ((d[i + 1] & 0x1F) << 8) | d[i + 2];
        int esLen = ((d[i + 3] & 0x0F) << 8) | d[i + 4];
        if ((type == 0x1B || type == 0x24 || type == 0x02) && vPid < 0) { vPid = pid; vType = type; }
        if (audioRank(type) > audioRank(aType)) { aPid = pid; aType = type; }
        i += 5 + esLen;
    }
    if (vPid != m_videoPid || aPid != m_audioPid) {
        m_videoPid = vPid; m_videoType = vType;
        m_audioPid = aPid; m_audioType = aType;
        m_video.data.clear(); m_video.active = false;
        m_audio.data.clear(); m_audio.active = false;
        m_sink->tsProgram(vType, aType);
    }
}

static qint64 readTs(const unsigned char *b)
{
    return ((qint64)((b[0] >> 1) & 0x07) << 30) | ((qint64)b[1] << 22) |
           ((qint64)(b[2] >> 1) << 15) | ((qint64)b[3] << 7) | (qint64)(b[4] >> 1);
}

void TsDemuxer::emitPes(Pes &pes, bool video)
{
    if (!pes.active || pes.data.size() < 9) { pes.data.clear(); pes.active = false; return; }
    const unsigned char *b = (const unsigned char *)pes.data.constData();
    const int n = pes.data.size();
    if (b[0] != 0 || b[1] != 0 || b[2] != 1) { pes.data.clear(); pes.active = false; return; }
    const int flags = b[7] >> 6;
    const int hdr = 9 + b[8];
    if (hdr > n) { pes.data.clear(); pes.active = false; return; }
    qint64 &last = video ? m_lastVideoPts : m_lastAudioPts;
    qint64 pts = last, dts;
    if ((flags & 2) && n >= 14) pts = readTs(b + 9);
    dts = pts;
    if (flags == 3 && n >= 19) dts = readTs(b + 14);
    last = pts;
    if (pts >= 0) {
        QByteArray payload = pes.data.mid(hdr);
        if (video) m_sink->tsVideo(pts, dts, payload);
        else m_sink->tsAudio(pts, payload, m_audioType);
    }
    pes.data.clear();
    pes.active = false;
}

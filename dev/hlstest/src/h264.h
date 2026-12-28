#ifndef H264_H
#define H264_H

#include <QByteArray>
#include <QList>
#include <QString>

// NAL units of an Annex-B access unit, start codes removed.
QList<QByteArray> splitAnnexB(const QByteArray &au);

struct SpsInfo {
    bool valid;
    int profile, constraints, level;
    int width, height;
    bool interlaced;
    int chromaFormat, bitDepth, refFrames;
    SpsInfo() : valid(false), profile(0), constraints(0), level(0), width(0), height(0),
                interlaced(false), chromaFormat(1), bitDepth(8), refFrames(0) {}
    QString profileName() const;
    QString describe() const;     // "High@3.1 1280x720 progressive, 4 refs"
};

SpsInfo parseSps(const QByteArray &nal);   // nal includes the 1-byte NAL header

#endif

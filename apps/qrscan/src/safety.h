#ifndef QRSCAN_SAFETY_H
#define QRSCAN_SAFETY_H

#include <QString>

// Field diagnostics for camera features we can't test off the phone.
//
// qrLog(): a line in qrscan-log.txt on the phone's mass memory (E:), readable
// over USB. Started fresh at each launch.
//
// Crash guard: before a risky step, guardBegin("video") notes it in the
// settings; guardEnd("video") clears it once the step proved itself. If the
// app dies in between, the next launch finds the note (safetyStartup) and
// switches that feature off for good: guardDisabled("video").
void qrLog(const QString &line);
void safetyStartup();
void guardBegin(const char *step);
void guardEnd(const char *step);
bool guardDisabled(const char *step);
QString guardSummary();   // "video off" etc. for the info line; empty when all on

#endif

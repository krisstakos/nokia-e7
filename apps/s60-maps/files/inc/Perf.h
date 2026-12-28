/*
 * Perf.h
 *
 * e7 branch: on-device measurements, off unless E:\data\S60Maps\perf.on
 * exists. Shows a small readout on the map and appends a line every 5 s
 * to E:\data\S60Maps\perf.log:
 *   frames per second, CPU draw / GPU submit / swap times,
 *   tile decodes (disk, download) and GPU uploads,
 *   the longest the UI thread was blocked (heartbeat gaps),
 *   GPS fix interval, heap in use.
 */

#ifndef PERF_H_
#define PERF_H_

#include <e32base.h>

class RFs;

class Perf
	{
public:
	static void InitL(RFs &aFs);	// once, at start-up
	static void Close();
	static inline TBool On() { return iOn; }
	static TUint32 NowUs();
	static inline TInt Since(TUint32 aStartUs) { return (TInt) (NowUs() - aStartUs); }

	static void Frame(TInt aDrawUs, TInt aGlUs);
	static void Swap(TInt aUs);
	static void Decode(TInt aUs, TBool aFromDisk);
	static void Upload(TInt aUs);
	static void Fix(TInt aIntervalMs);
	static void Note(const TDesC8& aText); // a log line now
	static void Mode(TInt aBits); // what the frames showed (see the log legend)
	// Readout for the screen (3 lines)
	static const TDesC& Line(TInt aIdx);

private:
	static TBool iOn;
	};

#endif /* PERF_H_ */

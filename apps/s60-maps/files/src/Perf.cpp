/*
 * Perf.cpp
 *
 * e7 branch: see Perf.h
 */

#include "Perf.h"
#include <f32file.h>
#include <hal.h>

_LIT(KPerfOn, "e:\\data\\S60Maps\\perf.on");
_LIT(KPerfLog, "e:\\data\\S60Maps\\perf.log");
const TInt KBeatUs = 20000;		// heartbeat: catches the UI thread blocked
const TInt KReportUs = 5000000;	// a log line (and a new window) every 5 s

TBool Perf::iOn = EFalse;

namespace
	{
	struct TWindow
		{
		TInt iFrames;
		TInt64 iDrawSum, iGlSum, iSwapSum;
		TInt iDrawMax, iGlMax, iSwapMax, iSwaps;
		TInt iFrameGapMax;
		TInt iGap40, iGap80, iGap200; // frames after a gap of <40, 40-80, 80-200 ms
		TInt iDiskN, iNetN;
		TInt64 iDiskSum, iNetSum;
		TInt iDiskMax, iNetMax;
		TInt iUpN;
		TInt64 iUpSum;
		TInt iUpMax;
		TInt iBeatGapMax, iStalls100, iStalls250;
		TInt iMode;
		};

	class CPerfState : public CBase
		{
	public:
		RFs* iFs;
		CPeriodic* iBeat;
		TUint32 iFreq;
		TUint32 iLastBeat, iWindowStart, iLastFrame;
		TWindow iW;
		TInt iFixMs;
		TBuf<112> iLines[3];
		~CPerfState() { delete iBeat; }
		};

	CPerfState* gState = NULL;

	TInt Avg(TInt64 aSum, TInt aN) { return aN ? (TInt) (aSum / aN) : 0; }

	void Report()
		{
		CPerfState& s = *gState;
		TWindow& w = s.iW;
		const TInt winMs = (TInt) ((Perf::NowUs() - s.iWindowStart) / 1000);
		const TInt fps10 = winMs > 0 ? (TInt) ((TInt64) w.iFrames * 10000 / winMs) : 0;
		TInt heap = 0;
		User::AllocSize(heap);
		s.iLines[0].Format(_L("fps %d.%d draw %d/%dms gl %d/%d swap %d/%d gap %d"),
				fps10 / 10, fps10 % 10,
				Avg(w.iDrawSum, w.iFrames) / 1000, w.iDrawMax / 1000,
				Avg(w.iGlSum, w.iFrames) / 1000, w.iGlMax / 1000,
				Avg(w.iSwapSum, w.iSwaps) / 1000, w.iSwapMax / 1000,
				w.iFrameGapMax / 1000);
		TBuf<8> mode;
		mode.Append(w.iMode & 1 ? 'N' : '-'); // navigating
		mode.Append(w.iMode & 2 ? 'F' : '-'); // following the position
		mode.Append(w.iMode & 4 ? 'H' : '-'); // heading up
		mode.Append(w.iMode & 8 ? 'R' : '-'); // map turned (rotation)
		s.iLines[1].Format(_L("%S dec disk %d %d/%dms net %d %d/%d up %d %d/%dms"), &mode,
				w.iDiskN, Avg(w.iDiskSum, w.iDiskN) / 1000, w.iDiskMax / 1000,
				w.iNetN, Avg(w.iNetSum, w.iNetN) / 1000, w.iNetMax / 1000,
				w.iUpN, Avg(w.iUpSum, w.iUpN) / 1000, w.iUpMax / 1000);
		s.iLines[2].Format(_L("gaps <40:%d <80:%d <200:%d block %dms >100:%d >250:%d fix %d heap %dK"),
				w.iGap40, w.iGap80, w.iGap200,
				w.iBeatGapMax / 1000, w.iStalls100, w.iStalls250, s.iFixMs, heap / 1024);

		RFile f;
		if (f.Open(*s.iFs, KPerfLog, EFileWrite | EFileShareAny) == KErrNone)
			{
			TInt pos = 0;
			f.Seek(ESeekEnd, pos);
			TTime now;
			now.HomeTime();
			TBuf<16> clock;
			TRAP_IGNORE(now.FormatL(clock, _L("%H%:1%T%:2%S")));
			TBuf8<400> line;
			line.Copy(clock);
			for (TInt i = 0; i < 3; i++)
				{
				line.Append(_L8(" | "));
				TBuf8<112> l;
				l.Copy(s.iLines[i]);
				line.Append(l);
				}
			line.Append(_L8("\r\n"));
			f.Write(line);
			f.Close();
			}
		Mem::FillZ(&w, sizeof(w));
		s.iWindowStart = Perf::NowUs();
		}

	TInt OnBeat(TAny*)
		{
		CPerfState& s = *gState;
		const TUint32 now = Perf::NowUs();
		const TInt gap = (TInt) (now - s.iLastBeat);
		s.iLastBeat = now;
		TWindow& w = s.iW;
		if (gap > w.iBeatGapMax)
			w.iBeatGapMax = gap;
		if (gap > 100000)
			w.iStalls100++;
		if (gap > 250000)
			w.iStalls250++;
		if ((TInt) (now - s.iWindowStart) >= KReportUs)
			Report();
		return ETrue;
		}
	}

void Perf::InitL(RFs &aFs)
	{
	TEntry e;
	if (aFs.Entry(KPerfOn, e) != KErrNone)
		return;
	gState = new (ELeave) CPerfState;
	gState->iFs = &aFs;
	TInt freq = 0;
	if (HAL::Get(HAL::EFastCounterFrequency, freq) != KErrNone || freq <= 0)
		freq = 1000;
	gState->iFreq = (TUint32) freq;
	iOn = ETrue;
	gState->iLastBeat = gState->iWindowStart = gState->iLastFrame = NowUs();
	// a new log for each start, with what the counter is
	RFile f;
	if (f.Replace(aFs, KPerfLog, EFileWrite | EFileShareAny) == KErrNone)
		{
		TBuf8<96> head;
		head.Format(_L8("S60Maps perf log, %d Hz, 5 s windows, avg/max; mode N=nav F=follow H=heading up R=rotated\r\n"), freq);
		f.Write(head);
		f.Close();
		}
	gState->iBeat = CPeriodic::NewL(CActive::EPriorityHigh);
	gState->iBeat->Start(KBeatUs, KBeatUs, TCallBack(OnBeat, NULL));
	for (TInt i = 0; i < 3; i++)
		gState->iLines[i].Copy(_L("perf: measuring..."));
	}

void Perf::Close()
	{
	delete gState;
	gState = NULL;
	iOn = EFalse;
	}

TUint32 Perf::NowUs()
	{
	if (!gState)
		return 0;
	const TUint32 c = User::FastCounter();
	// (wraps: callers only subtract)
	return (TUint32) ((TUint64) c * 1000000 / gState->iFreq);
	}

void Perf::Frame(TInt aDrawUs, TInt aGlUs)
	{
	if (!iOn)
		return;
	TWindow& w = gState->iW;
	w.iFrames++;
	w.iDrawSum += aDrawUs;
	w.iGlSum += aGlUs;
	if (aDrawUs > w.iDrawMax) w.iDrawMax = aDrawUs;
	if (aGlUs > w.iGlMax) w.iGlMax = aGlUs;
	const TUint32 now = NowUs();
	const TInt gap = (TInt) (now - gState->iLastFrame);
	gState->iLastFrame = now;
	if (gap < 1000000 && gap > w.iFrameGapMax) // (not counting idle pauses)
		w.iFrameGapMax = gap;
	// smoothness while something moves: how long each frame waited
	if (gap < 40000) w.iGap40++;
	else if (gap < 80000) w.iGap80++;
	else if (gap < 200000) w.iGap200++;
	}

void Perf::Swap(TInt aUs)
	{
	if (!iOn)
		return;
	TWindow& w = gState->iW;
	w.iSwaps++;
	w.iSwapSum += aUs;
	if (aUs > w.iSwapMax) w.iSwapMax = aUs;
	}

void Perf::Decode(TInt aUs, TBool aFromDisk)
	{
	if (!iOn)
		return;
	TWindow& w = gState->iW;
	if (aFromDisk)
		{
		w.iDiskN++;
		w.iDiskSum += aUs;
		if (aUs > w.iDiskMax) w.iDiskMax = aUs;
		}
	else
		{
		w.iNetN++;
		w.iNetSum += aUs;
		if (aUs > w.iNetMax) w.iNetMax = aUs;
		}
	}

void Perf::Upload(TInt aUs)
	{
	if (!iOn)
		return;
	TWindow& w = gState->iW;
	w.iUpN++;
	w.iUpSum += aUs;
	if (aUs > w.iUpMax) w.iUpMax = aUs;
	}

void Perf::Fix(TInt aIntervalMs)
	{
	if (iOn)
		gState->iFixMs = aIntervalMs;
	}

const TDesC& Perf::Line(TInt aIdx)
	{
	if (!gState || aIdx < 0 || aIdx > 2)
		return KNullDesC;
	return gState->iLines[aIdx];
	}

void Perf::Note(const TDesC8& aText)
	{
	if (!iOn)
		return;
	RFile f;
	if (f.Open(*gState->iFs, KPerfLog, EFileWrite | EFileShareAny) != KErrNone)
		return;
	TInt pos = 0;
	f.Seek(ESeekEnd, pos);
	TTime now;
	now.HomeTime();
	TBuf<16> clock;
	TRAP_IGNORE(now.FormatL(clock, _L("%H%:1%T%:2%S")));
	TBuf8<160> line;
	line.Copy(clock);
	line.Append(_L8(" * "));
	line.Append(aText.Left(120));
	line.Append(_L8("\r\n"));
	f.Write(line);
	f.Close();
	}

void Perf::Mode(TInt aBits)
	{
	if (iOn)
		gState->iW.iMode |= aBits;
	}

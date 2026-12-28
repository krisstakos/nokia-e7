/*
 * TileDecodeWorker.h
 *
 * e7 branch: one long-lived thread that decodes cached tiles (PNG/JPEG)
 * into bitmaps, so the map keeps moving while a tile decodes (50-150 ms
 * each on the E7, measured). The ICL's own thread option starts a thread
 * for every tile and kept the UI blocked up to ~0.5 s.
 */

#ifndef TILEDECODEWORKER_H_
#define TILEDECODEWORKER_H_

#include <e32base.h>

class CTileDecodeWorker : public CBase
	{
public:
	static CTileDecodeWorker* NewL();
	~CTileDecodeWorker(); // waits for a running decode

	// Decodes aData (kept alive by the caller until aStatus completes) into
	// the bitmap with aBitmapHandle; completes aStatus in this thread.
	// One at a time.
	void Decode(const TDesC8 &aData, const TDesC8 &aMime, TInt aBitmapHandle,
			TRequestStatus &aStatus);
	// Blocks until the running decode (if any) is done
	void WaitIdle();
	inline TBool IsBusy() const { return iBusy; }

	// thread side
	struct TJob
		{
		const TDesC8* iData;
		TPtrC8 iMime;
		TInt iBitmapHandle;
		TRequestStatus* iStatus;
		TThreadId iClient;
		TBool iStop;
		};

private:
	void ConstructL();
	static TInt ThreadFunction(TAny* aSelf);
	void RunThreadL();

	RThread iThread;
	RSemaphore iWake;	// main -> worker: a job (or stop)
	RSemaphore iDone;	// worker -> main: the job finished (for WaitIdle)
	TJob iJob;
	TBool iBusy;
	TBool iRunning;
	};

#endif /* TILEDECODEWORKER_H_ */

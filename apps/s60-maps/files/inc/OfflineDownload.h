/*
 * OfflineDownload.h
 *
 * e7 branch: downloads the map tiles of an area (several zoom levels) into
 * the tile disk cache, for using the map without a data connection. One
 * request at a time; tiles already in the cache are skipped. The files are
 * saved as they come, not decoded.
 */

#ifndef OFFLINEDOWNLOAD_H_
#define OFFLINEDOWNLOAD_H_

#include <e32base.h>
#include <f32file.h>
#include "HTTPClient2.h"
#include "MapMath.h"

class TTileProvider;
class CTileDiskCache;

class MOfflineDownloadObserver
	{
public:
	virtual void OnOfflineProgress(TInt aDone, TInt aTotal) = 0;
	// aError: KErrNone, KErrCancel (Stop) or why it gave up (no network)
	virtual void OnOfflineFinished(TInt aError, TInt aDone, TInt aFailed) = 0;
	};

class CTileOfflineDownloader : public CActive, public MHTTPClientObserver
	{
public:
	// The area: projection pixels at aZoom (aTl..aBr)
	class TArea
		{
	public:
		TPoint iTl, iBr;
		TZoom iZoom;
		};
	static CTileOfflineDownloader* NewL(MOfflineDownloadObserver &aObserver, RFs &aFs,
			RSocketServ &aSockServ, RConnection &aConn);
	~CTileOfflineDownloader();
	// Tiles of the area from aFrom to aTo zoom
	static TInt CountTiles(const TArea &aArea, TZoom aFrom, TZoom aTo);
	// aProvider and aCache must stay until it is done or stopped
	void StartL(TTileProvider* aProvider, CTileDiskCache* aCache,
			const TArea &aArea, TZoom aFrom, TZoom aTo);
	void Stop(); // no callbacks
	inline TBool IsRunning() const { return iRunning; }

private:
	CTileOfflineDownloader(MOfflineDownloadObserver &aObserver, RFs &aFs);
	void ConstructL(RSocketServ &aSockServ, RConnection &aConn);
	static void TileRange(const TArea &aArea, TZoom aZ, TInt &aX0, TInt &aY0, TInt &aX1, TInt &aY1);
	TBool NextTile(TTile &aTile); // EFalse: all done
	static TInt OnStep(TAny* aSelf);
	void StepL();
	void TileDone(TBool aOk);
	void ScheduleStep(TInt aDelayUs); // (restarts the timer: never twice)
	TBool iSending; // inside GetL: its own cancel callback is not a result
	TInt iLogged;   // log notes for the first tiles
	void Finish(TInt aError);
	void SaveL(const TTile &aTile, const TDesC8 &aData);

	// From MHTTPClientObserver
	void OnHTTPResponseDataChunkRecieved(const RHTTPTransaction aTransaction,
			const TDesC8 &aDataChunk, TInt anOverallDataSize, TBool anIsLastChunk);
	void OnHTTPResponse(const RHTTPTransaction aTransaction);
	void OnHTTPError(TInt aError, const RHTTPTransaction aTransaction);
	void OnHTTPHeadersRecieved(const RHTTPTransaction aTransaction);

	MOfflineDownloadObserver &iObserver;
	RFs &iFs;
	RConnection *iConn; // started here without blocking: its sync Start froze the app
	TBool iConnecting;
	void RunL(); // the connection is up (or not)
	void DoCancel();
	CHTTPClient2* iHttp;
	CPeriodic* iStepTimer;	// the next request starts from here, never from a callback
	TTileProvider* iProvider;
	CTileDiskCache* iCache;
	TArea iArea;
	TZoom iFrom, iTo;
	TInt iZ, iX, iY, iX0, iY0, iX1, iY1; // the walk
	TBool iStarted;
	TTile iTile;			// being downloaded
	TBool iBusy;			// a request runs
	TBool iBadStatus;
	RBuf8 iData;
	TInt iDone, iTotal, iFailed, iErrorsInRow;
	TBool iRunning;
	};

#endif /* OFFLINEDOWNLOAD_H_ */

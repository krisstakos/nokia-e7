/*
 * OfflineDownload.cpp
 *
 * e7 branch: see OfflineDownload.h
 */

#include "OfflineDownload.h"
#include "Map.h"
#include <bautils.h>
#include "Perf.h"
#include "S60MapsAppUi.h"
#include <eikenv.h>

const TInt KMaxErrorsInRow = 12; // then the network is gone: stop
const TInt KChecksPerStep = 24;  // cached tiles looked up per step (file server calls)

CTileOfflineDownloader* CTileOfflineDownloader::NewL(MOfflineDownloadObserver &aObserver,
		RFs &aFs, RSocketServ &aSockServ, RConnection &aConn)
	{
	CTileOfflineDownloader* self = new (ELeave) CTileOfflineDownloader(aObserver, aFs);
	CleanupStack::PushL(self);
	self->ConstructL(aSockServ, aConn);
	CleanupStack::Pop(self);
	return self;
	}

CTileOfflineDownloader::CTileOfflineDownloader(MOfflineDownloadObserver &aObserver, RFs &aFs) :
		CActive(EPriorityStandard),
		iObserver(aObserver),
		iFs(aFs)
	{
	CActiveScheduler::Add(this);
	}

void CTileOfflineDownloader::ConstructL(RSocketServ &aSockServ, RConnection &aConn)
	{
	iConn = &aConn;
	iHttp = CHTTPClient2::NewL(this, aSockServ, aConn);
	_LIT8(KAllowedTypes, "image/png, image/jpeg");
	iHttp->SetHeaderL(HTTP::EAccept, KAllowedTypes);
	_LIT8(KKeepAlive, "Keep-Alive");
	iHttp->SetHeaderL(HTTP::EConnection, KKeepAlive);
	iStepTimer = CPeriodic::NewL(CActive::EPriorityStandard);
	}

CTileOfflineDownloader::~CTileOfflineDownloader()
	{
	Stop();
	Cancel();
	delete iStepTimer;
	delete iHttp;
	iData.Close();
	}

void CTileOfflineDownloader::TileRange(const TArea &aArea, TZoom aZ,
		TInt &aX0, TInt &aY0, TInt &aX1, TInt &aY1)
	{
	const TInt d = aZ - aArea.iZoom;
	const TReal scale = d >= 0 ? (TReal) (1 << d) : 1.0 / (1 << -d);
	const TReal f = scale / 256.0; // area px -> tiles at aZ
	const TInt n = 1 << aZ;
	aX0 = Max(0, Min(n - 1, (TInt) (aArea.iTl.iX * f)));
	aY0 = Max(0, Min(n - 1, (TInt) (aArea.iTl.iY * f)));
	aX1 = Max(0, Min(n - 1, (TInt) (aArea.iBr.iX * f)));
	aY1 = Max(0, Min(n - 1, (TInt) (aArea.iBr.iY * f)));
	}

TInt CTileOfflineDownloader::CountTiles(const TArea &aArea, TZoom aFrom, TZoom aTo)
	{
	TInt64 n = 0;
	for (TInt z = aFrom; z <= aTo; z++)
		{
		TInt x0, y0, x1, y1;
		TileRange(aArea, z, x0, y0, x1, y1);
		n += (TInt64) (x1 - x0 + 1) * (y1 - y0 + 1);
		}
	return n > KMaxTInt32 ? KMaxTInt32 : (TInt) n;
	}

void CTileOfflineDownloader::StartL(TTileProvider* aProvider, CTileDiskCache* aCache,
		const TArea &aArea, TZoom aFrom, TZoom aTo)
	{
	Stop();
	iProvider = aProvider;
	iCache = aCache;
	iArea = aArea;
	iFrom = aFrom;
	iTo = aTo;
	iStarted = EFalse;
	iDone = iFailed = iErrorsInRow = 0;
	iTotal = CountTiles(aArea, aFrom, aTo);
	iRunning = ETrue;
	iLogged = 0;
	TBuf8<64> n;
	n.Format(_L8("offline: start %d tiles, zoom %d-%d"), iTotal, aFrom, aTo);
	Perf::Note(n);
	ScheduleStep(1000);
	}

void CTileOfflineDownloader::ScheduleStep(TInt aDelayUs)
	{
	iStepTimer->Cancel();
	iStepTimer->Start(aDelayUs, 1000000, TCallBack(OnStep, this));
	}

void CTileOfflineDownloader::Stop()
	{
	iRunning = EFalse;
	Cancel(); // (a connection being started)
	if (iStepTimer)
		iStepTimer->Cancel();
	if (iBusy)
		{
		iBusy = EFalse; // (CancelRequest reports an error: ignored now)
		iHttp->CancelRequest();
		}
	iData.Close();
	}

// The next tile of the walk: zoom by zoom, row by row
TBool CTileOfflineDownloader::NextTile(TTile &aTile)
	{
	if (!iStarted)
		{
		iStarted = ETrue;
		iZ = iFrom;
		TileRange(iArea, iZ, iX0, iY0, iX1, iY1);
		iX = iX0;
		iY = iY0;
		}
	else if (++iX > iX1)
		{
		iX = iX0;
		if (++iY > iY1)
			{
			if (++iZ > iTo)
				return EFalse;
			TileRange(iArea, iZ, iX0, iY0, iX1, iY1);
			iX = iX0;
			iY = iY0;
			}
		}
	aTile.iX = iX;
	aTile.iY = iY;
	aTile.iZ = iZ;
	return ETrue;
	}

TInt CTileOfflineDownloader::OnStep(TAny* aSelf)
	{
	CTileOfflineDownloader* self = static_cast<CTileOfflineDownloader*>(aSelf);
	TRAPD(err, self->StepL());
	if (err != KErrNone && self->iRunning)
		{
		TBuf8<40> n;
		n.Format(_L8("offline: step error %d"), err);
		Perf::Note(n);
		self->Finish(err);
		}
	return EFalse;
	}

// Skips the cached tiles (a few per step) and starts the next download
void CTileOfflineDownloader::StepL()
	{
	iStepTimer->Cancel();
	if (!iRunning || iBusy)
		return;
	if (iLogged == 0 && !iStarted)
		Perf::Note(_L8("offline: first step"));
	if (iConnecting)
		return; // RunL steps on
	CS60MapsAppUi* appUi = static_cast<CS60MapsAppUi*>(CEikonEnv::Static()->AppUi());
	if (!appUi->IsNetworkConnected())
		{ // (the HTTP client would start it synchronously and freeze the app)
		Perf::Note(_L8("offline: connecting"));
		iConnecting = ETrue;
		iConn->Start(iStatus);
		SetActive();
		return;
		}
	if (iHttp->IsRequestActive())
		{ // the last one still closing
		ScheduleStep(20000);
		return;
		}
	for (TInt i = 0; i < KChecksPerStep; i++)
		{
		TTile tile;
		if (!NextTile(tile))
			{
			Finish(KErrNone);
			return;
			}
		if (iCache->IsTileFileExists(tile))
			{
			iDone++;
			continue;
			}
		if (iLogged == 0)
			Perf::Note(_L8("offline: making the url"));
		RBuf8 url;
		url.CreateL(iProvider->iTileUrlTemplate.Length() + 30);
		url.CleanupClosePushL();
		iProvider->TileUrl(url, tile);
		iTile = tile;
		iData.Close();
		iBadStatus = EFalse;
		if (iLogged < 3)
			{
			TBuf8<64> n;
			n.Format(_L8("offline: get %d/%d/%d (%d done)"), tile.iZ, tile.iX, tile.iY, iDone);
			Perf::Note(n);
			}
		iSending = ETrue;
		TRAPD(err, iHttp->GetL(url));
		iSending = EFalse;
		CleanupStack::PopAndDestroy(&url);
		User::LeaveIfError(err);
		iBusy = ETrue; // (after GetL: its own cancel of an old request is no result)
		iObserver.OnOfflineProgress(iDone, iTotal);
		return;
		}
	iObserver.OnOfflineProgress(iDone, iTotal);
	ScheduleStep(1000); // more to skip
	}

void CTileOfflineDownloader::OnHTTPHeadersRecieved(const RHTTPTransaction aTransaction)
	{
	if (iBusy && aTransaction.Response().StatusCode() >= 400)
		iBadStatus = ETrue;
	}

void CTileOfflineDownloader::OnHTTPResponseDataChunkRecieved(const RHTTPTransaction /*aTransaction*/,
		const TDesC8 &aDataChunk, TInt anOverallDataSize, TBool /*anIsLastChunk*/)
	{
	if (!iBusy || iBadStatus)
		return;
	TInt err = KErrNone;
	if (!iData.MaxLength())
		err = iData.Create(Max(anOverallDataSize, aDataChunk.Length()));
	else if (iData.Length() + aDataChunk.Length() > iData.MaxLength())
		err = iData.ReAlloc(iData.Length() + aDataChunk.Length());
	if (err == KErrNone)
		iData.Append(aDataChunk);
	else
		iBadStatus = ETrue;
	}

void CTileOfflineDownloader::OnHTTPResponse(const RHTTPTransaction /*aTransaction*/)
	{
	if (!iBusy)
		return;
	iBusy = EFalse;
	TBool ok = !iBadStatus && iData.Length() > 0;
	if (ok)
		{
		TRAPD(err, SaveL(iTile, iData));
		ok = err == KErrNone;
		if (iLogged < 6)
			{
			iLogged++;
			TBuf8<48> n;
			n.Format(_L8("offline: got %d bytes, save %d"), iData.Length(), err);
			Perf::Note(n);
			}
		}
	else if (iLogged < 6)
		{
		iLogged++;
		Perf::Note(iBadStatus ? _L8("offline: bad http status") : _L8("offline: empty reply"));
		}
	iData.Close();
	TileDone(ok);
	}

void CTileOfflineDownloader::OnHTTPError(TInt aError, const RHTTPTransaction /*aTransaction*/)
	{
	if (!iBusy || iSending)
		return; // our own Stop() / GetL's cancel
	if (iLogged < 6)
		{
		iLogged++;
		TBuf8<40> n;
		n.Format(_L8("offline: http error %d"), aError);
		Perf::Note(n);
		}
	iBusy = EFalse;
	iData.Close();
	TileDone(EFalse);
	}

void CTileOfflineDownloader::TileDone(TBool aOk)
	{
	iDone++;
	if (aOk)
		iErrorsInRow = 0;
	else
		{
		iFailed++;
		if (++iErrorsInRow >= KMaxErrorsInRow)
			{
			Finish(KErrCouldNotConnect);
			return;
			}
		}
	iObserver.OnOfflineProgress(iDone, iTotal);
	if (iRunning) // (not from this callback: the HTTP client is still in it)
		ScheduleStep(aOk ? 1000 : 500000);
	}

// PNG or JPEG by its first bytes, into the cache like a shown tile
void CTileOfflineDownloader::SaveL(const TTile &aTile, const TDesC8 &aData)
	{
	TImageFormat fmt = EImgFmtUnknown;
	if (aData.Length() > 4 && aData[0] == 0x89 && aData[1] == 'P' && aData[2] == 'N' && aData[3] == 'G')
		fmt = EImgFmtPng;
	else if (aData.Length() > 3 && aData[0] == 0xFF && aData[1] == 0xD8)
		fmt = EImgFmtJpeg;
	else
		User::Leave(KErrCorrupt); // e.g. an error page
	TFileName name;
	iCache->TileFileName(aTile, name, fmt);
	BaflUtils::EnsurePathExistsL(iFs, name);
	RFile file;
	User::LeaveIfError(file.Replace(iFs, name, EFileWrite));
	CleanupClosePushL(file);
	User::LeaveIfError(file.Write(aData));
	CleanupStack::PopAndDestroy(&file);
	}

void CTileOfflineDownloader::Finish(TInt aError)
	{
	const TBool wasRunning = iRunning;
	TBuf8<64> n;
	n.Format(_L8("offline: finished %d, %d done, %d failed"), aError, iDone, iFailed);
	Perf::Note(n);
	Stop();
	if (wasRunning)
		iObserver.OnOfflineFinished(aError, iDone, iFailed);
	}

void CTileOfflineDownloader::RunL()
	{
	iConnecting = EFalse;
	TBuf8<40> n;
	n.Format(_L8("offline: connected %d"), iStatus.Int());
	Perf::Note(n);
	if (iStatus.Int() == KErrNone || iStatus.Int() == KErrAlreadyExists)
		{
		static_cast<CS60MapsAppUi*>(CEikonEnv::Static()->AppUi())->SetNetworkConnected();
		if (iRunning)
			ScheduleStep(1000);
		}
	else if (iRunning)
		Finish(KErrCouldNotConnect);
	}

void CTileOfflineDownloader::DoCancel()
	{
	iConn->Stop(); // (the only way to abort a Start)
	iConnecting = EFalse;
	}

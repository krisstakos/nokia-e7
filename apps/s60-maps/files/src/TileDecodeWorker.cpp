/*
 * TileDecodeWorker.cpp
 *
 * e7 branch: see TileDecodeWorker.h
 */

#include "TileDecodeWorker.h"
#include <f32file.h>
#include <fbs.h>
#include <imageconversion.h>
#include <ecom/ecom.h>

namespace
	{
	// Runs the worker's active scheduler until the conversion completes
	class CConvertWait : public CActive
		{
	public:
		CConvertWait() : CActive(EPriorityStandard) { CActiveScheduler::Add(this); }
		~CConvertWait() { Cancel(); }
		void Go() { SetActive(); CActiveScheduler::Start(); }
		void RunL() { CActiveScheduler::Stop(); }
		void DoCancel() {}
		};
	}

CTileDecodeWorker* CTileDecodeWorker::NewL()
	{
	CTileDecodeWorker* self = new (ELeave) CTileDecodeWorker();
	CleanupStack::PushL(self);
	self->ConstructL();
	CleanupStack::Pop(self);
	return self;
	}

void CTileDecodeWorker::ConstructL()
	{
	User::LeaveIfError(iWake.CreateLocal(0));
	User::LeaveIfError(iDone.CreateLocal(0));
	// a unique name: the app may be started again while the old one closes
	TName name;
	name.Format(_L("S60MapsDecode%08x"), (TUint) User::FastCounter());
	User::LeaveIfError(iThread.Create(name, ThreadFunction, 0x8000, 0x10000, 0x400000, this));
	iThread.SetPriority(EPriorityLess); // the UI thread first
	iThread.Resume();
	iRunning = ETrue;
	}

CTileDecodeWorker::~CTileDecodeWorker()
	{
	if (iRunning)
		{
		WaitIdle();
		TRequestStatus exit;
		iThread.Logon(exit);
		iJob.iStop = ETrue;
		iWake.Signal();
		User::WaitForRequest(exit);
		}
	iThread.Close();
	iWake.Close();
	iDone.Close();
	}

void CTileDecodeWorker::Decode(const TDesC8 &aData, const TDesC8 &aMime,
		TInt aBitmapHandle, TRequestStatus &aStatus)
	{
	__ASSERT_ALWAYS(!iBusy, User::Panic(_L("TileDecode"), 1));
	aStatus = KRequestPending;
	iJob.iData = &aData;
	iJob.iMime.Set(aMime);
	iJob.iBitmapHandle = aBitmapHandle;
	iJob.iStatus = &aStatus;
	iJob.iClient = RThread().Id();
	iJob.iStop = EFalse;
	iBusy = ETrue;
	iWake.Signal();
	}

void CTileDecodeWorker::WaitIdle()
	{
	if (!iBusy)
		return;
	iDone.Wait();
	iBusy = EFalse;
	}

TInt CTileDecodeWorker::ThreadFunction(TAny* aSelf)
	{
	CTrapCleanup* cleanup = CTrapCleanup::New();
	if (!cleanup)
		return KErrNoMemory;
	TRAPD(err, static_cast<CTileDecodeWorker*>(aSelf)->RunThreadL());
	delete cleanup;
	return err;
	}

void CTileDecodeWorker::RunThreadL()
	{
	CActiveScheduler* scheduler = new (ELeave) CActiveScheduler();
	CleanupStack::PushL(scheduler);
	CActiveScheduler::Install(scheduler);
	User::LeaveIfError(RFbsSession::Connect());
	RFs fs;
	User::LeaveIfError(fs.Connect());
	CleanupClosePushL(fs);
	CConvertWait* wait = new (ELeave) CConvertWait();
	CleanupStack::PushL(wait);

	for (;;)
		{
		iWake.Wait();
		if (iJob.iStop)
			break;
		TInt result = KErrNone;
		CFbsBitmap* bmp = new CFbsBitmap();
		CImageDecoder* dec = NULL;
		if (!bmp)
			result = KErrNoMemory;
		else
			result = bmp->Duplicate(iJob.iBitmapHandle);
		if (result == KErrNone)
			TRAP(result, dec = CImageDecoder::DataNewL(fs, *iJob.iData, iJob.iMime));
		if (result == KErrNone)
			{
			dec->Convert(&wait->iStatus, *bmp, 0);
			wait->Go();
			result = wait->iStatus.Int();
			}
		delete dec;
		delete bmp;

		// the job is done: tell the UI thread (its active object first)
		RThread client;
		if (client.Open(iJob.iClient) == KErrNone)
			{
			client.RequestComplete(iJob.iStatus, result);
			client.Close();
			}
		iDone.Signal();
		}

	CleanupStack::PopAndDestroy(wait);
	CleanupStack::PopAndDestroy(&fs);
	RFbsSession::Disconnect();
	REComSession::FinalClose();
	CleanupStack::PopAndDestroy(scheduler);
	}

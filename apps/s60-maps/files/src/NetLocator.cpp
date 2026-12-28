/*
 ============================================================================
 Name		: NetLocator.cpp
 Description : e7: beaconDB network location (see NetLocator.h)
 ============================================================================
 */

#include "NetLocator.h"
#include "S60MapsAppUi.h"
#include "JsonParser.h"
#include "Logger.h"
#include <utf.h>
#include <coemain.h>
#include <mmf/common/mmfcontrollerpluginresolver.h> // CleanupResetAndDestroyPushL

_LIT8(KGeolocateUrl, "https://api.beacondb.net/v1/geolocate");
_LIT8(KJsonType, "application/json");
const TInt KWlanBufSize = 16 * 1024; // 16-bit chars
const TInt KMaxWlans = 20;
const TInt KMaxResponse = 4 * 1024;

CNetLocator::CNetLocator(MNetLocatorObserver* aObserver) :
		CActive(EPriorityLow),
		iObserver(aObserver),
		iState(EIdle),
		iIntervalSec(30),
		iNetInfoPckg(iNetInfo),
		iWlanPtr(NULL, 0)
	{
	}

CNetLocator* CNetLocator::NewL(MNetLocatorObserver* aObserver)
	{
	CNetLocator* self = new (ELeave) CNetLocator(aObserver);
	CleanupStack::PushL(self);
	self->ConstructL();
	CleanupStack::Pop(self);
	return self;
	}

void CNetLocator::ConstructL()
	{
	CActiveScheduler::Add(this);
	User::LeaveIfError(iTimer.CreateLocal());
	// Both sources are optional: one failing must not disable the other
	TRAPD(err, iTelephony = CTelephony::NewL());
	if (err != KErrNone)
		{
		DEBUG(_L("CTelephony not available: %d"), err);
		iTelephony = NULL;
		}
	TRAP(err, iConnMon.ConnectL());
	iConnMonOpened = err == KErrNone;
	if (iConnMonOpened)
		{
		iWlanPckg = new (ELeave) CConnMonWlanNetworksPtrArrayPckg(KWlanBufSize);
		iWlanPtr.Set(iWlanPckg->Buf()->Des());
		}
	else
		DEBUG(_L("Connection monitor not available: %d"), err);

	CS60MapsAppUi* appUi = static_cast<CS60MapsAppUi*>(CCoeEnv::Static()->AppUi());
	iHttp = CHTTPClient2::NewL(this, appUi->iSockServ, appUi->iConn);
	iResponse.CreateL(KMaxResponse);
	}

CNetLocator::~CNetLocator()
	{
	Cancel();
	delete iHttp;
	iResponse.Close();
	delete iWlanPckg;
	if (iConnMonOpened)
		iConnMon.Close();
	delete iTelephony;
	iTimer.Close();
	}

void CNetLocator::Start(TInt aIntervalSec)
	{
	iIntervalSec = aIntervalSec;
	if (iIsStarted)
		return;
	iIsStarted = ETrue;
	TRAPD(err, StartRoundL());
	if (err != KErrNone)
		ScheduleNext();
	}

void CNetLocator::LocateNow()
	{
	if (!iIsStarted || iState != EWaiting)
		return;
	Cancel(); // the wait (DoCancel: the timer)
	iState = EIdle;
	TRAPD(err, StartRoundL());
	if (err != KErrNone)
		ScheduleNext();
	}

void CNetLocator::Stop()
	{
	iIsStarted = EFalse;
	Cancel();
	if (iHttp->IsRequestActive())
		iHttp->CancelRequest();
	iState = EIdle;
	}

void CNetLocator::StartRoundL()
	{
	iHasCell = iHasWlan = EFalse;
	if (iTelephony)
		{
		iState = ECell;
		iTelephony->GetCurrentNetworkInfo(iStatus, iNetInfoPckg);
		SetActive();
		}
	else
		RequestWlanScanL();
	}

void CNetLocator::RequestWlanScanL()
	{
	if (iConnMonOpened)
		{
		iState = EWlan;
		iConnMon.GetPckgAttribute(EBearerIdWLAN, 0, KWlanNetworks, iWlanPtr, iStatus);
		SetActive();
		}
	else
		SendRequestL();
	}

void CNetLocator::RunL()
	{
	switch (iState)
		{
		case ECell:
			iHasCell = iStatus.Int() == KErrNone && iNetInfo.iCellId != 0
					&& (iNetInfo.iMode == CTelephony::ENetworkModeGsm
						|| iNetInfo.iMode == CTelephony::ENetworkModeWcdma);
			DEBUG(_L("Cell info: err=%d mode=%d cell=%u"), iStatus.Int(),
					iNetInfo.iMode, iNetInfo.iCellId);
#ifdef S60MAPS_FAKE_NETLOC
			if (!iHasCell)
				{ // emulator test build: a made-up GSM cell
				iNetInfo.iMode = CTelephony::ENetworkModeGsm;
				iNetInfo.iCountryCode = _L("284");
				iNetInfo.iNetworkId = _L("1");
				iNetInfo.iLocationAreaCode = 1010;
				iNetInfo.iCellId = 12345;
				iHasCell = ETrue;
				}
#endif
			RequestWlanScanL();
			break;

		case EWlan:
			iHasWlan = iStatus.Int() == KErrNone;
			DEBUG(_L("WLAN scan: err=%d"), iStatus.Int());
			SendRequestL();
			break;

		case EWaiting:
			if (iIsStarted)
				StartRoundL();
			break;

		default:
			break;
		}
	}

TInt CNetLocator::RunError(TInt aError)
	{
	DEBUG(_L("NetLocator error %d"), aError);
	ScheduleNext();
	return KErrNone;
	}

void CNetLocator::DoCancel()
	{
	switch (iState)
		{
		case ECell:
			iTelephony->CancelAsync(CTelephony::EGetCurrentNetworkInfoCancel);
			break;
		case EWlan:
			iConnMon.CancelAsyncRequest(EConnMonGetPckgAttribute);
			break;
		case EWaiting:
			iTimer.Cancel();
			break;
		default:
			break;
		}
	}

void CNetLocator::ScheduleNext()
	{
	if (!iIsStarted || IsActive())
		return;
	iState = EWaiting;
	iTimer.After(iStatus, TTimeIntervalMicroSeconds32(iIntervalSec * 1000000));
	SetActive();
	}

void CNetLocator::AppendCellL(RBuf8 &aJson)
	{
	TLex lex(iNetInfo.iCountryCode);
	TInt mcc = 0, mnc = 0;
	if (lex.Val(mcc) != KErrNone)
		return;
	lex.Assign(iNetInfo.iNetworkId);
	if (lex.Val(mnc) != KErrNone)
		return;
	_LIT8(KCellFmt, "\"cellTowers\":[{\"radioType\":\"%S\",\"mobileCountryCode\":%d,"
			"\"mobileNetworkCode\":%d,\"locationAreaCode\":%u,\"cellId\":%u}]");
	_LIT8(KGsm, "gsm");
	_LIT8(KWcdma, "wcdma");
	TPtrC8 radio(iNetInfo.iMode == CTelephony::ENetworkModeWcdma ? KWcdma() : KGsm());
	TBuf8<200> buf;
	buf.Format(KCellFmt, &radio, mcc, mnc, iNetInfo.iLocationAreaCode, iNetInfo.iCellId);
	aJson.ReAllocL(aJson.Length() + buf.Length() + 1);
	aJson.Append(buf);
	}

TInt CNetLocator::AppendWlansL(RBuf8 &aJson)
	{
	RConnMonWlanNetworksPtrArray wlans;
	CleanupResetAndDestroyPushL(wlans);
	iWlanPckg->UnpackToL(wlans);
	_LIT(KNoMap, "_nomap");
	_LIT8(KApFmt, "{\"macAddress\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"signalStrength\":-%u}");
	TInt count = 0;
	for (TInt i = 0; i < wlans.Count() && count < KMaxWlans; i++)
		{
		CConnMonWlanNetwork* w = wlans[i];
		TBuf8<CConnMonWlanNetwork::KWlanBssId> mac = w->WlanBssid();
		if (mac.Length() != 6)
			continue;
		// Opted out networks and locally administered (phone hotspot, randomized) MACs
		if (w->Name().Right(KNoMap().Length()).CompareF(KNoMap) == 0 || (mac[0] & 0x02))
			continue;
		TBuf8<100> buf;
		buf.Format(KApFmt, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], w->SignalStrength());
		aJson.ReAllocL(aJson.Length() + buf.Length() + 2);
		if (count)
			aJson.Append(',');
		aJson.Append(buf);
		count++;
		}
	CleanupStack::PopAndDestroy(&wlans);
	return count;
	}

void CNetLocator::SendRequestL()
	{
	RBuf8 json;
	json.CreateL(256);
	CleanupClosePushL(json);
	json.Append(_L8("{\"considerIp\":false"));
	TInt wlanCount = 0;
	if (iHasWlan)
		{
		RBuf8 aps;
		aps.CreateL(0);
		CleanupClosePushL(aps);
		TRAPD(err, wlanCount = AppendWlansL(aps));
		if (err == KErrNone && wlanCount >= 2) // MLS needs >= 2 APs
			{
			json.ReAllocL(json.Length() + aps.Length() + 32);
			json.Append(_L8(",\"wifiAccessPoints\":["));
			json.Append(aps);
			json.Append(']');
			}
		else
			wlanCount = 0;
		CleanupStack::PopAndDestroy(&aps);
		}
	if (iHasCell)
		{
		json.ReAllocL(json.Length() + 1);
		json.Append(',');
		TInt len = json.Length();
		AppendCellL(json);
		if (json.Length() == len)
			json.SetLength(len - 1); // nothing added
		}
	json.ReAllocL(json.Length() + 1);
	json.Append('}');

	if (wlanCount == 0 && !iHasCell)
		{
		DEBUG(_L("NetLocator: nothing to send"));
		CleanupStack::PopAndDestroy(&json);
		ScheduleNext();
		return;
		}

	iState = EHttp;
	iResponse.Zero();
	iHttpStatus = 0;
	iHttp->PostL(KGeolocateUrl, KJsonType, json);
	CleanupStack::PopAndDestroy(&json);
	}

void CNetLocator::OnHTTPHeadersRecieved(const RHTTPTransaction aTransaction)
	{
	iHttpStatus = aTransaction.Response().StatusCode();
	}

void CNetLocator::OnHTTPResponseDataChunkRecieved(const RHTTPTransaction /*aTransaction*/,
		const TDesC8 &aDataChunk, TInt /*anOverallDataSize*/, TBool /*anIsLastChunk*/)
	{
	if (iResponse.Length() + aDataChunk.Length() <= iResponse.MaxLength())
		iResponse.Append(aDataChunk);
	}

void CNetLocator::OnHTTPResponse(const RHTTPTransaction /*aTransaction*/)
	{
	DEBUG(_L("beaconDB HTTP %d, %d bytes"), iHttpStatus, iResponse.Length());
	if (iHttpStatus == 200)
		{
		TRAPD(err, ParseResponseL());
		if (err != KErrNone)
			DEBUG(_L("beaconDB response not usable: %d"), err);
		}
	iState = EIdle;
	ScheduleNext();
	}

void CNetLocator::OnHTTPError(TInt aError, const RHTTPTransaction /*aTransaction*/)
	{
	DEBUG(_L("beaconDB request failed: %d"), aError);
	iState = EIdle;
	if (aError != KErrAbort) // KErrAbort: cancelled by Stop()
		ScheduleNext();
	}

void CNetLocator::ParseResponseL()
	{
	// {"location":{"lat":42.69,"lng":23.32},"accuracy":120.0}
	HBufC* data = CnvUtfConverter::ConvertToUnicodeFromUtf8L(iResponse);
	CleanupStack::PushL(data);
	CJsonParser* parser = new (ELeave) CJsonParser();
	CleanupStack::PushL(parser);
	parser->StartDecodingL(*data);
	TReal64 lat, lon, acc;
	parser->GetParameterValueL(_L("[location][lat]"), lat);
	parser->GetParameterValueL(_L("[location][lng]"), lon);
	parser->GetParameterValueL(_L("[accuracy]"), acc);
	CleanupStack::PopAndDestroy(2, data);
	if (Math::IsNaN(lat) || Math::IsNaN(lon) || lat < -90 || lat > 90 || acc <= 0)
		User::Leave(KErrCorrupt);
	iObserver->OnNetPositionL(lat, lon, (TReal32) acc);
	}

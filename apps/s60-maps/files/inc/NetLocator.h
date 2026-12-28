/*
 ============================================================================
 Name		: NetLocator.h
 Description : e7: network location via beaconDB (https://beacondb.net).
               Scans nearby Wi-Fi access points and reads the serving cell,
               sends them to beaconDB's MLS-compatible /v1/geolocate API and
               reports the estimated position with its accuracy. Used as a
               quick first fix while the GPS is still searching, and fused
               with poor GPS fixes (see CS60MapsAppUi::PublishPositionL).
 ============================================================================
 */

#ifndef NETLOCATOR_H
#define NETLOCATOR_H

#include <e32base.h>
#include <etel3rdparty.h>
#include <rconnmon.h>
#include "HTTPClient2.h"

class MNetLocatorObserver
	{
public:
	// aAccuracy is the radius in meters (68% confidence)
	virtual void OnNetPositionL(TReal64 aLat, TReal64 aLon, TReal32 aAccuracy) = 0;
	};

class CNetLocator : public CActive, public MHTTPClientObserver
	{
public:
	static CNetLocator* NewL(MNetLocatorObserver* aObserver);
	~CNetLocator();

	// Locate now, then again every aIntervalSec seconds until Stop()
	void Start(TInt aIntervalSec);
	void Stop();
	inline TBool IsStarted() const { return iIsStarted; }
	// Change the repeat interval without restarting the current round
	inline void SetInterval(TInt aIntervalSec) { iIntervalSec = aIntervalSec; }
	// e7: a round now when waiting for the next one (navigation started,
	// GPS lost); nothing when a round is already running
	void LocateNow();

private:
	CNetLocator(MNetLocatorObserver* aObserver);
	void ConstructL();

	enum TState { EIdle, ECell, EWlan, EHttp, EWaiting };

	void StartRoundL();
	void RequestWlanScanL();
	void SendRequestL();
	void ScheduleNext();
	void AppendCellL(RBuf8 &aJson);
	TInt AppendWlansL(RBuf8 &aJson);
	void ParseResponseL();

	// From CActive
	void RunL();
	void DoCancel();
	TInt RunError(TInt aError);

	// From MHTTPClientObserver
	void OnHTTPResponseDataChunkRecieved(const RHTTPTransaction aTransaction,
			const TDesC8 &aDataChunk, TInt anOverallDataSize, TBool anIsLastChunk);
	void OnHTTPResponse(const RHTTPTransaction aTransaction);
	void OnHTTPError(TInt aError, const RHTTPTransaction aTransaction);
	void OnHTTPHeadersRecieved(const RHTTPTransaction aTransaction);

private:
	MNetLocatorObserver* iObserver;
	TState iState;
	TBool iIsStarted;
	TInt iIntervalSec;
	RTimer iTimer;

	// Cell
	CTelephony* iTelephony;
	CTelephony::TNetworkInfoV1 iNetInfo;
	CTelephony::TNetworkInfoV1Pckg iNetInfoPckg;
	TBool iHasCell;

	// Wi-Fi
	RConnectionMonitor iConnMon;
	TBool iConnMonOpened;
	CConnMonWlanNetworksPtrArrayPckg* iWlanPckg;
	TPtr iWlanPtr;
	TBool iHasWlan;

	// HTTP
	CHTTPClient2* iHttp;
	RBuf8 iResponse;
	TInt iHttpStatus;
	};

#endif // NETLOCATOR_H

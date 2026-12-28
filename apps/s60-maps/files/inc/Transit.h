/*
 ============================================================================
 Name		: Transit.h
 Description : e7: offline public transport from .trn files made by
               tools/transit/extract_transit.py (GTFS timetables + OSM
               stops): stops on the map, next departures, journey planning
               (RAPTOR: transit + walking) and live times (GTFS-realtime:
               vehicle positions or trip updates) for the stop on screen
               and for planning.
 ============================================================================
 */

#ifndef TRANSIT_H
#define TRANSIT_H

#include <e32base.h>
#include <f32file.h>
#include <badesca.h>
#include <gdi.h>
#include "HTTPClient2.h"

enum TTransitKind
	{
	ETransitBus, ETransitTrolleybus, ETransitTram, ETransitMetro, ETransitTrain, ETransitOther,
	ETransitKindCount
	};

const TInt KTransitNoTime = KMinTInt;
const TInt KTransitPassed = KMaxTInt / 2;	// live: the vehicle is past this stop
const TInt KTransitLiveMaxAge = 5 * 60;		// s: live data older than this is not used
const TInt KTransitMaxWalk = 1000; // m to the first / from the last stop

// A departure from a stop. Times: seconds after today's local midnight.
class TTransitDeparture
	{
public:
	TInt iTrip;		// global trip index in the file
	TInt iPattern;
	TInt iStop;		// the platform (a stop of the group)
	TInt iIdx;		// of iStop in the pattern
	TInt iBack;		// 1: a trip of yesterday's service day
	TInt iSched;
	TInt iLive;		// KTransitNoTime: no live prediction
	inline TInt Time() const { return iLive != KTransitNoTime ? iLive : iSched; }
	};

// One leg of a planned journey
class TTransitLeg
	{
public:
	TBool iRide;
	TInt iFromStop, iToStop;	// -1: the origin / destination point
	TInt iDepart, iArrive;		// seconds after local midnight
	TInt iPattern, iTrip, iBoardIdx, iAlightIdx; // rides
	TBool iLive;				// rides: times with the vehicle's live delay
	};

class CTransitLive;

// One .trn file, read into memory
class CTransitFile : public CBase
	{
public:
	enum TSection
		{
		EStrings, EFeeds, EServices, ERoutes, EStops, EPatterns, EPStops, ETrips,
		ETimes, EStopPat, EWalks, ETripIdx,
		EShapePts, EPsShape,	// version 2: the lines' paths
		ESectionCount
		};
	static CTransitFile* NewL(RFs &aFs, const TDesC &aPath);
	// e7: from the file's bytes, read already (takes aData, also on a leave)
	static CTransitFile* NewL(HBufC8* aData);
	~CTransitFile();

	// strings: UTF-8 in the file
	TPtrC8 Str8(TUint32 aRef) const;
	void StrL(TUint32 aRef, TDes &aOut) const; // converted, cut to fit

	inline TInt StopCount() const { return iCount[EStops]; }
	inline TInt PatternCount() const { return iCount[EPatterns]; }
	inline TInt RouteCount() const { return iCount[ERoutes]; }
	inline TInt TripCount() const { return iCount[ETrips]; }
	TInt StopLat(TInt aStop) const;	// 1e-5 degrees
	TInt StopLon(TInt aStop) const;
	TUint32 StopName(TInt aStop) const;
	TUint32 StopCode(TInt aStop) const;
	TUint32 StopGtfsId(TInt aStop) const;
	TInt StopGroup(TInt aStop) const;
	TInt StopKinds(TInt aStop) const;	// bit per TTransitKind
	TInt StopFeed(TInt aStop) const;	// 255: OSM only (no timetable)
	TUint32 StopLines(TInt aStop) const; // OSM: "Bus: 1, 5" (no timetable)
	TBool StopHasTimetable(TInt aStop) const;

	TUint32 RouteShort(TInt aRoute) const;
	TUint32 RouteLong(TInt aRoute) const;
	TInt RouteKind(TInt aRoute) const;
	TRgb RouteColor(TInt aRoute) const;
	TRgb RouteTextColor(TInt aRoute) const;

	TInt PatternRoute(TInt aPattern) const;
	TInt PatternStopCount(TInt aPattern) const;
	TUint32 PatternHeadsign(TInt aPattern) const;
	TInt PatternStop(TInt aPattern, TInt aIdx) const;
	TInt TripPattern(TInt aTrip) const;
	// The path of a line: the shape point at stop aIdx of the pattern, -1:
	// none (a straight line from stop to stop)
	TInt PatternShapePoint(TInt aPattern, TInt aIdx) const;
	void ShapePoint(TInt aPoint, TInt &aLat, TInt &aLon) const;

	TUint32 FeedRealtimeUrl(TInt aFeed) const;
	TInt FeedCount() const { return iCount[EFeeds]; }

	// Service day index of today (local time); seconds after local midnight
	TInt Today(TInt &aNowSecs) const;
	inline TInt DayCount() const { return iDayCount; }
	TBool IsExpired() const;

	// Departures from the stop group of aStop (all platforms), from aFrom to
	// aFrom + aWindow (seconds after midnight), sorted by time
	void DeparturesL(TInt aStop, TInt aFrom, TInt aWindow, RArray<TTransitDeparture> &aOut) const;
	// Trip index by GTFS trip_id, KErrNotFound
	TInt FindTrip(const TDesC8 &aTripId) const;

	// Earliest arrival from A to B (1e-5 degrees) leaving at aDepart
	// (seconds after midnight). EFalse: no journey (walking is better or no
	// stop near A / B). aWalkOnly: walking the whole way is faster.
	// aLive: the vehicles' delays (data of this file), NULL: timetable only.
	TBool PlanL(TInt aLatA, TInt aLonA, TInt aLatB, TInt aLonB, TInt aDepart,
			RArray<TTransitLeg> &aLegs, TBool &aWalkOnly, const CTransitLive* aLive = NULL) const;
	// Scheduled departure of a trip (index in its pattern) at pattern index
	// aIdx on service day today - aBack, seconds after today's midnight
	inline TInt SchedAt(TInt aPattern, TInt aTrip, TInt aIdx, TInt aBack) const
		{ return TimeAt(aPattern, aTrip, aIdx) * 60 - aBack * 86400; }
	TInt PatternTripStart(TInt aPattern) const;
	TInt PatternTripCount(TInt aPattern) const;

	// Bounds of all stops
	TInt iMinLat, iMinLon, iMaxLat, iMaxLon;

private:
	CTransitFile();
	void ConstructL(RFs &aFs, const TDesC &aPath);
	void ParseL(); // iData -> the sections
	inline const TUint8* Rec(TSection aSec, TInt aIdx, TInt aSize) const
		{ return iBase + iOffset[aSec] + aIdx * aSize; }
	TInt TimeAt(TInt aPattern, TInt aTrip /*in pattern*/, TInt aIdx) const; // minutes
	TBool ServiceOn(TInt aService, TInt aDay) const;
	TInt TripService(TInt aTrip) const;

	HBufC8* iData;
	const TUint8* iBase;
	TUint32 iOffset[ESectionCount];
	TInt iCount[ESectionCount];
	TInt iBaseDay, iDayCount, iServiceBytes;
	};

// All .trn files of the transit folder
class CTransitDb : public CBase
	{
public:
	static CTransitDb* NewL(RFs &aFs);
	~CTransitDb();
	void SetFolder(const TDesC &aFolder);	// (re)loads when it changes
	void Reload();							// files may have changed
	// e7: the files are read in the background (the file server reads, the
	// map goes on: 3.8 MB of Bulgaria blocked the first frame); aCallBack
	// runs when one more is there
	void SetLoadedCallBack(const TCallBack &aCallBack) { iLoadedCallBack = aCallBack; }
	inline TBool IsLoading() const { return iReader && iReader->IsActive(); }
	inline TInt FileCount() const { return iFiles.Count(); }
	inline CTransitFile* File(TInt aIdx) const { return iFiles[aIdx]; }
	// The file with a timetable stop nearest to the point (for planning)
	CTransitFile* FileNear(TInt aLat, TInt aLon) const;
private:
	CTransitDb(RFs &aFs);
	void LoadL();
	RFs &iFs;
	TFileName iFolder;
	TBool iLoaded;
	RPointerArray<CTransitFile> iFiles;
	// e7: reads the files one after another (async RFile::Read)
	class CReader : public CActive
		{
	public:
		CReader(CTransitDb &aDb);
		~CReader();
		void StartL(CDesCArray* aPaths); // takes aPaths
		void Stop();
	private:
		void NextL();
		void RunL();
		void DoCancel();
		TInt RunError(TInt aError);
		CTransitDb &iDb;
		CDesCArray* iPaths;
		TInt iNext;
		RFile iFile;
		HBufC8* iData;
		TPtr8 iPtr;
		TInt iSize;
		};
	CReader* iReader;
	TCallBack iLoadedCallBack;
	friend class CReader;
	};

class MTransitLiveObserver
	{
public:
	// A fetch ended (aOk: new data), also on an error or the timeout
	virtual void OnTransitLiveUpdated(TBool aOk) = 0;
	};

// The delays of the vehicles on the road, from the GTFS-realtime feed of a
// .trn file: a delay per running trip from the stops the vehicle has not
// passed yet on. Vehicle positions (~70 KB for Sofia; the delay is estimated
// from where the vehicle is against the timetable) or trip updates (~1 MB:
// the operator's prediction at the next stop). The phone's link is slow and
// its memory small: one copy for the app, fetched every 30 s only while a
// stop card shows (Watch), once per journey plan otherwise (RefreshL).
class CTransitLive : public CBase, public MHTTPClientObserver
	{
public:
	class TTrip
		{
	public:
		TInt iTrip;		// global trip index
		TInt iNext;		// pattern index of the next stop; the ones before are passed
		TInt iDelay;	// seconds
		TInt iBack;		// 1: the trip of yesterday's service day
		};
	static CTransitLive* NewL();
	~CTransitLive();
	void AddObserverL(MTransitLiveObserver* aObserver);
	void RemoveObserver(MTransitLiveObserver* aObserver);
	TBool HasFeed(const CTransitFile* aFile) const;	// a live URL
	// Fetches now and every 30 s until Unwatch (a stop card is open)
	void Watch(CTransitFile* aFile);
	void Unwatch();
	// Fetches now unless the data of aFile is younger than aMaxAgeSecs.
	// ETrue: a fetch runs; OnTransitLiveUpdated follows (within KTimeoutUs).
	TBool RefreshL(CTransitFile* aFile, TInt aMaxAgeSecs);
	inline TBool IsFetching() const { return iFetching; }
	// Data of aFile, at most aMaxAgeSecs old
	TBool HasData(const CTransitFile* aFile, TInt aMaxAgeSecs = KTransitLiveMaxAge) const;
	inline const RArray<TTrip>& Trips() const { return iTrips; } // by iTrip

	// For the trips of a pattern [aFirst, aEnd): index range in Trips()
	void Range(TInt aFirst, TInt aEnd, TInt &aLo, TInt &aHi) const;
	// Departure of aTrip at pattern index aIdx, aSched (seconds after
	// midnight) by the timetable on service day today - aBack: the live time,
	// KTransitPassed or aSched (no live data). aLo, aHi: Range of its pattern.
	TInt Time(TInt aLo, TInt aHi, TInt aTrip, TInt aIdx, TInt aBack, TInt aSched) const;
	inline TInt Time(TInt aTrip, TInt aIdx, TInt aBack, TInt aSched) const
		{ return Time(0, iTrips.Count(), aTrip, aIdx, aBack, aSched); }
	// Live times into a stop's departures (DeparturesL): passed ones go, late
	// ones from before aFrom come; aOut sorted again
	void ApplyL(RArray<TTransitDeparture> &aOut, TInt aStop, TInt aFrom, TInt aWindow) const;

private:
	CTransitLive();
	void ConstructL();
	static TInt OnTimer(TAny* aSelf);
	static TInt OnTimeout(TAny* aSelf);
	void RequestL();
	void Done(TBool aOk, TBool aCancel = EFalse);
	TBool RecentlyFailed() const;
	void ParseL(const TDesC8 &aFeed);
	TInt Find(TInt aLo, TInt aHi, TInt aTrip) const;
	// MHTTPClientObserver
	void OnHTTPResponseDataChunkRecieved(const RHTTPTransaction aTransaction,
			const TDesC8 &aDataChunk, TInt anOverallDataSize, TBool anIsLastChunk);
	void OnHTTPResponse(const RHTTPTransaction aTransaction);
	void OnHTTPError(TInt aError, const RHTTPTransaction aTransaction);
	void OnHTTPHeadersRecieved(const RHTTPTransaction aTransaction);

	RPointerArray<MTransitLiveObserver> iObservers;	// not owned
	CHTTPClient2* iHttp;
	CPeriodic* iTimer;		// Watch: every 30 s
	CPeriodic* iTimeout;
	RBuf8 iBuf;
	TBool iOk;				// HTTP 200
	TBool iFetching;
	CTransitFile* iFetchFile;	// not owned
	CTransitFile* iWatchFile;	// not owned
	CTransitFile* iDataFile;	// of iTrips; not owned
	TTime iDataTime;			// when iTrips was fetched (universal time)
	TTime iFailTime;			// of the last failed fetch, 0: none
	RArray<TTrip> iTrips;
	};

#endif // TRANSIT_H

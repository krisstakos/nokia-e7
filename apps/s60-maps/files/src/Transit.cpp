/*
 ============================================================================
 Name		: Transit.cpp
 Description : e7: offline public transport (see Transit.h and
               tools/transit/extract_transit.py for the file format)
 ============================================================================
 */

#include "Transit.h"
#include <e32math.h>
#include <utf.h>
#include "S60MapsAppUi.h"

_LIT8(KTrnMagic, "TRN1");
_LIT(KTrnPattern, "*.trn");

const TInt KStopSize = 40, KRouteSize = 16, KPatternSize = 24, KTripSize = 8, KFeedSize = 8;
const TInt KInf = KMaxTInt / 2;
const TInt KRounds = 5;				// rides: up to 4 transfers
const TInt KLiveIntervalUs = 30 * 1000000;
const TInt KTimeoutUs = 12 * 1000000;	// live data: plan without it after this
const TInt KRetrySecs = 60;			// after a failed fetch: nobody waits for the next one
const TInt KMaxFeedBytes = 3 * 1024 * 1024;

static TUint Get16(const TUint8* p) { return p[0] | (p[1] << 8); }
static TUint32 Get32(const TUint8* p)
	{ return p[0] | (p[1] << 8) | (p[2] << 16) | ((TUint32) p[3] << 24); }

// metres between two points in 1e-5 degrees
static TReal DistE5(TInt aLat1, TInt aLon1, TInt aLat2, TInt aLon2)
	{
	TReal c;
	Math::Cos(c, aLat1 * 1e-5 * KPi / 180);
	const TReal dy = (aLat1 - aLat2) * 1.11195, dx = (aLon1 - aLon2) * 1.11195 * c;
	TReal d;
	Math::Sqrt(d, dx * dx + dy * dy);
	return d;
	}

static TInt WalkSecs(TReal aMetres)
	{
	return (TInt) (aMetres * 1.25 / 1.2); // detour 1.25, 1.2 m/s
	}

// ---------------------------------------------------------------------------
// CTransitFile

CTransitFile::CTransitFile()
	{
	}

CTransitFile* CTransitFile::NewL(RFs &aFs, const TDesC &aPath)
	{
	CTransitFile* self = new (ELeave) CTransitFile();
	CleanupStack::PushL(self);
	self->ConstructL(aFs, aPath);
	CleanupStack::Pop(self);
	return self;
	}

CTransitFile* CTransitFile::NewL(HBufC8* aData)
	{
	CleanupStack::PushL(aData);
	CTransitFile* self = new (ELeave) CTransitFile();
	self->iData = aData;
	CleanupStack::Pop(aData);
	CleanupStack::PushL(self);
	self->ParseL();
	CleanupStack::Pop(self);
	return self;
	}

CTransitFile::~CTransitFile()
	{
	delete iData;
	}

void CTransitFile::ConstructL(RFs &aFs, const TDesC &aPath)
	{
	RFile f;
	User::LeaveIfError(f.Open(aFs, aPath, EFileRead | EFileShareReadersOnly));
	CleanupClosePushL(f);
	TInt size = 0;
	User::LeaveIfError(f.Size(size));
	if (size < 32 + 8 * ETripIdx + 8) // version 1: up to the trip index
		User::Leave(KErrCorrupt);
	iData = HBufC8::NewL(size);
	TPtr8 ptr(iData->Des());
	User::LeaveIfError(f.Read(ptr, size));
	CleanupStack::PopAndDestroy(&f);
	if (ptr.Length() != size)
		User::Leave(KErrCorrupt);
	ParseL();
	}

void CTransitFile::ParseL()
	{
	const TPtrC8 ptr(*iData);
	if (ptr.Length() < 32 + 8 * ETripIdx + 8 || ptr.Left(4) != KTrnMagic())
		User::Leave(KErrCorrupt);
	const TInt size = ptr.Length();
	iBase = iData->Ptr();
	iMinLat = (TInt) Get32(iBase + 8);
	iMinLon = (TInt) Get32(iBase + 12);
	iMaxLat = (TInt) Get32(iBase + 16);
	iMaxLon = (TInt) Get32(iBase + 20);
	iBaseDay = (TInt) Get32(iBase + 24);
	iDayCount = Get16(iBase + 28);
	iServiceBytes = Get16(iBase + 30);
	static const TInt KRecSize[ESectionCount] = { 1, KFeedSize, 0, KRouteSize, KStopSize,
			KPatternSize, 2, KTripSize, 2, 4, 4, 4, 8, 4 };
	const TInt sections = Min<TInt>(ESectionCount, (Get16(iBase + 6) - 32) / 8);
	if (sections <= ETripIdx)
		User::Leave(KErrCorrupt);
	for (TInt i = 0; i < ESectionCount; i++)
		{
		if (i >= sections)
			{ // an older file
			iOffset[i] = 0;
			iCount[i] = 0;
			continue;
			}
		iOffset[i] = Get32(iBase + 32 + 8 * i);
		iCount[i] = (TInt) Get32(iBase + 36 + 8 * i);
		const TInt rec = i == EServices ? iServiceBytes : KRecSize[i];
		if (iCount[i] < 0 || iOffset[i] > (TUint32) size
				|| (TInt64) iCount[i] * rec > (TInt64) size - iOffset[i])
			User::Leave(KErrCorrupt);
		}
	}

TPtrC8 CTransitFile::Str8(TUint32 aRef) const
	{
	if (aRef == 0 || aRef >= (TUint32) iCount[EStrings])
		return TPtrC8();
	const TUint8* p = iBase + iOffset[EStrings] + aRef;
	TInt len = p[0];
	if (aRef + 1 + len > (TUint32) iCount[EStrings])
		len = iCount[EStrings] - aRef - 1;
	return TPtrC8(p + 1, len);
	}

void CTransitFile::StrL(TUint32 aRef, TDes &aOut) const
	{
	aOut.Zero();
	TPtrC8 s(Str8(aRef));
	if (!s.Length())
		return;
	HBufC* u = CnvUtfConverter::ConvertToUnicodeFromUtf8L(s);
	aOut.Copy(u->Left(aOut.MaxLength()));
	delete u;
	}

TInt CTransitFile::StopLat(TInt aStop) const { return (TInt) Get32(Rec(EStops, aStop, KStopSize)); }
TInt CTransitFile::StopLon(TInt aStop) const { return (TInt) Get32(Rec(EStops, aStop, KStopSize) + 4); }
TUint32 CTransitFile::StopName(TInt aStop) const { return Get32(Rec(EStops, aStop, KStopSize) + 8); }
TUint32 CTransitFile::StopCode(TInt aStop) const { return Get32(Rec(EStops, aStop, KStopSize) + 12); }
TUint32 CTransitFile::StopGtfsId(TInt aStop) const { return Get32(Rec(EStops, aStop, KStopSize) + 16); }
TInt CTransitFile::StopGroup(TInt aStop) const
	{
	TInt g = Get16(Rec(EStops, aStop, KStopSize) + 20);
	return g < iCount[EStops] ? g : aStop;
	}
TInt CTransitFile::StopKinds(TInt aStop) const { return Rec(EStops, aStop, KStopSize)[22]; }
TInt CTransitFile::StopFeed(TInt aStop) const { return Rec(EStops, aStop, KStopSize)[23]; }
TUint32 CTransitFile::StopLines(TInt aStop) const { return Get32(Rec(EStops, aStop, KStopSize) + 36); }
TBool CTransitFile::StopHasTimetable(TInt aStop) const
	{
	return Get16(Rec(EStops, aStop, KStopSize) + 28) > 0;
	}

TUint32 CTransitFile::RouteShort(TInt aRoute) const { return Get32(Rec(ERoutes, aRoute, KRouteSize)); }
TUint32 CTransitFile::RouteLong(TInt aRoute) const { return Get32(Rec(ERoutes, aRoute, KRouteSize) + 4); }
TInt CTransitFile::RouteKind(TInt aRoute) const { return Rec(ERoutes, aRoute, KRouteSize)[8]; }
TRgb CTransitFile::RouteColor(TInt aRoute) const
	{
	const TUint8* p = Rec(ERoutes, aRoute, KRouteSize) + 9;
	return TRgb(p[0], p[1], p[2]);
	}
TRgb CTransitFile::RouteTextColor(TInt aRoute) const
	{
	const TUint8* p = Rec(ERoutes, aRoute, KRouteSize) + 12;
	return TRgb(p[0], p[1], p[2]);
	}

TInt CTransitFile::PatternRoute(TInt aPattern) const { return Get16(Rec(EPatterns, aPattern, KPatternSize)); }
TInt CTransitFile::PatternStopCount(TInt aPattern) const { return Get16(Rec(EPatterns, aPattern, KPatternSize) + 2); }
TUint32 CTransitFile::PatternHeadsign(TInt aPattern) const { return Get32(Rec(EPatterns, aPattern, KPatternSize) + 4); }
TInt CTransitFile::PatternStop(TInt aPattern, TInt aIdx) const
	{
	const TInt ps = (TInt) Get32(Rec(EPatterns, aPattern, KPatternSize) + 8);
	return Get16(iBase + iOffset[EPStops] + 2 * (ps + aIdx));
	}
TInt CTransitFile::PatternShapePoint(TInt aPattern, TInt aIdx) const
	{
	if (!iCount[EPsShape])
		return -1;
	const TInt ps = (TInt) Get32(Rec(EPatterns, aPattern, KPatternSize) + 8) + aIdx;
	if (ps < 0 || ps >= iCount[EPsShape])
		return -1;
	const TUint32 p = Get32(Rec(EPsShape, ps, 4));
	return p < (TUint32) iCount[EShapePts] ? (TInt) p : -1;
	}
void CTransitFile::ShapePoint(TInt aPoint, TInt &aLat, TInt &aLon) const
	{
	const TUint8* p = Rec(EShapePts, aPoint, 8);
	aLat = (TInt) Get32(p);
	aLon = (TInt) Get32(p + 4);
	}
TInt CTransitFile::PatternTripStart(TInt aPattern) const{ return (TInt) Get32(Rec(EPatterns, aPattern, KPatternSize) + 12); }
TInt CTransitFile::PatternTripCount(TInt aPattern) const { return Get16(Rec(EPatterns, aPattern, KPatternSize) + 16); }
TInt CTransitFile::TimeAt(TInt aPattern, TInt aTrip, TInt aIdx) const
	{
	const TUint8* p = Rec(EPatterns, aPattern, KPatternSize);
	const TInt n = Get16(p + 2);
	const TInt ts = (TInt) Get32(p + 20);
	return Get16(iBase + iOffset[ETimes] + 2 * (ts + aTrip * n + aIdx));
	}
TInt CTransitFile::TripService(TInt aTrip) const { return Get16(Rec(ETrips, aTrip, KTripSize)); }
TInt CTransitFile::TripPattern(TInt aTrip) const { return Get16(Rec(ETrips, aTrip, KTripSize) + 2); }

TUint32 CTransitFile::FeedRealtimeUrl(TInt aFeed) const
	{
	if (aFeed < 0 || aFeed >= iCount[EFeeds])
		return 0;
	return Get32(Rec(EFeeds, aFeed, KFeedSize) + 4);
	}

TBool CTransitFile::ServiceOn(TInt aService, TInt aDay) const
	{
	if (aDay < 0 || aDay >= iDayCount || aService >= iCount[EServices])
		return EFalse;
	const TUint8* p = iBase + iOffset[EServices] + aService * iServiceBytes;
	return (p[aDay >> 3] >> (aDay & 7)) & 1;
	}

TInt CTransitFile::Today(TInt &aNowSecs) const
	{
	TTime now;
	now.HomeTime();
	const TTime epoch(TDateTime(1970, EJanuary, 0, 0, 0, 0, 0));
	const TInt days = now.DaysFrom(epoch).Int();
	const TDateTime d = now.DateTime();
	aNowSecs = d.Hour() * 3600 + d.Minute() * 60 + d.Second();
	return days - iBaseDay;
	}

TBool CTransitFile::IsExpired() const
	{
	TInt secs;
	return Today(secs) >= iDayCount;
	}

static TInt CompareDepartures(const TTransitDeparture &a, const TTransitDeparture &b)
	{
	return a.Time() - b.Time();
	}

void CTransitFile::DeparturesL(TInt aStop, TInt aFrom, TInt aWindow,
		RArray<TTransitDeparture> &aOut) const
	{
	aOut.Reset();
	TInt nowSecs;
	const TInt day = Today(nowSecs);
	const TInt group = StopGroup(aStop);
	const TInt n = iCount[EStops];
	for (TInt s = 0; s < n; s++)
		{
		if (s != aStop && StopGroup(s) != group)
			continue;
		const TUint8* rec = Rec(EStops, s, KStopSize);
		const TInt spStart = (TInt) Get32(rec + 24), spCount = Get16(rec + 28);
		for (TInt k = 0; k < spCount; k++)
			{
			const TUint8* sp = iBase + iOffset[EStopPat] + 4 * (spStart + k);
			const TInt pat = Get16(sp), idx = Get16(sp + 2);
			if (idx >= PatternStopCount(pat) - 1)
				continue; // the last stop: arrivals only
			const TInt t0 = PatternTripStart(pat), tc = PatternTripCount(pat);
			for (TInt t = 0; t < tc; t++)
				{
				const TInt svc = TripService(t0 + t);
				const TInt m = TimeAt(pat, t, idx) * 60;
				for (TInt back = 0; back <= 1; back++)
					{ // today's trips and yesterday's after midnight
					const TInt secs = m - back * 86400;
					if (secs < aFrom || secs > aFrom + aWindow || !ServiceOn(svc, day - back))
						continue;
					TTransitDeparture dep;
					dep.iTrip = t0 + t;
					dep.iPattern = pat;
					dep.iStop = s;
					dep.iIdx = idx;
					dep.iBack = back;
					dep.iSched = secs;
					dep.iLive = KTransitNoTime;
					aOut.AppendL(dep);
					}
				}
			}
		}
	aOut.Sort(TLinearOrder<TTransitDeparture>(CompareDepartures));
	}

TInt CTransitFile::FindTrip(const TDesC8 &aTripId) const
	{
	TInt lo = 0, hi = iCount[ETripIdx] - 1;
	while (lo <= hi)
		{
		const TInt mid = (lo + hi) / 2;
		const TInt trip = (TInt) Get32(iBase + iOffset[ETripIdx] + 4 * mid);
		if (trip < 0 || trip >= iCount[ETrips])
			return KErrNotFound;
		const TInt c = Str8(Get32(Rec(ETrips, trip, KTripSize) + 4)).Compare(aTripId);
		if (c == 0)
			return trip;
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid - 1;
		}
	return KErrNotFound;
	}

// --- journey planning: RAPTOR (Delling et al.), earliest arrival ------------

namespace
	{
	enum TLabelType { ELabNone, ELabAccess, ELabRide, ELabWalk, ELabCarry };
	class TLabel
		{
	public:
		TUint8 iType;
		TUint8 iBack;		// ride on yesterday's service day
		TUint16 iPattern;
		TUint16 iBoard;		// ride: boarding index; walk: from stop
		TUint16 iAlight;
		TInt iTrip;			// global
		};
	}

// A departure with the vehicle's live delay; aLo, aHi: CTransitLive::Range
static inline TInt LiveAt(const CTransitLive* aLive, TInt aLo, TInt aHi, TInt aTrip,
		TInt aIdx, TInt aBack, TInt aSched)
	{
	return aLo < aHi ? aLive->Time(aLo, aHi, aTrip, aIdx, aBack, aSched) : aSched;
	}

TBool CTransitFile::PlanL(TInt aLatA, TInt aLonA, TInt aLatB, TInt aLonB, TInt aDepart,
		RArray<TTransitLeg> &aLegs, TBool &aWalkOnly, const CTransitLive* aLive) const
	{
	aLegs.Reset();
	aWalkOnly = EFalse;
	TInt nowSecs;
	const TInt day = Today(nowSecs);
	const TInt ns = iCount[EStops];
	const TInt np = iCount[EPatterns];
	if (!ns || !np)
		return EFalse;

	TInt* arr = (TInt*) User::AllocLC((KRounds + 1) * ns * sizeof(TInt));
	TLabel* lab = (TLabel*) User::AllocLC((KRounds + 1) * ns * sizeof(TLabel));
	TInt* best = (TInt*) User::AllocLC(ns * sizeof(TInt));
	TInt* egress = (TInt*) User::AllocLC(ns * sizeof(TInt));
	TInt* queue = (TInt*) User::AllocLC(np * sizeof(TInt)); // earliest index per pattern
	TUint8* marked = (TUint8*) User::AllocLC(ns);
	RArray<TInt> markedList, nextMarked, touched;
	CleanupClosePushL(markedList);
	CleanupClosePushL(nextMarked);
	CleanupClosePushL(touched);
	for (TInt i = 0; i < (KRounds + 1) * ns; i++)
		{
		arr[i] = KInf;
		lab[i].iType = ELabNone;
		}
	for (TInt i = 0; i < ns; i++)
		{
		best[i] = KInf;
		egress[i] = -1;
		marked[i] = 0;
		}
	for (TInt i = 0; i < np; i++)
		queue[i] = -1;

	// walking to the first stop / from the last one
	TInt accessCount = 0, egressCount = 0;
	for (TInt s = 0; s < ns; s++)
		{
		if (!StopHasTimetable(s))
			continue;
		const TInt lat = StopLat(s), lon = StopLon(s);
		const TReal da = DistE5(aLatA, aLonA, lat, lon);
		if (da <= KTransitMaxWalk)
			{
			arr[s] = best[s] = aDepart + WalkSecs(da);
			lab[s].iType = ELabAccess;
			marked[s] = 1;
			markedList.AppendL(s);
			accessCount++;
			}
		const TReal db = DistE5(aLatB, aLonB, lat, lon);
		if (db <= KTransitMaxWalk)
			{
			egress[s] = WalkSecs(db);
			egressCount++;
			}
		}
	const TInt walkAll = aDepart + WalkSecs(DistE5(aLatA, aLonA, aLatB, aLonB));
	TInt target = walkAll, targetRound = -1, targetStop = -1;

	for (TInt k = 1; k <= KRounds && markedList.Count() && accessCount && egressCount; k++)
		{
		TInt* prev = arr + (k - 1) * ns;
		TInt* cur = arr + k * ns;
		TLabel* curLab = lab + k * ns;
		for (TInt s = 0; s < ns; s++)
			{ // what round k-1 reached stays reached
			if (prev[s] < cur[s])
				{
				cur[s] = prev[s];
				curLab[s].iType = ELabCarry;
				}
			}
		// patterns through the stops improved in the last round
		touched.Reset();
		for (TInt m = 0; m < markedList.Count(); m++)
			{
			const TInt s = markedList[m];
			marked[s] = 0;
			const TUint8* rec = Rec(EStops, s, KStopSize);
			const TInt spStart = (TInt) Get32(rec + 24), spCount = Get16(rec + 28);
			for (TInt j = 0; j < spCount; j++)
				{
				const TUint8* sp = iBase + iOffset[EStopPat] + 4 * (spStart + j);
				const TInt pat = Get16(sp), idx = Get16(sp + 2);
				if (queue[pat] < 0)
					{
					queue[pat] = idx;
					touched.AppendL(pat);
					}
				else if (idx < queue[pat])
					queue[pat] = idx;
				}
			}
		markedList.Reset();

		for (TInt q = 0; q < touched.Count(); q++)
			{
			const TInt pat = touched[q];
			const TInt from = queue[pat];
			queue[pat] = -1;
			const TInt n = PatternStopCount(pat);
			const TInt t0 = PatternTripStart(pat), tc = PatternTripCount(pat);
			TInt liveLo = 0, liveHi = 0; // the trips of the pattern on the road
			if (aLive)
				aLive->Range(t0, t0 + tc, liveLo, liveHi);
			TInt trip = -1, back = 0, board = -1;
			for (TInt i = from; i < n; i++)
				{
				const TInt s = PatternStop(pat, i);
				if (trip >= 0)
					{
					const TInt t = LiveAt(aLive, liveLo, liveHi, t0 + trip, i, back,
							TimeAt(pat, trip, i) * 60 - back * 86400);
					if (t < best[s] && t < target)
						{
						cur[s] = best[s] = t;
						TLabel &l = curLab[s];
						l.iType = ELabRide;
						l.iBack = (TUint8) back;
						l.iPattern = (TUint16) pat;
						l.iBoard = (TUint16) board;
						l.iAlight = (TUint16) i;
						l.iTrip = t0 + trip;
						if (!marked[s])
							{
							marked[s] = 1;
							markedList.AppendL(s);
							}
						}
					}
				// (re)board: the earliest trip leaving after round k-1's arrival
				if (i == n - 1 || prev[s] >= KInf)
					continue;
				const TInt ready = prev[s];
				const TInt current = trip >= 0 ? LiveAt(aLive, liveLo, liveHi, t0 + trip, i, back,
						TimeAt(pat, trip, i) * 60 - back * 86400) : KInf;
				if (ready >= current)
					continue;
				TInt bestT = current, bestTrip = -1, bestBack = 0;
				for (TInt t = 0; t < tc; t++)
					{
					const TInt m = TimeAt(pat, t, i) * 60;
					for (TInt b = 0; b <= 1; b++)
						{
						const TInt dep = LiveAt(aLive, liveLo, liveHi, t0 + t, i, b, m - b * 86400);
						if (dep >= ready && dep < bestT && ServiceOn(TripService(t0 + t), day - b))
							{
							bestT = dep;
							bestTrip = t;
							bestBack = b;
							}
						}
					}
				if (bestTrip >= 0)
					{
					trip = bestTrip;
					back = bestBack;
					board = i;
					}
				}
			}

		// footpaths from the stops reached by a ride
		nextMarked.Reset();
		for (TInt m = 0; m < markedList.Count(); m++)
			nextMarked.AppendL(markedList[m]);
		for (TInt m = 0; m < nextMarked.Count(); m++)
			{
			const TInt s = nextMarked[m];
			const TUint8* rec = Rec(EStops, s, KStopSize);
			const TInt fpCount = Get16(rec + 30), fpStart = (TInt) Get32(rec + 32);
			for (TInt j = 0; j < fpCount; j++)
				{
				const TUint8* w = iBase + iOffset[EWalks] + 4 * (fpStart + j);
				const TInt o = Get16(w), secs = Get16(w + 2);
				const TInt t = cur[s] + secs;
				if (o < ns && t < best[o] && t < target)
					{
					cur[o] = best[o] = t;
					TLabel &l = curLab[o];
					l.iType = ELabWalk;
					l.iBoard = (TUint16) s;
					if (!marked[o])
						{
						marked[o] = 1;
						markedList.AppendL(o);
						}
					}
				}
			}
		// to the destination
		for (TInt m = 0; m < markedList.Count(); m++)
			{
			const TInt s = markedList[m];
			if (egress[s] >= 0 && cur[s] + egress[s] < target)
				{
				target = cur[s] + egress[s];
				targetRound = k;
				targetStop = s;
				}
			}
		}

	if (targetRound < 0)
		{
		aWalkOnly = accessCount && egressCount; // walking beats every ride
		CleanupStack::PopAndDestroy(9, arr);
		return EFalse;
		}

	// legs, from the destination back
	TTransitLeg last;
	Mem::FillZ(&last, sizeof(last));
	last.iRide = EFalse;
	last.iFromStop = targetStop;
	last.iToStop = -1;
	last.iDepart = arr[targetRound * ns + targetStop];
	last.iArrive = target;
	aLegs.InsertL(last, 0);
	TInt k = targetRound, s = targetStop;
	for (TInt guard = 0; guard < 4 * (KRounds + 2) && k >= 0; guard++)
		{
		const TLabel &l = lab[k * ns + s];
		if (l.iType == ELabCarry)
			{
			k--;
			continue;
			}
		TTransitLeg leg;
		Mem::FillZ(&leg, sizeof(leg));
		leg.iToStop = s;
		leg.iArrive = arr[k * ns + s];
		if (l.iType == ELabRide)
			{
			leg.iRide = ETrue;
			leg.iPattern = l.iPattern;
			leg.iTrip = l.iTrip;
			leg.iBoardIdx = l.iBoard;
			leg.iAlightIdx = l.iAlight;
			leg.iFromStop = PatternStop(l.iPattern, l.iBoard);
			TInt lo = 0, hi = 0;
			if (aLive)
				aLive->Range(l.iTrip, l.iTrip + 1, lo, hi);
			leg.iDepart = LiveAt(aLive, lo, hi, l.iTrip, l.iBoard, l.iBack,
					TimeAt(l.iPattern, l.iTrip - PatternTripStart(l.iPattern), l.iBoard) * 60
					- l.iBack * 86400);
			leg.iLive = lo < hi && aLive->Trips()[lo].iBack == l.iBack;
			aLegs.InsertL(leg, 0);
			s = leg.iFromStop;
			k--;
			}
		else if (l.iType == ELabWalk)
			{
			leg.iRide = EFalse;
			leg.iFromStop = l.iBoard;
			leg.iDepart = arr[k * ns + l.iBoard];
			aLegs.InsertL(leg, 0);
			s = l.iBoard;
			}
		else // ELabAccess (round 0)
			{
			leg.iRide = EFalse;
			leg.iFromStop = -1;
			leg.iDepart = aDepart;
			aLegs.InsertL(leg, 0);
			break;
			}
		}
	// start walking just in time for the first ride
	if (aLegs.Count() >= 2 && !aLegs[0].iRide && aLegs[1].iRide)
		{
		const TInt walk = aLegs[0].iArrive - aLegs[0].iDepart;
		aLegs[0].iArrive = aLegs[1].iDepart;
		aLegs[0].iDepart = aLegs[1].iDepart - walk;
		}
	CleanupStack::PopAndDestroy(9, arr);
	return ETrue;
	}

// ---------------------------------------------------------------------------
// CTransitDb

CTransitDb::CTransitDb(RFs &aFs) :
		iFs(aFs)
	{
	}

CTransitDb* CTransitDb::NewL(RFs &aFs)
	{
	return new (ELeave) CTransitDb(aFs);
	}

CTransitDb::~CTransitDb()
	{
	delete iReader;
	iFiles.ResetAndDestroy();
	}

void CTransitDb::SetFolder(const TDesC &aFolder)
	{
	if (iLoaded && aFolder.CompareF(iFolder) == 0)
		return;
	iFolder.Copy(aFolder.Left(iFolder.MaxLength() - 1));
	if (iFolder.Length() && iFolder[iFolder.Length() - 1] != '\\')
		iFolder.Append('\\');
	Reload();
	}

void CTransitDb::Reload()
	{
	if (iReader)
		iReader->Stop();
	iFiles.ResetAndDestroy();
	TRAP_IGNORE(LoadL());
	iLoaded = ETrue;
	}

void CTransitDb::LoadL()
	{
	if (!iFolder.Length())
		return;
	TFileName pattern(iFolder);
	pattern.Append(KTrnPattern);
	CDir* dir = NULL;
	if (iFs.GetDir(pattern, KEntryAttNormal, ESortByName, dir) != KErrNone || !dir)
		return;
	CleanupStack::PushL(dir);
	CDesCArray* paths = new (ELeave) CDesCArrayFlat(4);
	CleanupStack::PushL(paths);
	for (TInt i = 0; i < dir->Count(); i++)
		{
		TFileName path(iFolder);
		path.Append((*dir)[i].iName);
		paths->AppendL(path);
		}
	if (!iReader)
		iReader = new (ELeave) CReader(*this);
	CleanupStack::Pop(paths);
	iReader->StartL(paths);
	CleanupStack::PopAndDestroy(dir);
	}

// e7: CTransitDb::CReader

CTransitDb::CReader::CReader(CTransitDb &aDb) :
		CActive(EPriorityLow),
		iDb(aDb),
		iPtr(NULL, 0)
	{
	CActiveScheduler::Add(this);
	}

CTransitDb::CReader::~CReader()
	{
	Stop();
	}

void CTransitDb::CReader::Stop()
	{
	Cancel();
	iFile.Close();
	delete iData;
	iData = NULL;
	delete iPaths;
	iPaths = NULL;
	}

void CTransitDb::CReader::StartL(CDesCArray* aPaths)
	{
	Stop();
	iPaths = aPaths;
	iNext = 0;
	NextL();
	}

// Opens the next file and starts reading all of it
void CTransitDb::CReader::NextL()
	{
	while (iPaths && iNext < iPaths->Count())
		{
		const TPtrC path((*iPaths)[iNext++]);
		iFile.Close();
		TInt size = 0;
		if (iFile.Open(iDb.iFs, path, EFileRead | EFileShareReadersOnly) != KErrNone
				|| iFile.Size(size) != KErrNone || size <= 0)
			continue;
		delete iData;
		iData = NULL;
		iData = HBufC8::New(size);
		if (!iData)
			continue; // too big for the memory now
		iPtr.Set(iData->Des());
		iSize = size;
		iFile.Read(iPtr, size, iStatus);
		SetActive();
		return;
		}
	iFile.Close();
	delete iPaths; // all read
	iPaths = NULL;
	}

void CTransitDb::CReader::RunL()
	{
	iFile.Close();
	HBufC8* data = iData;
	iData = NULL;
	if (iStatus.Int() == KErrNone && data && data->Length() == iSize)
		{
		CTransitFile* f = NULL;
		TRAPD(err, f = CTransitFile::NewL(data)); // (takes data)
		data = NULL;
		if (err == KErrNone)
			{
			if (iDb.iFiles.Append(f) != KErrNone)
				delete f;
			else
				iDb.iLoadedCallBack.CallBack();
			}
		}
	delete data;
	NextL();
	}

void CTransitDb::CReader::DoCancel()
	{
	iFile.ReadCancel();
	}

TInt CTransitDb::CReader::RunError(TInt /*aError*/)
	{
	TRAP_IGNORE(NextL());
	return KErrNone;
	}

CTransitFile* CTransitDb::FileNear(TInt aLat, TInt aLon) const
	{
	const TInt m = 2000; // ~2 km around the stops
	for (TInt i = 0; i < iFiles.Count(); i++)
		{
		const CTransitFile* f = iFiles[i];
		if (aLat >= f->iMinLat - m && aLat <= f->iMaxLat + m
				&& aLon >= f->iMinLon - m && aLon <= f->iMaxLon + m)
			return iFiles[i];
		}
	return NULL;
	}

// ---------------------------------------------------------------------------
// CTransitLive: GTFS-realtime trip updates (protocol buffers)

CTransitLive::CTransitLive()
	{
	}

CTransitLive* CTransitLive::NewL()
	{
	CTransitLive* self = new (ELeave) CTransitLive();
	CleanupStack::PushL(self);
	self->ConstructL();
	CleanupStack::Pop(self);
	return self;
	}

void CTransitLive::ConstructL()
	{
	CS60MapsAppUi* appUi = static_cast<CS60MapsAppUi*>(CCoeEnv::Static()->AppUi());
	iHttp = CHTTPClient2::NewL(this, appUi->iSockServ, appUi->iConn);
	iTimer = CPeriodic::NewL(CActive::EPriorityStandard);
	iTimeout = CPeriodic::NewL(CActive::EPriorityStandard);
	}

CTransitLive::~CTransitLive()
	{
	delete iTimeout;
	delete iTimer;
	delete iHttp;
	iBuf.Close();
	iTrips.Close();
	iObservers.Close();
	}

void CTransitLive::AddObserverL(MTransitLiveObserver* aObserver)
	{
	if (iObservers.Find(aObserver) < 0)
		iObservers.AppendL(aObserver);
	}

void CTransitLive::RemoveObserver(MTransitLiveObserver* aObserver)
	{
	const TInt i = iObservers.Find(aObserver);
	if (i >= 0)
		iObservers.Remove(i);
	}

// The first feed of the file with a live URL
static TPtrC8 LiveUrl(const CTransitFile* aFile)
	{
	for (TInt i = 0; aFile && i < aFile->FeedCount(); i++)
		{
		TPtrC8 url(aFile->Str8(aFile->FeedRealtimeUrl(i)));
		if (url.Length())
			return url;
		}
	return TPtrC8();
	}

TBool CTransitLive::HasFeed(const CTransitFile* aFile) const
	{
	return LiveUrl(aFile).Length() > 0;
	}

void CTransitLive::Watch(CTransitFile* aFile)
	{
	iTimer->Cancel();
	iWatchFile = NULL;
	if (!HasFeed(aFile))
		return;
	iWatchFile = aFile;
	TRAP_IGNORE(RefreshL(aFile, KLiveIntervalUs / 1000000 - 10));
	iTimer->Start(KLiveIntervalUs, KLiveIntervalUs, TCallBack(OnTimer, this));
	}

void CTransitLive::Unwatch()
	{ // a running fetch goes on: a journey plan may wait for it
	iTimer->Cancel();
	iWatchFile = NULL;
	}

TInt CTransitLive::OnTimer(TAny* aSelf)
	{
	CTransitLive* self = static_cast<CTransitLive*>(aSelf);
	if (self->iWatchFile)
		TRAP_IGNORE(self->RefreshL(self->iWatchFile, KLiveIntervalUs / 1000000 - 10));
	return 0;
	}

TBool CTransitLive::HasData(const CTransitFile* aFile, TInt aMaxAgeSecs) const
	{
	if (!aFile || aFile != iDataFile)
		return EFalse;
	TTime now;
	now.UniversalTime();
	TTimeIntervalSeconds age;
	if (now.SecondsFrom(iDataTime, age) != KErrNone)
		return EFalse;
	return age.Int() >= -60 && age.Int() <= aMaxAgeSecs;
	}

TBool CTransitLive::RefreshL(CTransitFile* aFile, TInt aMaxAgeSecs)
	{
	TPtrC8 url(LiveUrl(aFile));
	if (!url.Length() || HasData(aFile, aMaxAgeSecs))
		return EFalse;
	if (iFetching)
		{
		if (iFetchFile == aFile)
			return ETrue; // the waiter is told when it ends
		Done(EFalse, ETrue); // another city: that one is not wanted any more
		}
	if (RecentlyFailed())
		return EFalse; // offline / no answer a moment ago: don't make anyone wait
	iBuf.Close();
	iOk = EFalse;
	iFetchFile = aFile;
	if (iHttp->IsRequestActive())
		iHttp->CancelRequest();
	iHttp->GetL(url);
	iFetching = ETrue;
	iTimeout->Cancel();
	iTimeout->Start(KTimeoutUs, KTimeoutUs, TCallBack(OnTimeout, this));
	return ETrue;
	}

TInt CTransitLive::OnTimeout(TAny* aSelf)
	{ // a slow link: plan without, try again next time
	CTransitLive* self = static_cast<CTransitLive*>(aSelf);
	self->Done(EFalse, ETrue);
	return 0;
	}

TBool CTransitLive::RecentlyFailed() const
	{
	if (iFailTime == 0)
		return EFalse;
	TTime now;
	now.UniversalTime();
	TTimeIntervalSeconds s;
	return now.SecondsFrom(iFailTime, s) == KErrNone && s.Int() >= 0 && s.Int() < KRetrySecs;
	}

void CTransitLive::Done(TBool aOk, TBool aCancel)
	{
	if (!iFetching)
		return;
	iFetching = EFalse;
	iTimeout->Cancel();
	iBuf.Close();
	if (aOk)
		iFailTime = 0;
	else
		iFailTime.UniversalTime();
	if (aCancel && iHttp->IsRequestActive()) // (not from the HTTP callbacks)
		iHttp->CancelRequest();
	for (TInt i = iObservers.Count() - 1; i >= 0; i--)
		if (i < iObservers.Count())
			iObservers[i]->OnTransitLiveUpdated(aOk);
	}

void CTransitLive::OnHTTPHeadersRecieved(const RHTTPTransaction aTransaction)
	{
	iOk = aTransaction.Response().StatusCode() == 200;
	}

void CTransitLive::OnHTTPResponseDataChunkRecieved(const RHTTPTransaction /*aTransaction*/,
		const TDesC8 &aDataChunk, TInt anOverallDataSize, TBool /*anIsLastChunk*/)
	{
	if (!iOk || !iFetching)
		return;
	if (iBuf.MaxLength() - iBuf.Length() < aDataChunk.Length())
		{
		const TInt want = Max(iBuf.Length() + aDataChunk.Length(),
				Max(anOverallDataSize, 2 * iBuf.MaxLength()));
		if (want > KMaxFeedBytes || iBuf.ReAlloc(want) != KErrNone)
			{ // too big for the phone
			iOk = EFalse;
			iBuf.Close();
			return;
			}
		}
	iBuf.Append(aDataChunk);
	}

void CTransitLive::OnHTTPResponse(const RHTTPTransaction /*aTransaction*/)
	{
	if (!iFetching)
		return;
	TBool ok = EFalse;
	if (iOk && iFetchFile)
		{
		TRAPD(err, ParseL(iBuf));
		if (err == KErrNone)
			{
			iDataFile = iFetchFile;
			iDataTime.UniversalTime();
			ok = ETrue;
			}
		else
			{
			iTrips.Reset();
			iDataFile = NULL;
			}
		}
	Done(ok);
	}

void CTransitLive::OnHTTPError(TInt /*aError*/, const RHTTPTransaction /*aTransaction*/)
	{
	Done(EFalse); // try again on the next tick / plan
	}

// --- protocol buffers: just what the realtime feeds need ---

namespace
	{
	class TPbReader
		{
	public:
		TPbReader(const TDesC8 &aData) : iP(aData.Ptr()), iEnd(aData.Ptr() + aData.Length()) {}
		TUint64 VarintL()
			{
			TUint64 v = 0;
			for (TInt shift = 0; shift < 64; shift += 7)
				{
				if (iP >= iEnd)
					User::Leave(KErrCorrupt);
				const TUint8 b = *iP++;
				v |= (TUint64) (b & 0x7F) << shift;
				if (!(b & 0x80))
					return v;
				}
			User::Leave(KErrCorrupt);
			return 0;
			}
		// next field: number and wire type; wire types 1, 2, 5: the bytes
		TBool NextL(TInt &aField, TInt &aWire, TPtrC8 &aBytes, TUint64 &aValue)
			{
			if (iP >= iEnd)
				return EFalse;
			const TUint64 key = VarintL();
			aField = (TInt) (key >> 3);
			aWire = (TInt) (key & 7);
			switch (aWire)
				{
				case 0: aValue = VarintL(); break;
				case 1: BytesL(8, aBytes); break;
				case 5: BytesL(4, aBytes); break;
				case 2:
					{
					const TUint64 len = VarintL();
					if (len > (TUint64) (iEnd - iP))
						User::Leave(KErrCorrupt);
					BytesL((TInt) len, aBytes);
					break;
					}
				default: User::Leave(KErrCorrupt);
				}
			return ETrue;
			}
	private:
		void BytesL(TInt n, TPtrC8 &aBytes)
			{
			if (n > iEnd - iP)
				User::Leave(KErrCorrupt);
			aBytes.Set(iP, n);
			iP += n;
			}
		const TUint8* iP;
		const TUint8* iEnd;
		};

	// StopTimeEvent: time (2) or delay (1)
	void EventL(const TDesC8 &aEvent, TInt64 &aTime, TInt &aDelay, TBool &aHasDelay)
		{
		TPbReader r(aEvent);
		TInt f, w;
		TPtrC8 b;
		TUint64 v = 0;
		while (r.NextL(f, w, b, v))
			{
			if (f == 2 && w == 0)
				aTime = (TInt64) v;
			else if (f == 1 && w == 0)
				{
				aDelay = (TInt) (TInt32) (TUint32) v; // int32 (negative: 10 bytes)
				aHasDelay = ETrue;
				}
			}
		}

	// TripDescriptor.trip_id
	TPtrC8 TripIdL(const TDesC8 &aTrip)
		{
		TPbReader r(aTrip);
		TInt f, w;
		TPtrC8 b, id;
		TUint64 v;
		while (r.NextL(f, w, b, v))
			if (f == 1 && w == 2)
				id.Set(b);
		return id;
		}

	TReal32 Float(const TDesC8 &aBytes)
		{
		TUint32 u = aBytes[0] | (aBytes[1] << 8) | (aBytes[2] << 16) | ((TUint32) aBytes[3] << 24);
		TReal32 r;
		Mem::Copy(&r, &u, 4);
		return r;
		}

	TInt CompareTrips(const CTransitLive::TTrip &a, const CTransitLive::TTrip &b)
		{
		return a.iTrip - b.iTrip;
		}
	}

// Pattern index of a GTFS stop id in a trip's pattern, from aFrom; -1
static TInt PatternIndex(const CTransitFile* aFile, TInt aPattern, const TDesC8 &aStopId, TInt aFrom = 0)
	{
	const TInt n = aFile->PatternStopCount(aPattern);
	for (TInt i = Max(0, aFrom); i < n; i++)
		if (aFile->Str8(aFile->StopGtfsId(aFile->PatternStop(aPattern, i))) == aStopId)
			return i;
	return -1;
	}

// The service day (0: today, 1: yesterday's after midnight) whose trip runs
// nearest to aTime at pattern index aIdx
static TInt NearestBack(const CTransitFile* aFile, TInt aPattern, TInt aTripInPattern,
		TInt aIdx, TInt aTime)
	{
	const TInt d0 = aTime - aFile->SchedAt(aPattern, aTripInPattern, aIdx, 0);
	const TInt d1 = aTime - aFile->SchedAt(aPattern, aTripInPattern, aIdx, 1);
	return Abs(d1) < Abs(d0) ? 1 : 0;
	}

void CTransitLive::ParseL(const TDesC8 &aFeed)
	{
	const CTransitFile* file = iFetchFile;
	iTrips.Reset();
	// POSIX seconds -> seconds after local midnight
	TTime now;
	now.HomeTime();
	const TTime epoch(TDateTime(1970, EJanuary, 0, 0, 0, 0, 0));
	const TInt64 localMidnight = (TInt64) now.DaysFrom(epoch).Int() * 86400;
	const TInt64 utcOffset = User::UTCOffset().Int();
	TInt nowSecs;
	file->Today(nowSecs);
	const TInt KMaxDelay = 3 * 3600; // more: a wrong match

	TPbReader feed(aFeed);
	TInt f, w;
	TPtrC8 b;
	TUint64 v;
	while (feed.NextL(f, w, b, v))
		{
		if (f != 2 || w != 2)
			continue; // FeedMessage.entity
		TPbReader ent(b);
		TInt f2, w2;
		TPtrC8 b2;
		TUint64 v2;
		while (ent.NextL(f2, w2, b2, v2))
			{
			if (w2 != 2 || (f2 != 3 && f2 != 4))
				continue; // FeedEntity.trip_update (3) / vehicle (4)
			TPtrC8 tripId, stopId;
			TInt64 time = 0;		// POSIX
			TInt delay = 0, status = 2;
			TBool hasDelay = EFalse, hasPos = EFalse;
			TReal32 lat = 0, lon = 0;
			TPbReader r(b2);
			TInt f3, w3;
			TPtrC8 b3;
			TUint64 v3;
			while (r.NextL(f3, w3, b3, v3))
				{
				if (f3 == 1 && w3 == 2)
					tripId.Set(TripIdL(b3));
				else if (f2 == 3 && f3 == 2 && w3 == 2 && !stopId.Length())
					{ // trip update: the first stop_time_update (the next stop)
					TPbReader stu(b3);
					TInt f4, w4;
					TPtrC8 b4;
					TUint64 v4;
					TInt64 arr = 0, dep = 0;
					TInt dArr = 0, dDep = 0;
					TBool hArr = EFalse, hDep = EFalse;
					while (stu.NextL(f4, w4, b4, v4))
						{
						if (f4 == 2 && w4 == 2)
							EventL(b4, arr, dArr, hArr);
						else if (f4 == 3 && w4 == 2)
							EventL(b4, dep, dDep, hDep);
						else if (f4 == 4 && w4 == 2)
							stopId.Set(b4);
						}
					time = dep ? dep : arr;
					hasDelay = !time && (hDep || hArr);
					delay = hDep ? dDep : dArr;
					}
				else if (f2 == 4)
					{ // vehicle position
					if (f3 == 2 && w3 == 2)
						{ // Position: latitude (1), longitude (2), floats
						TPbReader pos(b3);
						TInt f4, w4;
						TPtrC8 b4;
						TUint64 v4;
						while (pos.NextL(f4, w4, b4, v4))
							if (w4 == 5 && f4 == 1)
								lat = Float(b4), hasPos = ETrue;
							else if (w4 == 5 && f4 == 2)
								lon = Float(b4);
						}
					else if (f3 == 4 && w3 == 0)
						status = (TInt) v3; // 0 incoming at, 1 stopped at, 2 in transit to
					else if (f3 == 5 && w3 == 0)
						time = (TInt64) v3;
					else if (f3 == 7 && w3 == 2)
						stopId.Set(b3);
					}
				}
			if (!tripId.Length() || !stopId.Length())
				continue;
			const TInt trip = file->FindTrip(tripId);
			if (trip < 0)
				continue;
			const TInt pat = file->TripPattern(trip);
			const TInt tip = trip - file->PatternTripStart(pat);
			const TInt j = PatternIndex(file, pat, stopId);
			if (j < 0)
				continue;
			const TInt at = time ? (TInt) (time + utcOffset - localMidnight) : nowSecs;
			TTrip t;
			t.iTrip = trip;
			t.iNext = j;
			if (f2 == 3)
				{ // the operator's prediction at the next stop
				if (hasDelay)
					{
					t.iBack = NearestBack(file, pat, tip, j, nowSecs);
					t.iDelay = delay;
					}
				else if (time)
					{
					t.iBack = NearestBack(file, pat, tip, j, at);
					t.iDelay = at - file->SchedAt(pat, tip, j, t.iBack);
					}
				else
					continue;
				}
			else
				{ // where the vehicle is against the timetable at time "at"
				t.iBack = NearestBack(file, pat, tip, j, at);
				const TInt sj = file->SchedAt(pat, tip, j, t.iBack);
				if (status == 1 || j == 0)
					t.iDelay = Max(0, at - sj); // waits at the stop / for the start
				else
					{ // between stop j-1 and j: by the distances
					const TInt si = file->SchedAt(pat, tip, j - 1, t.iBack);
					TReal frac = 0.5;
					if (hasPos)
						{
						const TInt la = (TInt) (lat * 1e5), lo = (TInt) (lon * 1e5);
						const TInt a = file->PatternStop(pat, j - 1), c = file->PatternStop(pat, j);
						const TReal da = DistE5(file->StopLat(a), file->StopLon(a), la, lo);
						const TReal dc = DistE5(file->StopLat(c), file->StopLon(c), la, lo);
						if (da + dc > 1)
							frac = da / (da + dc);
						}
					t.iDelay = at - (si + (TInt) (frac * (sj - si)));
					}
				}
			if (Abs(t.iDelay) > KMaxDelay)
				continue;
			iTrips.AppendL(t);
			}
		}
	iTrips.Sort(TLinearOrder<TTrip>(CompareTrips));
	for (TInt i = iTrips.Count() - 1; i > 0; i--) // a trip twice: the first
		if (iTrips[i].iTrip == iTrips[i - 1].iTrip)
			iTrips.Remove(i);
	}

TInt CTransitLive::Find(TInt aLo, TInt aHi, TInt aTrip) const
	{
	TInt lo = aLo, hi = aHi - 1;
	while (lo <= hi)
		{
		const TInt mid = (lo + hi) >> 1;
		const TInt t = iTrips[mid].iTrip;
		if (t == aTrip)
			return mid;
		if (t < aTrip)
			lo = mid + 1;
		else
			hi = mid - 1;
		}
	return -1;
	}

void CTransitLive::Range(TInt aFirst, TInt aEnd, TInt &aLo, TInt &aHi) const
	{ // lower bounds of aFirst and aEnd
	TInt bound[2] = { aFirst, aEnd };
	TInt out[2];
	for (TInt k = 0; k < 2; k++)
		{
		TInt lo = 0, hi = iTrips.Count();
		while (lo < hi)
			{
			const TInt mid = (lo + hi) >> 1;
			if (iTrips[mid].iTrip < bound[k])
				lo = mid + 1;
			else
				hi = mid;
			}
		out[k] = lo;
		}
	aLo = out[0];
	aHi = out[1];
	}

TInt CTransitLive::Time(TInt aLo, TInt aHi, TInt aTrip, TInt aIdx, TInt aBack, TInt aSched) const
	{
	const TInt k = aLo < aHi ? Find(aLo, aHi, aTrip) : -1;
	if (k < 0 || iTrips[k].iBack != aBack)
		return aSched;
	const TTrip &t = iTrips[k];
	return aIdx < t.iNext ? KTransitPassed : aSched + t.iDelay;
	}

void CTransitLive::ApplyL(RArray<TTransitDeparture> &aOut, TInt aStop, TInt aFrom, TInt aWindow) const
	{
	const CTransitFile* f = iDataFile;
	if (!f)
		return;
	for (TInt i = aOut.Count() - 1; i >= 0; i--)
		{
		TTransitDeparture &d = aOut[i];
		const TInt k = Find(0, iTrips.Count(), d.iTrip);
		if (k < 0 || iTrips[k].iBack != d.iBack)
			continue;
		const TInt t = Time(k, k + 1, d.iTrip, d.iIdx, d.iBack, d.iSched);
		if (t == KTransitPassed)
			aOut.Remove(i);
		else
			d.iLive = t;
		}
	// late from before the window
	const TInt group = f->StopGroup(aStop);
	for (TInt k = 0; k < iTrips.Count(); k++)
		{
		const TTrip &t = iTrips[k];
		if (t.iDelay <= 0)
			continue;
		const TInt pat = f->TripPattern(t.iTrip);
		const TInt tip = t.iTrip - f->PatternTripStart(pat);
		const TInt n = f->PatternStopCount(pat);
		for (TInt i = Max(0, t.iNext); i < n - 1; i++)
			{
			const TInt s = f->PatternStop(pat, i);
			if (s != aStop && f->StopGroup(s) != group)
				continue;
			const TInt sched = f->SchedAt(pat, tip, i, t.iBack);
			const TInt live = sched + t.iDelay;
			if (sched >= aFrom || live < aFrom || live > aFrom + aWindow)
				continue; // in the list already / not in the window
			TTransitDeparture d;
			d.iTrip = t.iTrip;
			d.iPattern = pat;
			d.iStop = s;
			d.iIdx = i;
			d.iBack = t.iBack;
			d.iSched = sched;
			d.iLive = live;
			aOut.AppendL(d);
			}
		}
	aOut.Sort(TLinearOrder<TTransitDeparture>(CompareDepartures));
	}

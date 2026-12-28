/*
 ============================================================================
 Name		: SpeedLimits.cpp
 Description : e7: offline road speed limits (see SpeedLimits.h and
               tools/speedlimits/extract_speedlimits.py for the file format)
 ============================================================================
 */

#include "SpeedLimits.h"
#include <e32math.h>

_LIT8(KSplMagic, "SPL1");
_LIT(KSplPattern, "*.spl");
const TInt KHeaderSize = 40;
const TInt KMaxCells = 6;
const TReal KMaxRoadDistance = 25.0;	// metres: farther away is "no road"
const TReal KDirectionPenalty = 15.0;	// metres added for a road at 90 degrees
const TReal KStickyBonus = 4.0;			// metres, keeps the current road at junctions

static TUint16 Get16(const TUint8* p) { return (TUint16) (p[0] | (p[1] << 8)); }
static TInt16 GetS16(const TUint8* p) { return (TInt16) Get16(p); }
static TUint32 Get32(const TUint8* p)
	{ return p[0] | (p[1] << 8) | (p[2] << 16) | ((TUint32) p[3] << 24); }

static TInt FloorDiv(TInt a, TInt b) // b > 0
	{
	return a >= 0 ? a / b : -((-a + b - 1) / b);
	}

CSpeedLimitDb::CSpeedLimitDb(RFs &aFs) :
		iFs(aFs), iLastFile(-1)
	{
	}

CSpeedLimitDb* CSpeedLimitDb::NewL(RFs &aFs)
	{
	return new (ELeave) CSpeedLimitDb(aFs);
	}

CSpeedLimitDb::~CSpeedLimitDb()
	{
	CloseFiles();
	iFiles.Close();
	iCells.Close();
	}

void CSpeedLimitDb::SetFolder(const TDesC &aFolder)
	{
	if (iOpened && aFolder.CompareF(iFolder) == 0)
		return;
	CloseFiles();
	iFolder.Copy(aFolder.Left(iFolder.MaxLength() - 1));
	if (iFolder.Length() && iFolder[iFolder.Length() - 1] != '\\')
		iFolder.Append('\\');
	TRAP_IGNORE(OpenFilesL());
	iOpened = ETrue; // tried; a new folder setting tries again
	}

void CSpeedLimitDb::CloseFiles()
	{
	for (TInt i = 0; i < iCells.Count(); i++)
		delete iCells[i].iData;
	iCells.Reset();
	for (TInt i = 0; i < iFiles.Count(); i++)
		iFiles[i].iFile.Close();
	iFiles.Reset();
	iLastFile = -1;
	iOpened = EFalse;
	}

void CSpeedLimitDb::OpenFilesL()
	{
	if (!iFolder.Length())
		return;
	TFileName pattern(iFolder);
	pattern.Append(KSplPattern);
	CDir* dir = NULL;
	if (iFs.GetDir(pattern, KEntryAttNormal, ESortByName, dir) != KErrNone || !dir)
		return;
	CleanupStack::PushL(dir);
	for (TInt i = 0; i < dir->Count(); i++)
		{
		TFileName path(iFolder);
		path.Append((*dir)[i].iName);
		TSplFile f;
		if (f.iFile.Open(iFs, path, EFileRead | EFileShareReadersOnly) != KErrNone)
			continue;
		TBuf8<KHeaderSize> h;
		if (f.iFile.Read(0, h, KHeaderSize) != KErrNone || h.Length() < KHeaderSize
				|| h.Left(4) != KSplMagic())
			{
			f.iFile.Close();
			continue;
			}
		const TUint8* p = h.Ptr();
		f.iMinLat = (TInt) Get32(p + 8);
		f.iMinLon = (TInt) Get32(p + 12);
		f.iMaxLat = (TInt) Get32(p + 16);
		f.iMaxLon = (TInt) Get32(p + 20);
		f.iCellSize = Get32(p + 24);
		f.iCount = Get32(p + 28);
		f.iIndexOffset = Get32(p + 32);
		if (!f.iCellSize || iFiles.Append(f) != KErrNone)
			f.iFile.Close();
		}
	CleanupStack::PopAndDestroy(dir);
	}

// Binary search of the cell index in the file
TBool CSpeedLimitDb::FindCellL(TInt aFile, TUint32 aKey, TUint32 &aOffset, TUint32 &aEnd)
	{
	TSplFile &f = iFiles[aFile];
	TInt lo = 0, hi = (TInt) f.iCount - 1;
	TBuf8<16> e;
	while (lo <= hi)
		{
		const TInt mid = (lo + hi) / 2;
		User::LeaveIfError(f.iFile.Read(f.iIndexOffset + mid * 8, e, 16));
		if (e.Length() < 16)
			User::Leave(KErrCorrupt);
		const TUint32 k = Get32(e.Ptr());
		if (k == aKey)
			{
			aOffset = Get32(e.Ptr() + 4);
			aEnd = Get32(e.Ptr() + 12); // the next entry (or the sentinel)
			return aEnd > aOffset;
			}
		if (k < aKey)
			lo = mid + 1;
		else
			hi = mid - 1;
		}
	return EFalse;
	}

const TDesC8* CSpeedLimitDb::CellL(TInt aFile, TUint32 aKey)
	{
	for (TInt i = 0; i < iCells.Count(); i++)
		if (iCells[i].iFile == aFile && iCells[i].iKey == aKey)
			{
			iCells[i].iUsed = ++iUseCounter;
			return iCells[i].iData;
			}
	TCell c;
	c.iFile = aFile;
	c.iKey = aKey;
	c.iData = NULL;
	c.iUsed = ++iUseCounter;
	TUint32 offset, end;
	if (FindCellL(aFile, aKey, offset, end) && end - offset < 1024 * 1024)
		{
		c.iData = HBufC8::NewLC(end - offset);
		TPtr8 ptr(c.iData->Des());
		User::LeaveIfError(iFiles[aFile].iFile.Read(offset, ptr, end - offset));
		CleanupStack::Pop(c.iData);
		}
	if (iCells.Count() >= KMaxCells)
		{ // drop the least recently used
		TInt lru = 0;
		for (TInt i = 1; i < iCells.Count(); i++)
			if (iCells[i].iUsed < iCells[lru].iUsed)
				lru = i;
		delete iCells[lru].iData;
		iCells.Remove(lru);
		}
	if (iCells.Append(c) != KErrNone)
		{
		delete c.iData;
		return NULL;
		}
	return c.iData;
	}

TBool CSpeedLimitDb::Lookup(TReal64 aLat, TReal64 aLon, TReal aCourse, TInt &aLimit, TBool &aMph)
	{
	aLimit = KSpeedLimitUnknown;
	aMph = EFalse;
	if (!iFiles.Count())
		return EFalse;
	TBool found = EFalse;
	TRAPD(err, found = MatchL(aLat, aLon, aCourse, aLimit, aMph));
	return err == KErrNone && found;
	}

TBool CSpeedLimitDb::MatchL(TReal64 aLat, TReal64 aLon, TReal aCourse, TInt &aLimit, TBool &aMph)
	{
	const TInt lat = (TInt) (aLat * 1e5 + (aLat >= 0 ? 0.5 : -0.5));
	const TInt lon = (TInt) (aLon * 1e5 + (aLon >= 0 ? 0.5 : -0.5));
	TReal cosLat;
	Math::Cos(cosLat, aLat * KPi / 180);
	const TReal ky = 1.11195, kx = ky * cosLat; // metres per 1e-5 degree
	const TBool haveCourse = !Math::IsNaN(aCourse);
	TReal cs = 0, cc = 1; // course as a unit vector (x east, y north)
	if (haveCourse)
		{
		Math::Sin(cs, aCourse * KPi / 180);
		Math::Cos(cc, aCourse * KPi / 180);
		}

	TReal bestScore = KMaxTReal;
	TInt bestFwd = 0, bestBwd = 0, bestFlags = 0, bestFile = -1, bestOffset = 0;
	TUint32 bestKey = 0;
	TBool bestForward = ETrue;
	for (TInt fi = 0; fi < iFiles.Count(); fi++)
		{
		const TSplFile &f = iFiles[fi];
		const TInt m = 100; // ~100 m outside the file's roads: nothing there
		if (lat < f.iMinLat - m || lat > f.iMaxLat + m || lon < f.iMinLon - m || lon > f.iMaxLon + m)
			continue;
		const TInt cy = FloorDiv(lat, f.iCellSize), cx = FloorDiv(lon, f.iCellSize);
		const TUint32 key = (TUint32) ((cy + 9000) * 36000 + (cx + 18000));
		const TDesC8* cell = CellL(fi, key);
		if (!cell || cell->Length() < 2)
			continue;
		const TUint8* base = cell->Ptr();
		const TUint8* p = base;
		const TUint8* end = base + cell->Length();
		// position relative to the cell corner, in metres
		const TReal px = (lon - cx * (TInt) f.iCellSize) * kx;
		const TReal py = (lat - cy * (TInt) f.iCellSize) * ky;
		TInt lines = Get16(p);
		p += 2;
		while (lines-- > 0 && p + 4 <= end)
			{
			const TInt offset = p - base;
			const TInt fwd = p[0], bwd = p[1], flags = p[2], n = p[3];
			p += 4;
			if (p + n * 4 > end)
				User::Leave(KErrCorrupt);
			for (TInt i = 0; i + 1 < n; i++)
				{
				const TReal ax = GetS16(p + i * 4 + 2) * kx - px, ay = GetS16(p + i * 4) * ky - py;
				const TReal bx = GetS16(p + i * 4 + 6) * kx - px, by = GetS16(p + i * 4 + 4) * ky - py;
				const TReal dx = bx - ax, dy = by - ay;
				const TReal len2 = dx * dx + dy * dy;
				TReal t = len2 > 0 ? -(ax * dx + ay * dy) / len2 : 0;
				t = t < 0 ? 0 : (t > 1 ? 1 : t);
				const TReal qx = ax + t * dx, qy = ay + t * dy;
				TReal dist;
				Math::Sqrt(dist, qx * qx + qy * qy);
				if (dist > KMaxRoadDistance)
					continue;
				TReal score = dist;
				TBool forward = ETrue;
				if (haveCourse && len2 > 0)
					{
					TReal len;
					Math::Sqrt(len, len2);
					const TReal dot = (dx * cs + dy * cc) / len; // cos of the angle
					forward = dot >= 0;
					score += KDirectionPenalty * (1 - (dot >= 0 ? dot : -dot));
					}
				if (fi == iLastFile && key == iLastKey && offset == iLastOffset)
					score -= KStickyBonus;
				if (score < bestScore)
					{
					bestScore = score;
					bestFwd = fwd;
					bestBwd = bwd;
					bestFlags = flags;
					bestForward = forward;
					bestFile = fi;
					bestKey = key;
					bestOffset = offset;
					}
				}
			p += n * 4;
			}
		}
	if (bestFile < 0)
		{
		iLastFile = -1;
		return EFalse;
		}
	iLastFile = bestFile;
	iLastKey = bestKey;
	iLastOffset = bestOffset;
	TInt limit = bestForward ? bestFwd : bestBwd;
	if (!limit) // one-way roads have one direction only; course noise
		limit = bestForward ? bestBwd : bestFwd;
	aLimit = limit;
	aMph = (bestFlags & 1) != 0;
	return ETrue;
	}

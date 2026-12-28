/*
 ============================================================================
 Name		: SpeedLimits.h
 Description : e7: offline road speed limits from .spl files made by
               tools/speedlimits/extract_speedlimits.py (OpenStreetMap
               maxspeed). Every *.spl file in the configured folder is used;
               only the ~1 km grid cell around the position is read.
 ============================================================================
 */

#ifndef SPEEDLIMITS_H
#define SPEEDLIMITS_H

#include <e32base.h>
#include <f32file.h>

const TInt KSpeedLimitUnknown = 0;
const TInt KSpeedLimitNone = 255; // e.g. German Autobahn

class CSpeedLimitDb : public CBase
	{
public:
	static CSpeedLimitDb* NewL(RFs &aFs);
	~CSpeedLimitDb();

	// Folder with the .spl files; files are (re)opened when it changes
	void SetFolder(const TDesC &aFolder);
	// Close the files: the next SetFolder() looks for them again
	inline void Reload() { CloseFiles(); }
	inline TInt FileCount() const { return iFiles.Count(); }

	// Limit of the road at the position. aCourse: degrees from north, NaN
	// when unknown (standing). aLimit: KSpeedLimitUnknown, KSpeedLimitNone
	// or the value in km/h (aMph: in mph). Returns EFalse when no road from
	// the files is near.
	TBool Lookup(TReal64 aLat, TReal64 aLon, TReal aCourse, TInt &aLimit, TBool &aMph);

private:
	CSpeedLimitDb(RFs &aFs);
	void OpenFilesL();
	void CloseFiles();
	const TDesC8* CellL(TInt aFile, TUint32 aKey);
	TBool FindCellL(TInt aFile, TUint32 aKey, TUint32 &aOffset, TUint32 &aEnd);
	TBool MatchL(TReal64 aLat, TReal64 aLon, TReal aCourse, TInt &aLimit, TBool &aMph);

	class TSplFile
		{
	public:
		RFile iFile;
		TInt iMinLat, iMinLon, iMaxLat, iMaxLon; // 1e-5 degrees
		TUint32 iCellSize, iCount, iIndexOffset;
		};
	class TCell
		{
	public:
		TInt iFile;
		TUint32 iKey;
		HBufC8* iData; // NULL: no such cell in the file
		TUint iUsed;
		};

	RFs &iFs;
	TFileName iFolder;
	TBool iOpened;
	RArray<TSplFile> iFiles;
	RArray<TCell> iCells; // a few recently used cells
	TUint iUseCounter;
	// last matched road (sticky at junctions): file, cell key, offset in cell
	TInt iLastFile;
	TUint32 iLastKey;
	TInt iLastOffset;
	};

#endif // SPEEDLIMITS_H

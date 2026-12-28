/*
 * History.h
 *
 * e7 branch: places the user asked directions to, most recent first.
 * Kept in a small UTF-8 text file ("lat;lon;name" per line) next to the
 * settings file.
 */

#ifndef HISTORY_H_
#define HISTORY_H_

#include <e32base.h>
#include <f32file.h>
#include <lbsposition.h>

class CDirectionsHistory : public CBase
	{
public:
	static CDirectionsHistory* NewL(RFs& aFs, const TDesC& aFileName);
	~CDirectionsHistory();

	inline TInt Count() const
		{ return iItems.Count(); }
	const TDesC& Name(TInt aIndex) const;
	TCoordinate Coord(TInt aIndex) const;

	// Puts the place on top (an entry at the same spot moves up)
	void AddL(const TDesC& aName, const TCoordinate& aCoord);

private:
	CDirectionsHistory(RFs& aFs);
	void ConstructL(const TDesC& aFileName);
	void LoadL();
	void SaveL();

	struct TItem
		{
		TBuf<128> iName;
		TReal64 iLat;
		TReal64 iLon;
		};
	RFs& iFs;
	TFileName iFileName;
	RArray<TItem> iItems;
	};

#endif /* HISTORY_H_ */

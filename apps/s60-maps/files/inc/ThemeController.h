/*
 ============================================================================
 Name		: ThemeController.h
 Description : e7: decides day (light UI + normal map) or night (dark UI +
               night map). In automatic mode it is night when the sun is
               below the horizon at the user's place, or when the ambient
               light sensor has been reporting darkness for a while
               (tunnel, dark room). Hysteresis avoids flicker.
 ============================================================================
 */

#ifndef THEMECONTROLLER_H
#define THEMECONTROLLER_H

#include <e32base.h>
#include <sensrvdatalistener.h>

class CSensrvChannel;

class MThemeObserver
	{
public:
	virtual void OnNightModeChanged(TBool aNight) = 0;
	};

class CThemeController : public CBase, public MSensrvDataListener
	{
public:
	enum TMode { EAuto = 0, ELight, EDark };

	static CThemeController* NewL(MThemeObserver* aObserver);
	~CThemeController();

	void SetMode(TMode aMode);
	void SetLocation(TReal64 aLat, TReal64 aLon);
	inline TBool IsNight() const { return iIsNight; }

	// Sun elevation in degrees at the given place and UTC time
	static TReal SunElevation(TReal64 aLat, TReal64 aLon, const TTime &aUtc);

private:
	CThemeController(MThemeObserver* aObserver);
	void ConstructL();
	void OpenLightSensorL();
	void Evaluate();
	static TInt OnTimer(TAny* aSelf);

	// From MSensrvDataListener
	void DataReceived(CSensrvChannel& aChannel, TInt aCount, TInt aDataLost);
	void DataError(CSensrvChannel& aChannel, TSensrvErrorSeverity aError);
	void GetDataListenerInterfaceL(TUid aInterfaceUid, TAny*& aInterface);

private:
	MThemeObserver* iObserver;
	TMode iMode;
	TBool iIsNight;
	TBool iHasLocation;
	TReal64 iLat, iLon;
	CPeriodic* iTimer;

	CSensrvChannel* iLightChannel;
	TInt iLightLevel; // 0..100, -1 = unknown
	TBool iSensorDark; // debounced
	TTime iLightChangeTime; // since when the raw reading disagrees with iSensorDark
	TBool iLightDisagrees;
	};

#endif // THEMECONTROLLER_H

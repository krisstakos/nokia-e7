/*
 * Compass.h
 *
 * e7 branch: device heading from the Symbian sensor framework
 * (magnetic north channel), smoothed, for the blue dot heading cone.
 */

#ifndef COMPASS_H_
#define COMPASS_H_

#include <e32base.h>
#include <sensrvdatalistener.h>

class CSensrvChannel;

class MCompassObserver
	{
public:
	// aHeading: degrees clockwise from north of the top of the screen,
	// NaN when the compass stopped working
	virtual void OnCompassHeadingChanged(TReal aHeading) = 0;
	// The phone's calibration level changed (see CCompass::CalibrationLevel)
	virtual void OnCompassCalibrationChanged(TInt aLevel) = 0;
	};

class CCompass : public CBase, public MSensrvDataListener
	{
public:
	static CCompass* NewL(MCompassObserver* aObserver);
	~CCompass();

	// Leaves with KErrNotFound when the device has no compass
	void StartL();
	void Stop();
	inline TBool IsRunning() const
		{ return iChannel != NULL; }
	// Degrees added to the reading (screen orientation)
	inline void SetOffset(TInt aDegrees)
		{ iOffset = aDegrees; }
	// Calibration of the magnetometer, kept by the sensor server for the
	// whole phone (every app shares it): 0 not calibrated, 1 low,
	// 2 moderate, 3 high; -1 unknown (the phone does not say)
	inline TInt CalibrationLevel() const
		{ return iCalibration; }

	// From MSensrvDataListener
	void DataReceived(CSensrvChannel& aChannel, TInt aCount, TInt aDataLost);
	void DataError(CSensrvChannel& aChannel, TSensrvErrorSeverity aError);
	void GetDataListenerInterfaceL(TUid aInterfaceUid, TAny*& aInterface);

private:
	CCompass(MCompassObserver* aObserver);
	void ReadCalibration();
	TInt CalibrationFrom(CSensrvChannel* aChannel) const;

	MCompassObserver* iObserver;
	CSensrvChannel* iChannel;
	TBool iHasValue;
	TReal iSmoothX, iSmoothY; // low-passed unit vector (avoids the 359 -> 0 jump)
	TInt iOffset;
	// e7: the calibration level is a magnetometer property; read from the
	// north channel when it has it, else from this one (opened, no data)
	CSensrvChannel* iMagnetometer;
	TInt iCalibration;
	TUint32 iCalibrationTick; // last read (User::NTickCount ms)
	};

#endif /* COMPASS_H_ */

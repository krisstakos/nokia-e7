/*
 * Compass.cpp
 *
 * e7 branch: see Compass.h
 */

#include "Compass.h"
#include <coemain.h>
#include "Defs.h"
#include <e32math.h>
#include <sensrvchannel.h>
#include <sensrvchannelfinder.h>
#include <sensrvchannelinfo.h>
#include <sensrvmagneticnorthsensor.h>
#include <sensrvmagnetometersensor.h>
#include <sensrvproperty.h>
#include <sensrvtypes.h>

const TReal KSmoothing = 0.3; // weight of a new sample
const TUint32 KCalibrationPollMs = 2000;

CCompass* CCompass::NewL(MCompassObserver* aObserver)
	{
	return new (ELeave) CCompass(aObserver);
	}

CCompass::CCompass(MCompassObserver* aObserver) :
		iObserver(aObserver), iCalibration(-1)
	{
	}

CCompass::~CCompass()
	{
	Stop();
	}

void CCompass::StartL()
	{
	if (iChannel)
		return;
	{ // e7: EKA2L1 has no sensor server (it panics SensrvProperty)
	_LIT(KNoCompass, "e:\\data\\S60Maps\\nocompass.on");
	TEntry e;
	if (CCoeEnv::Static()->FsSession().Entry(KNoCompass, e) == KErrNone)
		return;
	}

	CSensrvChannelFinder* finder = CSensrvChannelFinder::NewLC();
	RSensrvChannelInfoList channels;
	CleanupClosePushL(channels);
	TSensrvChannelInfo criteria;
	criteria.iChannelType = KSensrvChannelTypeIdMagneticNorthData;
	finder->FindChannelsL(channels, criteria);
	if (channels.Count() == 0)
		User::Leave(KErrNotFound);
	CSensrvChannel* channel = CSensrvChannel::NewL(channels[0]);
	CleanupStack::PopAndDestroy(2, finder);
	CleanupStack::PushL(channel);
	channel->OpenChannelL();
	channel->StartDataListeningL(this, 1, 1, 0);
	CleanupStack::Pop(channel);
	iChannel = channel;
	iHasValue = EFalse;

	// the calibration level: the north channel may not carry it
	if (CalibrationFrom(iChannel) < 0)
		{
		CSensrvChannelFinder* finder2 = CSensrvChannelFinder::NewLC();
		RSensrvChannelInfoList mags;
		CleanupClosePushL(mags);
		TSensrvChannelInfo magCriteria;
		magCriteria.iChannelType = KSensrvChannelTypeIdMagnetometerXYZAxisData;
		TRAPD(err, finder2->FindChannelsL(mags, magCriteria));
		if (err == KErrNone && mags.Count())
			{
			CSensrvChannel* mag = NULL;
			TRAP(err, mag = CSensrvChannel::NewL(mags[0]));
			if (err == KErrNone)
				{
				TRAP(err, mag->OpenChannelL());
				if (err == KErrNone)
					iMagnetometer = mag;
				else
					delete mag;
				}
			}
		CleanupStack::PopAndDestroy(2, finder2);
		}
	iCalibrationTick = User::NTickCount() - KCalibrationPollMs; // read at the first sample
	}

void CCompass::Stop()
	{
	if (!iChannel)
		return;
	iChannel->StopDataListening();
	iChannel->CloseChannel();
	delete iChannel;
	iChannel = NULL;
	iHasValue = EFalse;
	if (iMagnetometer)
		{
		iMagnetometer->CloseChannel();
		delete iMagnetometer;
		iMagnetometer = NULL;
		}
	}

// -1 when the channel has no calibration property
TInt CCompass::CalibrationFrom(CSensrvChannel* aChannel) const
	{
	if (!aChannel)
		return -1;
	TSensrvProperty prop;
	TRAPD(err, aChannel->GetPropertyL(KSensrvPropCalibrationLevel, KSensrvItemIndexNone, prop));
	if (err != KErrNone)
		return -1;
	TInt level = -1;
	prop.GetValue(level);
	return level >= 0 && level <= 3 ? level : -1;
	}

void CCompass::ReadCalibration()
	{
	const TUint32 now = User::NTickCount();
	if (now - iCalibrationTick < KCalibrationPollMs)
		return;
	iCalibrationTick = now;
	TInt level = CalibrationFrom(iChannel);
	if (level < 0)
		level = CalibrationFrom(iMagnetometer);
	if (level != iCalibration)
		{
		iCalibration = level;
		iObserver->OnCompassCalibrationChanged(level);
		}
	}

void CCompass::DataReceived(CSensrvChannel& aChannel, TInt /*aCount*/, TInt /*aDataLost*/)
	{
	TPckgBuf<TSensrvMagneticNorthData> buf;
	if (aChannel.GetData(buf) != KErrNone)
		return;
	ReadCalibration(); // (every 2 s at most)

	TReal rad = (buf().iAngleFromMagneticNorth + iOffset) * KDegToRad;
	TReal x, y;
	Math::Sin(x, rad);
	Math::Cos(y, rad);
	if (!iHasValue)
		{
		iSmoothX = x;
		iSmoothY = y;
		iHasValue = ETrue;
		}
	else
		{
		iSmoothX += (x - iSmoothX) * KSmoothing;
		iSmoothY += (y - iSmoothY) * KSmoothing;
		}

	TReal heading;
	if (Math::ATan(heading, iSmoothX, iSmoothY) != KErrNone)
		return;
	heading *= KRadToDeg;
	if (heading < 0)
		heading += 360;
	iObserver->OnCompassHeadingChanged(heading);
	}

void CCompass::DataError(CSensrvChannel& /*aChannel*/, TSensrvErrorSeverity aError)
	{
	if (aError == ESensrvErrorSeverityFatal)
		{ // the channel can't be deleted from its own callback: just go quiet
		iHasValue = EFalse;
		iObserver->OnCompassHeadingChanged(KNaN);
		}
	}

void CCompass::GetDataListenerInterfaceL(TUid /*aInterfaceUid*/, TAny*& aInterface)
	{
	aInterface = NULL;
	}

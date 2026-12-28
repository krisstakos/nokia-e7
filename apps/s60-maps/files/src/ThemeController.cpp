/*
 ============================================================================
 Name		: ThemeController.cpp
 Description : e7: day/night theme (see ThemeController.h)
 ============================================================================
 */

#include "ThemeController.h"
#include "Logger.h"
#include <e32math.h>
#include <sensrvchannel.h>
#include <sensrvchannelfinder.h>
#include <sensrvchannelinfo.h>
#include <sensrvilluminationsensor.h>

const TInt KTimerIntervalUs = 5 * 1000000;
const TInt KLightDebounceSec = 20;
const TReal KNightSunElevation = -4.0; // between sunset and the end of civil twilight

CThemeController::CThemeController(MThemeObserver* aObserver) :
		iObserver(aObserver),
		iMode(EAuto),
		iLightLevel(-1)
	{
	}

CThemeController* CThemeController::NewL(MThemeObserver* aObserver)
	{
	CThemeController* self = new (ELeave) CThemeController(aObserver);
	CleanupStack::PushL(self);
	self->ConstructL();
	CleanupStack::Pop(self);
	return self;
	}

void CThemeController::ConstructL()
	{
	TRAPD(err, OpenLightSensorL());
	if (err != KErrNone)
		{
		DEBUG(_L("Ambient light sensor not available: %d"), err);
		delete iLightChannel;
		iLightChannel = NULL;
		}
	iTimer = CPeriodic::NewL(CActive::EPriorityIdle);
	iTimer->Start(KTimerIntervalUs, KTimerIntervalUs, TCallBack(OnTimer, this));
	Evaluate();
	}

CThemeController::~CThemeController()
	{
	delete iTimer;
	if (iLightChannel)
		{
		iLightChannel->StopDataListening();
		iLightChannel->CloseChannel();
		delete iLightChannel;
		}
	}

void CThemeController::OpenLightSensorL()
	{
	CSensrvChannelFinder* finder = CSensrvChannelFinder::NewLC();
	RSensrvChannelInfoList channels;
	CleanupClosePushL(channels);
	TSensrvChannelInfo criteria;
	criteria.iChannelType = KSensrvChannelTypeIdAmbientLightData;
	finder->FindChannelsL(channels, criteria);
	if (channels.Count() == 0)
		User::Leave(KErrNotFound);
	iLightChannel = CSensrvChannel::NewL(channels[0]);
	CleanupStack::PopAndDestroy(2, finder);
	iLightChannel->OpenChannelL();
	iLightChannel->StartDataListeningL(this, 1, 1, 0);
	}

void CThemeController::SetMode(TMode aMode)
	{
	iMode = aMode;
	Evaluate();
	}

void CThemeController::SetLocation(TReal64 aLat, TReal64 aLon)
	{
	if (Math::IsNaN(aLat) || Math::IsNaN(aLon))
		return;
	TBool first = !iHasLocation;
	iLat = aLat;
	iLon = aLon;
	iHasLocation = ETrue;
	if (first)
		Evaluate();
	}

TInt CThemeController::OnTimer(TAny* aSelf)
	{
	static_cast<CThemeController*>(aSelf)->Evaluate();
	return ETrue;
	}

void CThemeController::DataReceived(CSensrvChannel& aChannel, TInt /*aCount*/, TInt /*aDataLost*/)
	{
	TPckgBuf<TSensrvAmbientLightData> buf;
	if (aChannel.GetData(buf) != KErrNone)
		return;
	iLightLevel = buf().iAmbientLight;
	}

void CThemeController::DataError(CSensrvChannel& /*aChannel*/, TSensrvErrorSeverity aError)
	{
	if (aError == ESensrvErrorSeverityFatal)
		iLightLevel = -1;
	}

void CThemeController::GetDataListenerInterfaceL(TUid /*aInterfaceUid*/, TAny*& aInterface)
	{
	aInterface = NULL;
	}

void CThemeController::Evaluate()
	{
	TTime now;
	now.UniversalTime();

	// Debounce the light sensor: it must disagree for a while before we flip
	if (iLightLevel >= 0)
		{
		TBool rawDark = iSensorDark
				? iLightLevel < TSensrvAmbientLightData::KAmbientLightTwilight // leave dark at >= 40
				: iLightLevel <= TSensrvAmbientLightData::KAmbientLightDark;   // enter dark at <= 20
		if (rawDark != iSensorDark)
			{
			if (!iLightDisagrees)
				{
				iLightDisagrees = ETrue;
				iLightChangeTime = now;
				}
			TTimeIntervalSeconds s;
			if (now.SecondsFrom(iLightChangeTime, s) == KErrNone && s.Int() >= KLightDebounceSec)
				{
				iSensorDark = rawDark;
				iLightDisagrees = EFalse;
				}
			}
		else
			iLightDisagrees = EFalse;
		}

	TBool night;
	switch (iMode)
		{
		case ELight:
			night = EFalse;
			break;
		case EDark:
			night = ETrue;
			break;
		default:
			{
			TBool sunNight;
			if (iHasLocation)
				sunNight = SunElevation(iLat, iLon, now) < KNightSunElevation;
			else
				{ // no position yet: local clock
				TTime local;
				local.HomeTime();
				TInt h = local.DateTime().Hour();
				sunNight = h < 7 || h >= 19;
				}
			night = sunNight || (iLightLevel >= 0 && iSensorDark);
			break;
			}
		}

	if (!night != !iIsNight)
		{
		iIsNight = night;
		DEBUG(_L("Night mode: %d"), night);
		iObserver->OnNightModeChanged(night);
		}
	}

TReal CThemeController::SunElevation(TReal64 aLat, TReal64 aLon, const TTime &aUtc)
	{
	// Low precision solar position (Astronomical Almanac), ~0.1 deg -- plenty here
	const TReal KRad = KPi / 180;
	_LIT(KJ2000, "20000000:120000.000000"); // 2000-01-01 12:00 UTC (month/day 0-based)
	TTime j2000(KJ2000);
	TReal d = (aUtc.Int64() - j2000.Int64()) / (86400.0 * 1000000.0);

	TReal g = (357.529 + 0.98560028 * d) * KRad;
	TReal q = 280.459 + 0.98564736 * d;
	TReal sg, s2g;
	Math::Sin(sg, g);
	Math::Sin(s2g, 2 * g);
	TReal l = (q + 1.915 * sg + 0.020 * s2g) * KRad;
	TReal e = (23.439 - 0.00000036 * d) * KRad;

	TReal sl, cl, se, ce;
	Math::Sin(sl, l); Math::Cos(cl, l);
	Math::Sin(se, e); Math::Cos(ce, e);
	TReal ra, decl;
	Math::ATan(ra, ce * sl, cl);
	Math::ASin(decl, se * sl);

	TReal gmst; // degrees
	Math::Mod(gmst, 280.46061837 + 360.98564736629 * d, 360.0);
	TReal h = (gmst + aLon) * KRad - ra;

	TReal slat, clat, sd, cd, ch;
	Math::Sin(slat, aLat * KRad); Math::Cos(clat, aLat * KRad);
	Math::Sin(sd, decl); Math::Cos(cd, decl);
	Math::Cos(ch, h);
	TReal elev;
	Math::ASin(elev, slat * sd + clat * cd * ch);
	return elev / KRad;
	}

/*
 * TurnBuzzer.cpp
 *
 * e7 branch: see TurnBuzzer.h
 */

#include "TurnBuzzer.h"
#include <hwrmvibra.h>

const TInt KGapMs = 220;	// between two pulses

CTurnBuzzer* CTurnBuzzer::NewL()
	{
	CTurnBuzzer* self = new (ELeave) CTurnBuzzer();
	CleanupStack::PushL(self);
	self->ConstructL();
	CleanupStack::Pop(self);
	return self;
	}

CTurnBuzzer::CTurnBuzzer()
	{
	}

void CTurnBuzzer::ConstructL()
	{
	iTimer = CPeriodic::NewL(CActive::EPriorityStandard);
	TRAP_IGNORE(iVibra = CHWRMVibra::NewL()); // (none: silent)
	}

CTurnBuzzer::~CTurnBuzzer()
	{
	if (iTimer)
		iTimer->Cancel();
	delete iTimer;
	if (iVibra)
		TRAP_IGNORE(iVibra->StopVibraL());
	delete iVibra;
	}

void CTurnBuzzer::Buzz(TPattern aPattern)
	{
	if (!iVibra)
		return;
	iTimer->Cancel();
	Mem::FillZ(iPulses, sizeof(iPulses));
	switch (aPattern)
		{
		case ELeft:
			iPulses[0] = 700;
			break;
		case ERight:
			iPulses[0] = iPulses[1] = 180;
			break;
		case EArrive:
			iPulses[0] = iPulses[1] = 500;
			break;
		default:
			iPulses[0] = iPulses[1] = iPulses[2] = 180;
			break;
		}
	iPulse = 0;
	Next();
	}

void CTurnBuzzer::Next()
	{
	if (iPulse >= 4 || iPulses[iPulse] <= 0)
		return;
	const TInt ms = iPulses[iPulse++];
	TRAPD(err, iVibra->StartVibraL(ms));
	if (err != KErrNone) // vibration off in the profile, ...
		return;
	if (iPulse < 4 && iPulses[iPulse] > 0)
		{
		const TInt us = (ms + KGapMs) * 1000;
		iTimer->Start(us, us, TCallBack(OnTimer, this));
		}
	}

TInt CTurnBuzzer::OnTimer(TAny* aSelf)
	{
	CTurnBuzzer* self = static_cast<CTurnBuzzer*>(aSelf);
	self->iTimer->Cancel(); // one shot
	self->Next();
	return EFalse;
	}

/*
 * TurnBuzzer.h
 *
 * e7 branch: vibration patterns before the turns of a walking / cycling
 * route, so the phone can stay in the pocket.
 *   left: one long buzz, right: two short ones,
 *   other manoeuvres (U-turn, roundabout): three short, arrival: two long.
 */

#ifndef TURNBUZZER_H_
#define TURNBUZZER_H_

#include <e32base.h>

class CHWRMVibra;

class CTurnBuzzer : public CBase
	{
public:
	enum TPattern { ELeft, ERight, EOther, EArrive };

	static CTurnBuzzer* NewL();
	~CTurnBuzzer();
	// Plays the pattern (replaces one playing). Silent when the profile has
	// vibration off or the phone has no vibra.
	void Buzz(TPattern aPattern);

private:
	CTurnBuzzer();
	void ConstructL();
	static TInt OnTimer(TAny* aSelf);
	void Next();

	CHWRMVibra* iVibra;
	CPeriodic* iTimer;
	TInt iPulses[4];	// ms of vibration, 0 ends
	TInt iPulse;
	};

#endif /* TURNBUZZER_H_ */

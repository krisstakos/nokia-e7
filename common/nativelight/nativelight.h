/*
 * Fixed screen brightness for the commercial games' pad DLLs (nativepad, nfspad): common/e7brightness without Qt.
 * While the game is in front the phone's light sensor does not dim the screen. The light is held for 8 s at a time
 * and renewed every 5 s while the phone was used in the last minute, so an idle screen still goes dark. The phone
 * takes the light back when another app comes to the front, and when the game ends.
 *
 * Mid (60 %) unless e:\gamepad.light says otherwise: one digit, 0 = the phone decides, 1 = Mid, 2 = High (100 %).
 * All games share that file. LightNext(): Mid -> High -> phone -> Mid, and saves it.
 *
 * Include after Log() is defined. Only from the game's main thread (needs its active scheduler).
 */
#ifndef NATIVELIGHT_H
#define NATIVELIGHT_H
#include <coemain.h>
#include <w32std.h>
#include <hwrmlight.h>

_LIT(KLightFile, "e:\\gamepad.light");
static const TInt KLightLevels[] = { 0, 60, 100 };
static TInt gLight = -1;            // index above, -1 = file not read yet
static CHWRMLight *gLightApi;
static TBool gLightHeld, gLightBroken;
static TUint32 gLightAt;            // when it was last set

static TBool LightInFront()         // LightOnL itself would also work from the background, over other apps
{
    CCoeEnv *env = CCoeEnv::Static();
    return env && env->WsSession().GetFocusWindowGroup() == env->RootWin().Identifier();
}

static void LightHold()             // take the light if needed, set the level for the next 8 s
{
    if (gLight <= 0 || gLightBroken || User::InactivityTime().Int() >= 60) return;
    TInt err;
    if (!gLightApi) {
        if (!CActiveScheduler::Current()) { gLightBroken = ETrue; Log("light: no scheduler", 0); return; }
        TRAP(err, gLightApi = CHWRMLight::NewL());
        if (err != KErrNone) { gLightBroken = ETrue; Log("light: not available", err); return; }
    }
    static TInt last = KErrNone;
    if (!gLightHeld) {
        TRAP(err, gLightApi->ReserveLightL(CHWRMLight::EPrimaryDisplay, EFalse, EFalse));
        if (err != KErrNone) { if (err != last) Log("light: reserve failed", last = err); return; }
        gLightHeld = ETrue;
    }
    TRAP(err, gLightApi->LightOnL(CHWRMLight::EPrimaryDisplay, 8000, KLightLevels[gLight], EFalse));
    if (err != last) { last = err; if (err != KErrNone) Log("light: set failed", err); }
}

static void LightTick()             // call often; looks once a second, renews every 5 s and on coming to the front
{
    static TUint32 looked; static TBool front = EFalse;
    const TUint32 now = User::NTickCount();
    if (gLight < 0) {
        gLight = 1;
        RFs fs; RFile f; TBuf8<1> b;
        if (fs.Connect() == KErrNone) {
            if (f.Open(fs, KLightFile, EFileRead | EFileShareAny) == KErrNone) {
                if (f.Read(b) == KErrNone && b.Length() == 1 && b[0] >= '0' && b[0] <= '2') gLight = b[0] - '0';
                f.Close();
            }
            fs.Close();
        }
        Log("light: fixed at % (0 = phone decides)", KLightLevels[gLight]);
    } else if (now - looked < 1000) return;
    looked = now;
    const TBool was = front;
    front = LightInFront();
    if (!front || (was && now - gLightAt < 5000)) return;
    gLightAt = now;
    LightHold();
}

static void LightNext()
{
    if (gLight < 0) return;
    gLight = gLight == 1 ? 2 : gLight == 2 ? 0 : 1;
    Log("light: fixed at % (0 = phone decides)", KLightLevels[gLight]);
    if (gLight == 0 && gLightHeld) { gLightApi->ReleaseLight(CHWRMLight::EPrimaryDisplay); gLightHeld = EFalse; }
    gLightAt = User::NTickCount();
    LightHold();
    RFs fs; RFile f; TBuf8<1> b;
    if (fs.Connect() != KErrNone) return;
    if (f.Replace(fs, KLightFile, EFileWrite) == KErrNone) { b.Append('0' + gLight); f.Write(b); f.Close(); }
    fs.Close();
}
#endif

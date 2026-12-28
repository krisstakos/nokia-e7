#ifndef AUDIOROUTING_H
#define AUDIOROUTING_H

// Audio routing (AudioOutputRouting.dll, in the SDK): loudspeaker (EPublic) or
// the headset (EPrivate). Declared here rather than from <platform/audiooutput.h>
// to keep the include path plain; names and virtual order match that header, so
// the linker finds the exports.
#include <e32base.h>
#include <mcustominterface.h>

class MAudioOutputObserver;
class CMdaAudioOutputStream;
class CAudioOutput : public CBase
{
public:
    enum TAudioOutputPreference { ENoPreference, EAll, ENoOutput, EPrivate, EPublic };
    IMPORT_C static CAudioOutput *NewL(MCustomInterface &aUtility);
    IMPORT_C static CAudioOutput *NewL(CMdaAudioOutputStream &aUtility);
    virtual TAudioOutputPreference AudioOutput() = 0;
    virtual TAudioOutputPreference DefaultAudioOutput() = 0;
    virtual void RegisterObserverL(MAudioOutputObserver &aObserver) = 0;
    virtual TBool SecureOutput() = 0;
    virtual void SetAudioOutputL(TAudioOutputPreference aAudioOutput = ENoPreference) = 0;
    virtual void SetSecureOutputL(TBool aSecure = EFalse) = 0;
    virtual void UnregisterObserver(MAudioOutputObserver &aObserver) = 0;
};

#endif

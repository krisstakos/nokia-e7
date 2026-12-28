# RomPatcher+ patches (Delight set, 44 patches)

The patches are installed to `E:\patches\` by `RomPatcherPlus_Delight.sis`.

**Reborn column**: whether the bytes the patch looks for exist in Reborn's copy of the target file (checked on the PC).
- **Yes**: the patch should apply.
- **No**: the patch has nothing to change and won't apply. In most of these cases Delight doesn't match either.
- **?**: an offset-based patch that couldn't be checked on the PC.

**How to use them safely:**
- Apply a patch by hand first. A patch applied by hand only lasts until the next restart.
- Add it to **Auto** only after it has worked through normal use. A bad patch in Auto can crash the phone at every boot.

## Recommended

| Patch | What it does | Reborn | Notes |
|---|---|---|---|
| Open4All RP+ | Full read/write access to `\sys`, `\private`, `\resource` for every app (X-plore etc.) | Yes | Z: stays read-only. Start with this one to check RomPatcher works |
| SaveClipboardAfterReboot | Copied text is kept after a restart | Yes | |
| FastLockKeyEventLong | The lock-switch long hold (e.g. torch) reacts faster | Yes | Use this one **or** the next, not both |
| EvenFasterLockKeyEventLong | Same, even faster. The speed can be changed in the file (3rd-last digit of the patch line) | Yes | |
| DimPopupFader | Changes how the background is dimmed behind pop-ups (on Symbian^3 it dims the display) | Yes | Cosmetic |
| NoPAlbTN | Stops the system creating `_PAlbTN` thumbnail folders everywhere | Yes | |
| TimeZoneRulesFix | Fixes time-zone / summer-time rules (made for Russia's 2011 change) | Yes | Only if the clock jumps wrongly at DST |
| ReadCRoot | File managers can open the root of C: | Yes | |
| ShowRAMandROM | Shows hidden drives (RAM drive D:, Z:) in the installer and file managers | Yes | Use one of ShowRAMandROM / Show_RAM_HideF / UnlockFilemanager |
| Show_RAM_HideF | Like ShowRAMandROM but hides F: | Yes | |
| UnlockFilemanager(No_D) | File manager reads all of C: and Z:, hides D: | Partly | 2 of 3 lines match; the Z: line doesn't |
| Unlocked VHF-band v1.2 | FM radio tunes the full 76–108 MHz band | Yes | Only within the radio chip's limits |
| FmTxUnlimitedWaitingTime | FM transmitter no longer switches off after waiting with nothing playing | Yes | |
| RemoveRecTone | Removes the beep while recording a call | Yes | Check local law on recording calls |
| TRemoveRecTone_belle | Removes the call-recording beep completely | Yes | Use instead of RemoveRecTone |

## Sound (a matter of taste; loud settings can damage the speaker)

| Patch | What it does | Reborn | Notes |
|---|---|---|---|
| MoreSoundInLoudspeaker | Louder loudspeaker | Yes | |
| Mega Bass v2.00 | Stronger Bass Boost levels in the music player | Yes | |
| SoundModTest(v.0.2) | Louder equalizer presets (for the preset in use) | Yes | |
| HighLevelVolumeFix | Fixes a volume bug with a modified SysAp and removes the high-volume warning pop-up | Yes | |
| HFNormalizer | "High-frequency normalizer": changes treble processing | ? | Offset patch |
| Activate_Bass | Old 5800 "Mega Bass" effect | No | Won't apply |
| ChangeSoundParametersPath | Audio tuning parameters are read from C: instead of Z: | Yes | Useful only with custom tuning files on C: |
| ChangeSpeaker_BeepTone | `mixingrulebase.rsc` (audio mixing rules) is read from C: | Yes | Useful only with a custom file on C: |

## Performance

| Patch | What it does | Reborn | Notes |
|---|---|---|---|
| ForceCPU | Gives Belle Refresh the Feature Pack 1/2 CPU settings (processor boosts more readily) | Yes | Smoother, but uses more battery and gets warmer. Must be in Auto to work |
| RealCPUClock | Changes the CPU clock value the system reports ("fake CPU clock") | Yes | Not a real speed-up |

## Tools and system access (for advanced use)

| Patch | What it does | Reborn | Notes |
|---|---|---|---|
| c2z4bin_THUMB_Belle | Files in `C:\sys\bin` override same-named system files on Z: (replace system DLLs without flashing) | Yes | A broken file there can stop the phone booting |
| CRepository4all_fix_FP2 | Any app may change any central-repository setting (hidden-settings tools) | Yes | |
| RProperty4All_Belle | Any app may read/write system properties | Yes | |
| RemoveHashCheck | Files in `E:\sys\bin` can be replaced without updating their hash in `C:\sys\hash` | Yes | |
| RunInstallServerNotForRom | The installer allows packages that override ROM files | Yes | |
| KeyLightEffects | Menu-key light: breathing and notification blinking also while unlocked | Yes | Needs breathing on and big-clock screensaver off. Must be in Auto |
| ChangeHelpAppOnCBA | The "Help" softkey opens an app of your choice | Yes | Needs your own `lch.rsc` in `C:\resource\apps` |
| ReadZRoot | File managers can open the root of Z: | No | Won't apply |
| MassStorageBrowserChanger(NewX-plore) | A USB OTG drive opens in X-plore instead of File manager | No | Won't apply |
| ChangeLayoutSize(v.1.9) | Changes the size of UI layout elements (bars, softkeys) | No | Won't apply |
| Install Server RP+ v1.7 | Installer accepts unsigned apps and all permissions | No | Not needed: Reborn's installer already allows this |
| DisableImeiCheckingInInstallserver | Installer accepts developer-certificate apps made for other IMEIs | No | Won't apply on Reborn's installer |
| Dev_null | Points the calendar plugin's Nokia server address at a dead address | ? | Pointless now: Nokia's servers are gone |

## Device identity (not recommended)

| Patch | What it does | Reborn | Notes |
|---|---|---|---|
| ChangeDeviceId | Changes the device ID that apps read (separate section per model, E7 included) | Yes | Needs your value written into the patch |
| LoadIMEI_alpha | Changes the IMEI that apps see. The network still gets the real one | No | Won't apply. Don't use it to pass the phone off as another device |

## Joke / harmful (don't use)

| Patch | What it does | Reborn | Notes |
|---|---|---|---|
| BlockGPRS | Mobile data seems to connect but transfers nothing | ? | |
| Lock Bluetooth | Locks Bluetooth so it can't be used | ? | |
| SuperProgramLocks | Locks every app on the phone. Exiting RomPatcher while it's applied requires a restart | ? | Target file missing on Reborn |

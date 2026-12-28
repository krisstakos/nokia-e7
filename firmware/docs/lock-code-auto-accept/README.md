# SecUi lock-code auto-accept (shelved 2026-12-14)

Goal: the lock code query (boot of an encrypted phone, device lock, Settings) submits by
itself once the code is typed, without pressing OK. Never tested on the phone or in EKA2L1.

## Findings (Belle Refresh 111.040.1511, Reborn CFW; same `SecUi.dll` in every workspace, md5 8ead96e3…)

- All these queries are `CCodeQueryDialog` in `z:\sys\bin\SecUi.dll` (Avkon, Thumb-1 code).
  Source of the matching Symbian^3 version: github.com/SymbianSource/oss.FCL.sf.mw.securitysrv,
  branch `BRANCH_RCL_3`, `securitydialogs/SecUi/Src/SecUiCodeQueryDialog.cpp`.
- The lock code length is unknown to the phone (only verified), so the patch hardcodes it.
- Addresses (code base 0x8000, file offset = addr - 0x8000 + 0x9c in the decompressed image):
  - `HandleQueryEditorStateEventL` 0x8bc2; its tail call to the base handler at 0x8bd4 is the hook.
  - `ShowWarningNoteL` 0x8a70–0x8ad9 is reused as the code cave (only reached by the Send key, which the E7 lacks);
    its one call at 0x8bae is NOPed.
  - Import stubs: 0x8228 `CAknQueryDialog::HandleQueryEditorStateEventL` (avkon@800),
    0x81f0 `CAknQueryControl::GetTextLength` (avkon@3096), 0x8178 `CEikDialog::TryExitL` (eikdlg@108).
    `EAknSoftkeyOk` = -2.
- E32 header CRC: CRC-32 (reflected, init 0, no final xor) of the 0x9c-byte header with the CRC field set to 0xc90fdaa2.
- SecUi imports no `RLibrary` functions, so loading a custom UI DLL from it (the restyled lock screen
  idea, now in `../../lockscreen`) needs a new import table entry.

## Use

```sh
python3 ../../tools/e32decomp.py <rofs1>/sys/bin/SecUi.dll SecUi_dec.dll
python3 mkpatch.py SecUi_dec.dll SecUi.dll 5    # 5 = lock code length
```

Delivery options were: put it back into ROFS1 and reflash core (certain for the boot query), or
eclipse it from `C:\sys\bin` via SIS (unverified whether Reborn's installserver allows it, and
it may not apply at boot if C: is unavailable then).

# Home Screen Publishing API (Symbian^3)

`hswidgetpublisher.dll` is in the phone's ROM (Symbian^3, Anna, Belle), but the
public SDK never shipped its headers or import library. These files come from the
open-sourced `homescreensrv` package (branch `BRANCH_RCL_3`,
`homescreensrv_plat/hs_widget_publisher_api`, EPL 1.0, © Nokia):

- `hsdataobserver.h`: the callback interface the app implements (unchanged).
- `hswidgetpublisheru.def`: the DLL's export ordinals, used by
  `../hspublisher_symbian.cpp`.

The app doesn't link against the DLL. It loads it with `RLibrary` and looks the
functions up by ordinal, so it still starts (without a widget) on firmware that
lacks the API. Belle's publisher imports the original `libstdcpp.dll`. The
adapter constructs its string arguments with that DLL, since the Qt SDK's
STLport v5 strings have a different layout despite using the same mangled names.

// Quality settings chosen in the E7 frontend's own menu, applied through
// libultraship's console variables and window (the same knobs its ImGui menu
// turns). Called on the game (= Qt main) thread between frames.
#include "ship/Context.h"
#include "fast/Fast3dWindow.h"
#include "libultraship/bridge/consolevariablebridge.h"

#include "e7_frontend.h"

extern "C" void e7g_apply_quality(float resMul, int texFilter, int fullDetail, int fps) {
    auto ctx = Ship::Context::GetRawInstance();
    if (ctx == nullptr) {
        return;
    }
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(ctx->GetWindow());
    if (wnd == nullptr) {
        return;
    }
    CVarSetFloat("gInternalResolution", resMul);
    wnd->SetResolutionMultiplier(resMul);
    CVarSetInteger("gTextureFilter", texFilter);
    wnd->SetTextureFilter((Fast::FilteringMode)texFilter);
    // SpaghettiKart's "disable LOD": always the high-detail models
    CVarSetInteger("gDisableLod", fullDetail ? 1 : 0);
    CVarSetInteger("gInterpolationFPS", fps);
}

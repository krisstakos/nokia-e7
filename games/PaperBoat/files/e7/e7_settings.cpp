// Quality settings chosen in the E7 frontend's own menu, applied through
// libultraship's console variables and window (the same knobs PaperBoat's
// ImGui menu turns). Called on the game (= Qt main) thread between frames.
#include "ship/Context.h"
#include "fast/Fast3dWindow.h"
#include "libultraship/bridge/consolevariablebridge.h"

#include "port/ui/cvar_prefixes.h"
#include "e7_frontend.h"

extern "C" void e7g_apply_quality(float resMul, int texFilter, int fps) {
    auto ctx = Ship::Context::GetRawInstance();
    if (ctx == nullptr) {
        return;
    }
    auto wnd = std::dynamic_pointer_cast<Fast::Fast3dWindow>(ctx->GetWindow());
    if (wnd == nullptr) {
        return;
    }
    CVarSetFloat(CVAR_INTERNAL_RESOLUTION, resMul);
    wnd->SetResolutionMultiplier(resMul);
    CVarSetInteger(CVAR_TEXTURE_FILTER, texFilter);
    wnd->SetTextureFilter((Fast::FilteringMode)texFilter);
    CVarSetInteger(CVAR_SETTING("InterpolationFPS"), fps);
    // ES 2.0 has no GL_TEXTURE_MAX_LEVEL and the GPU memory is small: no mips,
    // no HD replacement packs, no MSAA
    CVarSetInteger("gEnhancements.Graphics.DisableMipmaps", 1);
    CVarSetInteger("gEnhancements.Mods.AutoMipmaps", 0);
    CVarSetInteger(CVAR_MSAA_VALUE, 1);
}

// abort() on Symbian is User::RaiseException -> panic USER-EXEC 3, with no
// hint of where. This definition wins over the libc import for everything
// linked into the exe (libsymcxx's terminate/unwind stubs, pure virtual
// calls, ...): it notes the caller in crash.txt next to the game data, then
// exits. Runtime addresses: subtract `ref` and add the link address of
// e7g_apply_quality (PaperBoat.sym) to find the caller.
#include <cstdio>
#include <unistd.h>
#include <spdlog/spdlog.h>

#ifndef E7PROF // the headless profile (e7/prof) links glibc's own
extern "C" void abort(void) {
    void* caller = __builtin_return_address(0);
    if (FILE* f = fopen("crash.txt", "a")) {
        fprintf(f, "abort() from %p (ref e7g_apply_quality=%p)\n", caller, (void*) &e7g_apply_quality);
        fclose(f);
    }
    SPDLOG_CRITICAL("abort() from {} (ref e7g_apply_quality={})", caller, (void*) &e7g_apply_quality);
    if (auto logger = spdlog::default_logger_raw()) {
        logger->flush();
    }
    _exit(134);
}
#endif

extern "C" void e7_log_exception(const char* where, const char* what) {
    if (FILE* f = fopen("crash.txt", "a")) {
        fprintf(f, "uncaught exception in %s: %s\n", where, what);
        fclose(f);
    }
    SPDLOG_CRITICAL("uncaught exception in {}: {}", where, what);
}

// std::thread (libstdc++'s thread.o inside libsymcxx) calls plain pthread_create,
// and Open C then gives the thread an ~8 KB stack: far too little for the game's
// audio/scheduler/graphics threads (they die with random-address access
// violations). PaperBoat.pro links with --wrap=pthread_create so every
// pthread_create lands here and asks for a 256 KB stack.
#include <pthread.h>
extern "C" int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
extern "C" int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
    const size_t kMinStack = 256 * 1024;
    pthread_attr_t a;
    size_t size = 0;
    if (attr != nullptr) {
        a = *attr;
    } else {
        pthread_attr_init(&a);
    }
    if (pthread_attr_getstacksize(&a, &size) != 0 || size < kMinStack) {
        pthread_attr_setstacksize(&a, kMinStack);
    }
    return __real_pthread_create(thread, &a, fn, arg);
}

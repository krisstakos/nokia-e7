// libultraship window backend for the Nokia E7. The Qt frontend (e7/qt) owns
// the full-screen GLES2 surface and the event loop; the game thread is the Qt
// main thread, which calls back into the frontend to pump events and swap.
#include "fast/backends/gfx_window_manager_api.h"
#include "fast/Fast3dGui.h"
#include "ship/Context.h"
#include "fast/Fast3dWindow.h"

#include <chrono>
#include <thread>

#include "e7_frontend.h"

extern "C" {
float e7_pace_sleep_ms;
int e7_karts_ahead(double budgetMs);     // src/kart_dma.c
double e7_now_ms(void) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

namespace Fast {

namespace {

class GfxWindowBackendE7 final : public GfxWindowBackend {
  public:
    void Init(const char*, const char*, bool, uint32_t, uint32_t, int32_t, int32_t) override {
        mFullScreen = true;
        mPrevFrame = Clock::now();
        // like the SDL backend: bring up ImGui and the GUI (this also registers
        // the Font/GuiTexture resource factories). The GL context is the Qt one,
        // already current; the E7 ImGui platform glue needs no window handles.
        GuiWindowInitData impl{};
        impl.Backend = WindowBackend::FAST3D_SDL_OPENGL;
        std::dynamic_pointer_cast<Fast3dGui>(Ship::Context::GetRawInstance()->GetWindow()->GetGui())->Init(impl);
    }
    void Close() override {
        mIsRunning = false;
    }
    void SetKeyboardCallbacks(bool (*onKeyDown)(int), bool (*onKeyUp)(int), void (*onAllKeysUp)()) override {
        mOnKeyDown = onKeyDown;
        mOnKeyUp = onKeyUp;
        mOnAllKeysUp = onAllKeysUp;
    }
    void SetMouseCallbacks(bool (*onDown)(int), bool (*onUp)(int)) override {
        mOnMouseButtonDown = onDown;
        mOnMouseButtonUp = onUp;
    }
    void SetFullscreenChangedCallback(void (*cb)(bool)) override {
        mOnFullscreenChanged = cb;
    }
    void SetFullscreen(bool) override {
    }
    void GetActiveWindowRefreshRate(uint32_t* refreshRate) override {
        *refreshRate = 60;
    }
    void SetCursorVisibility(bool) override {
    }
    void SetMousePos(int32_t, int32_t) override {
    }
    void GetMousePos(int32_t* x, int32_t* y) override {
        *x = *y = 0;
    }
    void GetMouseDelta(int32_t* x, int32_t* y) override {
        *x = *y = 0;
    }
    void GetMouseWheel(float* x, float* y) override {
        *x = *y = 0;
    }
    bool GetMouseState(uint32_t) override {
        return false;
    }
    void SetMouseCapture(bool) override {
    }
    bool IsMouseCaptured() override {
        return false;
    }
    void GetDimensions(uint32_t* width, uint32_t* height, int32_t* posX, int32_t* posY) override {
        e7fe_render_size(width, height);
        *posX = *posY = 0;
    }
    void SetDimensions(uint32_t, uint32_t, int32_t, int32_t) override {
    }
    Ship::WindowRect GetPrimaryMonitorRect() override {
        uint32_t w, h;
        e7fe_render_size(&w, &h);
        return { 0, 0, (int32_t)w, (int32_t)h };
    }
    void HandleEvents() override {
        e7fe_trace("window: events");
        e7fe_poll_events();
        e7fe_trace("window: events done");
        int scancode, down;
        while (e7fe_next_key(&scancode, &down)) {
            if (down && mOnKeyDown) {
                mOnKeyDown(scancode);
            } else if (!down && mOnKeyUp) {
                mOnKeyUp(scancode);
            }
        }
        if (!e7fe_running()) {
            mIsRunning = false;
        }
    }
    bool IsFrameReady() override {
        return true;
    }
    void SwapBuffersBegin() override {
#ifdef E7PROF
        // headless profile: no pacing, just count
        e7fe_swap_buffers();
        return;
#endif
        // pace to the target rate; the E7's GL swap doesn't block on vsync
        const auto interval = std::chrono::microseconds(1000000 / (mTargetFps ? mTargetFps : 30));
        const auto next = mPrevFrame + interval;
        const auto now = Clock::now();
        e7fe_trace(next > now ? "window: pacing sleep" : "window: no pacing sleep");
        if (next > now) {
            // time to spare: load a few kart pictures the race may need soon
            static int pictures;
            const double spare = std::chrono::duration<double, std::milli>(next - now).count();
            if (++pictures > 60 && spare > 8) {
                e7_karts_ahead(spare - 7);
            }
            const auto left = next - Clock::now();
            if (left.count() > 0) {
                std::this_thread::sleep_for(left);
            }
            e7_pace_sleep_ms = std::chrono::duration<float, std::milli>(Clock::now() - now).count();
        } else {
            e7_pace_sleep_ms = 0;
        }
        mPrevFrame = std::max(next, now - interval);
        e7fe_trace("window: swap");
        e7fe_swap_buffers();
        e7fe_trace("window: swap done");
    }
    void SwapBuffersEnd() override {
    }
    double GetTime() override {
        return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    }
    int GetTargetFps() override {
        return mTargetFps;
    }
    void SetTargetFps(int fps) override {
        mTargetFps = fps;
    }
    void SetMaxFrameLatency(int) override {
    }
    const char* GetKeyName(int scancode) override {
        return e7fe_key_name(scancode);
    }
    bool CanDisableVsync() override {
        return false;
    }
    bool IsRunning() override {
        return mIsRunning;
    }
    void Destroy() override {
        mIsRunning = false;
    }
    bool IsFullscreen() override {
        return true;
    }

  private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point mPrevFrame;
    void (*mOnAllKeysUp)() = nullptr;
};

} // namespace

GfxWindowBackend* E7CreateWindowBackend() {
    return new GfxWindowBackendE7();
}

} // namespace Fast

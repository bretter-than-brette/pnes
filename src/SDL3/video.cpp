/**
 * @file video.cpp
 * @brief SDL3 presentation backend for the shared software PPU: opens the window,
 *        paces frames off an SDL timer, and lets the renderer scale one streaming
 *        texture with nearest-neighbour filtering.
 */
#include "../SDL3/internal.hpp"

#include <pnes/video.hpp>
#include <pnes/interrupts.hpp>
#include "../emu/emu.hpp"

#include <cstdlib>
#include <atomic>
#include <SDL3/SDL.h>

SDL_Window   *window;
SDL_Renderer *renderer;
SDL_TimerID   timer_id;
std::atomic_int    _vblank_flag;
void        (*_nmi_callback)();
const SDL_DisplayMode *mode;
u8       scale;

static SDL_Texture *bgTexture;
static u64          last_frame;

u32 vblank_tick(void *, SDL_TimerID, const u32 interval) {
    _vblank_flag = 1;
    return interval;  // repeat every 16ms
}

static void toggle_fullscreen() {
    if (const u32 flags = SDL_GetWindowFlags(window); flags & SDL_WINDOW_FULLSCREEN) {
        SDL_SetWindowFullscreen(window, false); // back to windowed
    } else {
        SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN);
    }
}

static void present_frame() {
    const int vpw = video::viewport_px();
    cexpr(LANDSCAPE) int vph = video::viewport_py();

    if (!bgTexture) {
        bgTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, vpw, vph);
        if (!bgTexture) return;
        SDL_SetTextureScaleMode(bgTexture, SDL_SCALEMODE_NEAREST);
    }

    void *raw; int pitch;
    if (!SDL_LockTexture(bgTexture, nullptr, &raw, &pitch)) return;
    emu::GenerateFrame(static_cast<u32 *>(raw), pitch / 4);
    SDL_UnlockTexture(bgTexture);

    SDL_RenderTexture(renderer, bgTexture, nullptr, nullptr);
}

namespace video {

void WaitForPresent() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {

        switch (e.type) {

        case SDL_EVENT_QUIT:
            quit = 1;
            break;

        // Android can drop the GL context while backgrounded; textures go with it.
        case SDL_EVENT_RENDER_DEVICE_RESET:
            if (bgTexture) SDL_DestroyTexture(bgTexture);
            bgTexture = nullptr;
            break;

        case SDL_EVENT_KEY_DOWN: {
                const SDL_Keycode key = e.key.key;

                if (const SDL_Keymod mod = SDL_GetModState(); key == SDLK_RETURN && (mod & SDL_KMOD_ALT)) {
                    toggle_fullscreen();
                }

                if (key == SDLK_F11) {
                    toggle_fullscreen();
                }

                input_handle_event(&e);
                break;
        }

        default:
            input_handle_event(&e);
            break;
        }
    }

    const u64 elapsed = SDL_GetTicksNS() - last_frame;
    if (constexpr u64 target = 16666667; elapsed < target) {
        SDL_DelayPrecise(target - elapsed);
    }
    last_frame = SDL_GetTicksNS();

    if (ppu::PPUMASK & (ppu::mask::BG | ppu::mask::SPRITE)) {
        present_frame();
        SDL_RenderPresent(renderer);
    } else {
        SDL_RenderClear(renderer);
        SDL_RenderPresent(renderer);
    }
    emu::EndOfFrame();
}

}   // namespace video

void irq::init() {
#ifdef TARGET_ANDROID
    // AAudio defaults to 1024-frame callbacks (laggy SFX); 256 crackled on Waydroid.
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return;
    }

    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    mode = SDL_GetCurrentDisplayMode(display);

#ifdef TARGET_ANDROID
    // The panel may still report portrait before the landscape lock applies.
    static SDL_DisplayMode landscape;
    if (mode) {
        landscape = *mode;
        if (landscape.h > landscape.w) {
            landscape.w = mode->h;
            landscape.h = mode->w;
        }
        mode = &landscape;
    }
#endif

#ifdef LANDSCAPE
    scale = mode->h / 240;
#endif
#if PORTRAIT
    scale = mode->w / 256;
#endif
    if (scale < 1) scale = 1;
    const unsigned vram = video::vram_bytes();

    emu::InitMemory(vram);

#ifdef TARGET_ANDROID
    constexpr SDL_WindowFlags window_flags = SDL_WINDOW_FULLSCREEN;
    const int window_w = mode->w, window_h = mode->h;
#else
    constexpr SDL_WindowFlags window_flags = 0;
    const int window_w = mode->w >> 1, window_h = mode->h >> 1;
#endif
    if (!SDL_CreateWindowAndRenderer(PROJECT_NAME, window_w, window_h, window_flags, &window, &renderer)) {
        SDL_Log("Window creation failed: %s", SDL_GetError());
        return;
    }
    timer_id = SDL_AddTimer(16, vblank_tick, nullptr);
}

void irq::post() {
    SDL_RemoveTimer(timer_id);
    if (bgTexture) SDL_DestroyTexture(bgTexture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
}

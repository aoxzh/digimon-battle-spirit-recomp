/*
 * backend_sdl.cpp — SDL2 window/audio backend.
 *
 * Active only when WSC_DESKTOP_SDL2 is defined (CMake found SDL2); the
 * whole translation unit collapses to nothing otherwise, so the file can
 * always be listed in the build.
 *
 * Video: 224x144 SDL_TEXTUREACCESS_STREAMING RGB565 texture, blitted with
 *        SDL_RenderCopy to a 224*scale x 144*scale window.
 *        SDL_HINT_RENDER_SCALE_QUALITY=0 keeps nearest-neighbour scaling
 *        (pixel-art look).
 * Audio: SDL_OpenAudioDevice(48kHz, AUDIO_S16SYS, 2ch, callback=NULL) +
 *        SDL_QueueAudio; the queue is flushed if it ever runs more than
 *        ~8 frames ahead so stalls cannot build unbounded latency.
 * Input: arrow keys = WonderSwan directions (Y group up/down, X group
 *        left/right), X/J = A, Z/K = B, Return = START.
 *        Escape, Q or window close ask the main loop to exit.
 */
#include "backend_sdl.h"
#include "wsc_hw.h"

#ifdef WSC_DESKTOP_SDL2

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <cstdio>
#include <cstdlib>

namespace {

class SdlBackend : public WscBackend {
public:
    ~SdlBackend() override {
        if (adev_) SDL_CloseAudioDevice(adev_);
        if (tex_)  SDL_DestroyTexture(tex_);
        if (ren_)  SDL_DestroyRenderer(ren_);
        if (win_)  SDL_DestroyWindow(win_);
        if (inited_) SDL_Quit();
    }

    bool init(int scale, bool enable_audio) {
        scale_ = scale < 1 ? 1 : scale;
        if (SDL_Init(enable_audio ? (SDL_INIT_VIDEO | SDL_INIT_AUDIO)
                                  : SDL_INIT_VIDEO) != 0) {
            std::fprintf(stderr, "wsc_desktop: SDL_Init: %s\n", SDL_GetError());
            return false;
        }
        inited_ = true;

        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0"); /* nearest neighbour */

        if (SDL_CreateWindowAndRenderer(WSC_SCREEN_W * scale_,
                                        WSC_SCREEN_H * scale_, 0,
                                        &win_, &ren_) != 0) {
            std::fprintf(stderr, "wsc_desktop: window: %s\n", SDL_GetError());
            return false;
        }
        SDL_SetWindowTitle(win_, "wsc_desktop — Digimon Tamers: Battle Spirit Ver.1.5");

        tex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_RGB565,
                                 SDL_TEXTUREACCESS_STREAMING,
                                 WSC_SCREEN_W, WSC_SCREEN_H);
        if (!tex_) {
            std::fprintf(stderr, "wsc_desktop: texture: %s\n", SDL_GetError());
            return false;
        }

        if (enable_audio) {
            SDL_AudioSpec want{}, have{};
            want.freq     = WSC_AUDIO_RATE;
            want.format   = AUDIO_S16SYS;
            want.channels = 2;
            want.samples  = 1024;
            want.callback = nullptr; /* queue mode */
            adev_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
            if (adev_ == 0) {
                std::fprintf(stderr, "wsc_desktop: audio device: %s (continuing silent)\n",
                             SDL_GetError());
            } else {
                SDL_PauseAudioDevice(adev_, 0);
            }
        }
        return true;
    }

    bool ok() const override { return win_ && ren_ && tex_; }

    void present_fb(const uint16_t *fb, int w, int h) override {
        (void)h; /* pitch carries w; h is implied by the fixed texture */
        if (!ok()) return;
        SDL_UpdateTexture(tex_, nullptr, fb, (int)sizeof(uint16_t) * w);
        SDL_RenderClear(ren_);
        SDL_RenderCopy(ren_, tex_, nullptr, nullptr);
        SDL_RenderPresent(ren_);
    }

    void push_audio(const int16_t *stereo, size_t frames, int rate) override {
        (void)rate;
        if (!adev_ || frames == 0) return;
        const Uint32 bytes = (Uint32)(frames * 2 * sizeof(int16_t));
        /* Latency guard: never let the queue exceed ~8 video frames. */
        if (SDL_GetQueuedAudioSize(adev_) > bytes * 8) SDL_ClearQueuedAudio(adev_);
        SDL_QueueAudio(adev_, stereo, bytes);
    }

    uint16_t poll_input() override {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                quit_ = true;
            } else if (ev.type == SDL_KEYDOWN) {
                const SDL_Scancode k = ev.key.keysym.scancode;
                if (k == SDL_SCANCODE_ESCAPE || k == SDL_SCANCODE_Q) quit_ = true;
            }
        }
        int numkeys = 0;
        const Uint8 *st = SDL_GetKeyboardState(&numkeys);
        auto held = [&](SDL_Scancode k) {
            return k < numkeys && st[k] != 0;
        };
        uint16_t keys = 0;
        if (held(SDL_SCANCODE_UP))    keys |= WSC_BTN_UP;
        if (held(SDL_SCANCODE_DOWN))  keys |= WSC_BTN_DOWN;
        if (held(SDL_SCANCODE_LEFT))  keys |= WSC_BTN_LEFT;
        if (held(SDL_SCANCODE_RIGHT)) keys |= WSC_BTN_RIGHT;
        if (held(SDL_SCANCODE_X) || held(SDL_SCANCODE_J)) keys |= WSC_BTN_A;
        if (held(SDL_SCANCODE_Z) || held(SDL_SCANCODE_K)) keys |= WSC_BTN_B;
        if (held(SDL_SCANCODE_RETURN))                    keys |= WSC_BTN_START;
        return keys;
    }

    bool should_quit() const override { return quit_; }

    const char *name() const override { return "sdl2"; }

private:
    SDL_Window         *win_   = nullptr;
    SDL_Renderer       *ren_   = nullptr;
    SDL_Texture        *tex_   = nullptr;
    SDL_AudioDeviceID   adev_  = 0;
    int                 scale_ = 1;
    bool                inited_ = false;
    bool                quit_  = false;
};

} // namespace

WscBackend *wsc_backend_sdl_create(int scale, bool enable_audio) {
    SdlBackend *b = new SdlBackend();
    if (!b->init(scale, enable_audio)) {
        delete b;
        return nullptr;
    }
    return b;
}

#endif /* WSC_DESKTOP_SDL2 */

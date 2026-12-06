/*
 * main.cpp — wsc_desktop: desktop front-end for the WSC native port.
 *
 * Usage:
 *   wsc_desktop <rom.wsc> [--frames N] [--ppm PREFIX] [--scale N]
 *               [--no-audio] [--sram PATH]
 *
 *   --frames N   run N frames then exit; headless (no window), useful with
 *                --ppm for regression dumps. 0 = unlimited.
 *   --ppm PREFIX write each frame to PREFIX_<nnnnnn>.ppm (forces the
 *                dependency-free null backend; SDL window + PPM capture
 *                combined is a TODO).
 *   --scale N    window size multiplier for the SDL backend (default 3).
 *   --no-audio   do not initialize audio output.
 *   --sram PATH  backup save file (default: <rom>.sav).
 *
 * Backend selection: SDL2 when the build found it and the run is
 * interactive; null backend (PPM + audio sink) for headless runs or when
 * SDL initialization fails.
 *
 * Frame pacing: the LCD refreshes at WSC_FRAME_HZ_X100 (7547 -> 75.47Hz);
 * the main loop aligns to a steady_clock grid with sleep_until and
 * re-anchors after a stall so paused/debug runs don't burst on resume.
 */
#include "wsc_hal.h"
#include "backend_null.h"
#include "backend_sdl.h"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

/* 1e9 * 100 / 7547 = 13,250,431 ns per frame (~75.47 Hz). */
constexpr int64_t kFramePeriodNs =
    (int64_t)1000000000 * 100 / (int64_t)WSC_FRAME_HZ_X100;

volatile sig_atomic_t g_sig_quit = 0;
extern "C" void on_signal(int) { g_sig_quit = 1; }

struct Options {
    const char *rom         = nullptr;
    const char *ppm_prefix  = nullptr;
    const char *sram        = nullptr;
    long        frames      = -1; /* -1/0 = unlimited */
    int         scale       = 3;
    bool        no_audio    = false;
};

void usage(const char *argv0) {
    std::fprintf(stderr,
        "usage: %s <rom.wsc> [--frames N] [--ppm PREFIX] [--scale N]"
        " [--no-audio] [--sram PATH]\n"
        "  keys: arrows=dpad  X/J=A  Z/K=B  Return=START  Esc/Q=quit\n",
        argv0);
}

/* ---- HostVt trampolines: route HAL callbacks into the backend object --- */
void host_present_fb(const uint16_t *fb, int w, int h, void *user) {
    static_cast<WscBackend *>(user)->present_fb(fb, w, h);
}

void host_push_audio(const int16_t *stereo, size_t frames, int rate, void *user) {
    static_cast<WscBackend *>(user)->push_audio(stereo, frames, rate);
}

uint16_t host_poll_input(void *user) {
    /* WSC_AUTOPRESS=N   : press START once at frame N (BIOS boot-through test)
     * WSC_AUTOTAP=N     : from frame N, tap A+START every 40 frames (game) */
    static int ap_frame = -2, at_frame = -2;
    static uint32_t now = 0;
    if (ap_frame == -2) {
        const char *e1 = getenv("WSC_AUTOPRESS");
        const char *e2 = getenv("WSC_AUTOTAP");
        ap_frame = e1 ? atoi(e1) : -1;
        at_frame = e2 ? atoi(e2) : -1;
    }
    const uint32_t f = now++;
    if (ap_frame >= 0 && (int)f == ap_frame)
        return 0x0400;                                  /* START */
    if (at_frame >= 0 && (int)f >= at_frame && ((f - (uint32_t)at_frame) % 40) < 6)
        return 0x0400 | 0x0100;                         /* START+A */
    return static_cast<WscBackend *>(user)->poll_input();
}

std::string default_sram_path(const char *rom) {
    std::string s(rom);
    const size_t dot = s.rfind('.');
    if (dot != std::string::npos &&
        (s.compare(dot, 4, ".wsc") == 0 || s.compare(dot, 4, ".WSC") == 0))
        s.resize(dot);
    s += ".sav";
    return s;
}

} // namespace

int main(int argc, char **argv) {
    Options opt;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc)        opt.frames = std::strtol(argv[++i], nullptr, 0);
        else if (a == "--ppm" && i + 1 < argc)      opt.ppm_prefix = argv[++i];
        else if (a == "--scale" && i + 1 < argc)    opt.scale = std::atoi(argv[++i]);
        else if (a == "--sram" && i + 1 < argc)     opt.sram = argv[++i];
        else if (a == "--no-audio")                 opt.no_audio = true;
        else if (a == "-h" || a == "--help")        { usage(argv[0]); return 0; }
        else if (!opt.rom && !a.empty() && a[0] != '-') opt.rom = argv[i];
        else                                        { usage(argv[0]); return 2; }
    }
    if (!opt.rom) { usage(argv[0]); return 2; }
    if (opt.scale < 1) opt.scale = 1;
    if (opt.scale > 8) opt.scale = 8;
    if (!opt.sram) {
        static const std::string sram_default = default_sram_path(opt.rom);
        opt.sram = sram_default.c_str();
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    /* Headless when a frame budget or PPM dump is requested (PPM writing is
     * a null-backend capability per the platform contract). */
    const bool headless = opt.frames > 0 || opt.ppm_prefix != nullptr;

    WscBackend *backend = nullptr;
    if (!headless) {
#ifdef WSC_DESKTOP_SDL2
        backend = wsc_backend_sdl_create(opt.scale, !opt.no_audio);
        if (!backend)
            std::fprintf(stderr, "wsc_desktop: SDL2 backend failed, "
                                 "falling back to null backend\n");
#else
        std::fprintf(stderr, "wsc_desktop: built without SDL2, "
                             "using null backend\n");
#endif
    }
    if (!backend) backend = wsc_backend_null_create(opt.ppm_prefix);

    std::fprintf(stderr, "wsc_desktop: rom=%s backend=%s audio=%s\n",
                 opt.rom, backend->name(),
                 (!opt.no_audio && !headless) ? "on" : "off");

    WscHostVt vt{};
    vt.user        = backend;
    vt.present_fb  = host_present_fb;
    vt.push_audio  = host_push_audio;
    vt.poll_input  = host_poll_input;

    WscHal *hal = nullptr;
    const int rc = wsc_hal_create(&hal, opt.rom, opt.sram, &vt);
    if (rc != 0 || !hal) {
        std::fprintf(stderr, "wsc_desktop: wsc_hal_create failed (rc=%d)\n", rc);
        delete backend;
        return 1;
    }

    const bool throttle = !headless;
    auto t0 = std::chrono::steady_clock::now();
    uint32_t ran = 0;
    for (;;) {
        if (opt.frames > 0 && (long)ran >= opt.frames) break;
        if (g_sig_quit || backend->should_quit()) break;

        wsc_hal_run_frame(hal);
        ran++;

        if (throttle) {
            const auto target = t0 + std::chrono::nanoseconds(kFramePeriodNs * (int64_t)ran);
            std::this_thread::sleep_until(target);
            const auto now = std::chrono::steady_clock::now();
            if (now > target + std::chrono::nanoseconds(kFramePeriodNs))
                t0 = now - std::chrono::nanoseconds(kFramePeriodNs * (int64_t)ran);
        }
    }

    wsc_hal_save_sram(hal);
    wsc_hal_destroy(hal);
    std::fprintf(stderr, "wsc_desktop: %u frames done\n", ran);
    delete backend;
    return 0;
}

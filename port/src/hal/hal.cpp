/*
 * hal.cpp — HAL glue (integration-owned).
 * Minimal frame pump valid from day one: advances sys/video/apu and
 * presents. As ported game code lands in src/game/, the boot shim hooks
 * in here (see docs/wsc_porting.md).
 */
#include "wsc_hal.h"
#include "../recomp/wsc_rt.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

struct WscHal {
    WscMem      mem{};
    WscVideo   *video = nullptr;
    WscApu     *apu = nullptr;
    WscSys     *sys = nullptr;
    WscCpu     *cpu = nullptr;
    WscHostVt   host{};
    char       *sram_path = nullptr;
    std::vector<uint16_t> fb;
    std::vector<int16_t>  audiobuf;
    uint32_t    frames = 0;
};

extern "C" int wsc_hal_create(WscHal **out, const char *rom_path,
                              const char *sram_path, const WscHostVt *host) {
    *out = nullptr;
    FILE *f = fopen(rom_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || (sz & 0xFFFF)) { fclose(f); return -2; }
    uint8_t *rom = (uint8_t *)malloc((size_t)sz);
    if (!rom || fread(rom, 1, (size_t)sz, f) != (size_t)sz) { free(rom); fclose(f); return -3; }
    fclose(f);

    WscHal *h = new WscHal();
    wsc_mem_init(&h->mem, rom, (uint32_t)sz);
    /* console boot ROM (optional): WSC_BIOS=path or rom/boot.rom —
     * lets the internal firmware itself run natively via the lifter. */
    const char *bios_path = getenv("WSC_BIOS");
    if ((!bios_path || !*bios_path) &&
        (f = fopen("rom/boot.rom", "rb")) != nullptr) { bios_path = "rom/boot.rom"; }
    if (bios_path && *bios_path && (f = fopen(bios_path, "rb")) != nullptr) {
        fseek(f, 0, SEEK_END); long bs = ftell(f); fseek(f, 0, SEEK_SET);
        if (bs == 0x1000 || bs == 0x2000) {
            uint8_t *bios = (uint8_t *)malloc((size_t)bs);
            if (fread(bios, 1, (size_t)bs, f) == (size_t)bs) {
                h->mem.bios = bios; h->mem.bios_size = (uint32_t)bs;
            } else free(bios);
        }
        fclose(f);
    }
    h->sys   = wsc_sys_create(&h->mem);
    h->video = wsc_video_create(&h->mem, h->sys);
    h->apu   = wsc_apu_create(&h->mem);
    h->mem.video = h->video; h->mem.apu = h->apu; h->mem.sys = h->sys;
    h->cpu = new WscCpu{};
    wsc_cpu_boot(h->cpu, &h->mem);
    if (host) h->host = *host;
    if (sram_path && *sram_path) {
        h->sram_path = strdup(sram_path);
        FILE *s = fopen(sram_path, "rb");
        if (s) {
            size_t n = fread(h->mem.sram, 1, WSC_SRAM_SIZE, s);
            (void)n; fclose(s);
        }
    }
    h->fb.resize(WSC_FB_PIXELS);
    h->audiobuf.resize((size_t)(WSC_AUDIO_RATE / 75) * 2 + 64);
    *out = h;
    return 0;
}

extern "C" void wsc_hal_destroy(WscHal *h) {
    if (!h) return;
    if (getenv("WSC_DUMPONEXIT")) {
        FILE *d = fopen(getenv("WSC_DUMPONEXIT"), "wb");
        if (d) { fwrite(h->mem.ram, 1, WSC_RAM_SIZE, d); fclose(d); }
    }
    wsc_hal_save_sram(h);
    wsc_video_destroy(h->video);
    wsc_apu_destroy(h->apu);
    wsc_sys_destroy(h->sys);
    free(h->mem.rom);
    free(h->sram_path);
    delete h;
}

extern "C" void wsc_hal_run_frame(WscHal *h) {
    if (h->host.poll_input) h->mem.keys = h->host.poll_input(h->host.user);

    /* Frame: run ported game code (drives sys quarter-frames internally),
     * then render + mix + present. */
    wsc_recomp_frame(h->cpu);

    static int vdbg = -1;
    if (vdbg < 0) vdbg = getenv("WSC_VDBG") ? 1 : 0;
    if (vdbg && (h->frames % 30) == 29 && h->video) {
        std::fprintf(stderr, "[vdbg f%u] disp=%02x vmode=%02x spbc=%02x/%02x fgbg=%02x"
                             " ie=%02x is=%02x halted=%d icount=%llu\n",
                     h->frames,
                     wsc_video_io_read(h->video, 0x00), wsc_video_io_read(h->video, 0x60),
                     wsc_video_io_read(h->video, 0x04), wsc_video_io_read(h->video, 0x06),
                     wsc_video_io_read(h->video, 0x07),
                     wsc_sys_io_read(h->sys, 0xB2), wsc_sys_io_read(h->sys, 0xB4),
                     h->cpu->halted, (unsigned long long)h->cpu->icount);
    }

    wsc_video_frame(h->video, h->fb.data());
    size_t frames = WSC_AUDIO_RATE * h->frames / 75 +
                    (WSC_AUDIO_RATE / 75) - (WSC_AUDIO_RATE * h->frames / 75);
    if (frames > h->audiobuf.size() / 2) frames = h->audiobuf.size() / 2;
    wsc_apu_mix(h->apu, h->audiobuf.data(), frames);
    if (h->host.push_audio) h->host.push_audio(h->audiobuf.data(), frames, WSC_AUDIO_RATE, h->host.user);
    if (h->host.present_fb) h->host.present_fb(h->fb.data(), WSC_SCREEN_W, WSC_SCREEN_H, h->host.user);
    h->frames++;
}

extern "C" int wsc_hal_save_sram(WscHal *h) {
    if (!h || !h->sram_path) return 0;
    FILE *s = fopen(h->sram_path, "wb");
    if (!s) return -1;
    fwrite(h->mem.sram, 1, WSC_SRAM_SIZE, s);
    fclose(s);
    return 0;
}

extern "C" WscMem         *wsc_hal_mem(WscHal *h)   { return h ? &h->mem : nullptr; }
extern "C" WscVideo       *wsc_hal_video(WscHal *h) { return h ? h->video : nullptr; }
extern "C" WscApu         *wsc_hal_apu(WscHal *h)   { return h ? h->apu : nullptr; }
extern "C" WscSys         *wsc_hal_sys(WscHal *h)   { return h ? h->sys : nullptr; }
extern "C" const uint16_t *wsc_hal_fb(WscHal *h)    { return h ? h->fb.data() : nullptr; }
extern "C" uint32_t        wsc_hal_frame_count(WscHal *h) { return h ? h->frames : 0; }

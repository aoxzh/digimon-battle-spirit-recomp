/*
 * hal_stubs.cpp — TEMPORARY stub implementations of the HAL submodule
 * factories (wsc_ppu/apu/sys/io/bus are being landed by parallel agents).
 *
 * Only compiled when CMake is configured with WSC_DESKTOP_STUB_HAL=ON in
 * standalone mode, so the desktop platform layer (backend selection,
 * frame pump, PPM writer, pacing) can be smoke-tested before the real
 * modules exist. DELETE/ignore once src/hal carries the real modules;
 * never linked into the shared wsc_hal target from the top-level build.
 *
 * Stub behaviour:
 *   - memory: real bank math (needed by hal.cpp's create path), flat
 *     RAM/SRAM/ROM reads, ignored ROM writes.
 *   - video: paints a moving RGB565 gradient so PPM output is verifiable
 *     and successive frames differ.
 *   - apu:   mixes digital silence.
 *   - sys:   no timers/IRQs; keypad scan returns "no keys".
 */
#include "wsc_modules.h"

#include <cstdlib>
#include <cstring>

/* ---- memory / bus ------------------------------------------------------- */

extern "C" void wsc_mem_init(WscMem *m, const uint8_t *rom, uint32_t rom_size) {
    std::memset(m, 0, sizeof *m);
    m->rom            = (uint8_t *)rom; /* borrowed, like the real module */
    m->rom_size       = rom_size;
    m->rom_bank_mask  = rom_size >= 0x10000u ? (rom_size >> 16) - 1u : 0u;
}

extern "C" bool wsc_phys_rom_bank(const WscMem *m, uint32_t phys, uint32_t *bank_out) {
    if (phys < WSC_P_ROM20 || phys > WSC_P_TOP) return false;
    uint32_t slot = (phys >> 16) & 0xFu; /* 2..15 */
    uint32_t bank;
    if (slot == 2)      bank = m->bank[2];
    else if (slot == 3) bank = m->bank[3];
    else                bank = ((m->bank[0] & 0xFu) << 4) | slot;
    if (bank_out) *bank_out = bank & m->rom_bank_mask;
    return true;
}

extern "C" uint8_t wsc_phys_r8(WscMem *m, uint32_t phys) {
    phys &= WSC_P_TOP;
    if (phys < WSC_P_SRAM)                        return m->ram[phys];
    if (phys < WSC_P_ROM20)                       return m->sram[phys - WSC_P_SRAM];
    uint32_t bank = 0;
    if (wsc_phys_rom_bank(m, phys, &bank))
        return m->rom[((uint64_t)bank << 16) | (phys & 0xFFFFu)];
    return 0xFF;
}

extern "C" uint16_t wsc_phys_r16(WscMem *m, uint32_t phys) {
    return (uint16_t)(wsc_phys_r8(m, phys) | (wsc_phys_r8(m, phys + 1) << 8));
}

extern "C" void wsc_phys_w8(WscMem *m, uint32_t phys, uint8_t v) {
    phys &= WSC_P_TOP;
    if (phys < WSC_P_SRAM)  m->ram[phys] = v;
    else if (phys < WSC_P_ROM20) m->sram[phys - WSC_P_SRAM] = v;
    /* ROM writes ignored */
}

extern "C" void wsc_phys_w16(WscMem *m, uint32_t phys, uint16_t v) {
    wsc_phys_w8(m, phys, (uint8_t)(v & 0xFF));
    wsc_phys_w8(m, phys + 1, (uint8_t)(v >> 8));
}

/* ---- opaque module bodies ----------------------------------------------- */

namespace {
struct StubVideo { uint32_t frame = 0; };
struct StubApu   {};
struct StubSys   {};
} // namespace

extern "C" WscVideo *wsc_video_create(WscMem * /*mem*/, WscSys * /*sys*/) {
    return (WscVideo *)new StubVideo();
}
extern "C" void wsc_video_destroy(WscVideo *v) { delete (StubVideo *)v; }

extern "C" void wsc_video_frame(WscVideo *v, uint16_t *fb) {
    StubVideo *sv = (StubVideo *)v;
    for (int y = 0; y < WSC_SCREEN_H; y++) {
        for (int x = 0; x < WSC_SCREEN_W; x++) {
            const unsigned r = ((unsigned)x * 31u) / (unsigned)WSC_SCREEN_W;
            const unsigned g = (sv->frame * 5u) & 0x3Fu;
            const unsigned b = ((unsigned)y * 31u) / (unsigned)WSC_SCREEN_H;
            fb[(size_t)y * WSC_SCREEN_W + x] =
                (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
    sv->frame++;
}

extern "C" void wsc_video_render_line(WscVideo *v, int line, uint16_t *out224) {
    StubVideo *sv = (StubVideo *)v;
    for (int x = 0; x < WSC_SCREEN_W; x++) {
        const unsigned r = ((unsigned)x * 31u) / (unsigned)WSC_SCREEN_W;
        const unsigned g = (sv->frame * 5u) & 0x3Fu;
        const unsigned b = ((unsigned)(line < 0 ? 0 : line) * 31u) / (unsigned)WSC_SCREEN_H;
        out224[x] = (uint16_t)((r << 11) | (g << 5) | b);
    }
}

extern "C" uint8_t wsc_video_io_read(WscVideo *, uint8_t) { return 0; }
extern "C" void    wsc_video_io_write(WscVideo *, uint8_t, uint8_t) {}

extern "C" WscApu *wsc_apu_create(WscMem *) { return (WscApu *)new StubApu(); }
extern "C" void wsc_apu_destroy(WscApu *a) { delete (StubApu *)a; }
extern "C" void wsc_apu_mix(WscApu *, int16_t *out, size_t frames) {
    std::memset(out, 0, frames * 2 * sizeof(int16_t));
}
extern "C" uint8_t wsc_apu_io_read(WscApu *, uint8_t) { return 0; }
extern "C" void    wsc_apu_io_write(WscApu *, uint8_t, uint8_t) {}
extern "C" void    wsc_apu_dma_tick(WscApu *, uint32_t) {}

extern "C" WscSys *wsc_sys_create(WscMem *) { return (WscSys *)new StubSys(); }
extern "C" void wsc_sys_destroy(WscSys *s) { delete (StubSys *)s; }
extern "C" void wsc_sys_advance(WscSys *, uint32_t, WscVideo *) {}
extern "C" int  wsc_sys_irq_take(WscSys *s, uint8_t *vector_out) {
    (void)s;
    if (vector_out) *vector_out = 0;
    return -1;
}
extern "C" void wsc_sys_on_line(WscSys *, int) {}
extern "C" uint8_t wsc_sys_io_read(WscSys *, uint8_t) { return 0; }
extern "C" void    wsc_sys_io_write(WscSys *, uint8_t, uint8_t) {}
extern "C" uint8_t wsc_sys_keypad_scan(WscSys *) { return 0; }

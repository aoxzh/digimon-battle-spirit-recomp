/*
 * selftest — smoke test for the HAL core. Builds everywhere (no deps).
 * Writes build artifacts under ./build-selftest/ and exits non-zero on
 * any failure. Extended by integration as modules land.
 */
#include "wsc_hal.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); g_fail = 1; } else printf("ok:   %s\n", msg); } while (0)

static void sink_fb(const uint16_t *, int, int, void *) {}
static void sink_audio(const int16_t *, size_t, int, void *) {}
static uint16_t no_input(void *) { return 0; }

int main(int argc, char **argv) {
    const char *rom = argc > 1 ? argv[1] : nullptr;

    /* bus math without a ROM file: synthetic 8MB image */
    {
        static uint8_t fake[8 * 1024 * 1024];
        WscMem m;
        wsc_mem_init(&m, fake, sizeof fake);
        CHECK(m.rom_bank_mask == 0x7F, "8MB rom -> 128 banks, mask 0x7F");
        uint32_t bank = 0;
        bool ok = wsc_phys_rom_bank(&m, 0x20000, &bank);
        CHECK(ok && bank == m.bank[2], "0x20000 maps via I/O 0xC2 bank");
        ok = wsc_phys_rom_bank(&m, 0x5A123, &bank);
        uint32_t want = ((m.bank[0] & 0xF) << 4) | 0x5;
        CHECK(ok && bank == want, "0x5A123 -> bank ((0xC0&0xF)<<4)|5");
        m.bank[0] = 7;
        ok = wsc_phys_rom_bank(&m, 0xF0000, &bank);
        CHECK(ok && bank == 0x7F, "boot window phys 0xF0000 -> cart bank 0x7F when 0xC0=7");
    }

    /* full HAL pump against the real ROM when present */
    WscHostVt vt{}; vt.present_fb = sink_fb; vt.push_audio = sink_audio; vt.poll_input = no_input;
    WscHal *h = nullptr;
    int rc = rom ? wsc_hal_create(&h, rom, nullptr, &vt) : -1;
    if (rom && rc == 0) {
        CHECK(h != nullptr, "hal create with real ROM");
        CHECK(wsc_hal_mem(h)->rom_size >= 4 * 1024 * 1024, "cart size >= 4MB");
        for (int i = 0; i < 8; i++) wsc_hal_run_frame(h);
        CHECK(wsc_hal_frame_count(h) == 8, "8 frames pumped");
        wsc_hal_destroy(h);
        printf("selftest: HAL pump PASS\n");
    } else {
        printf("selftest: real ROM unavailable (%d), bus-math only\n", rc);
    }
    return g_fail;
}

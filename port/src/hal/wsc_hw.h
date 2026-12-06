/*
 * wsc_hw.h — WonderSwan Color hardware model contracts for the native port.
 *
 * Facts pinned from Mednafen src/wswan/{memory,gfx,sound,interrupt}.cpp (GPL)
 * and MAME src/mame/bandai/wswan.cpp. Target game:
 *   Digimon Tamers - Battle Spirit Ver. 1.5 (Japan), 8MB WSC cart.
 *
 * Native-port model: original V30MZ (16-bit x86 superset) game code is
 * progressively recompiled to C and linked against this HAL. All hardware
 * state lives in plain structs here; the PPU/APU/sys modules render/mix on
 * the host. No CPU emulation in the end state.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- fixed hardware constants ---------------------------------------- */
#define WSC_SCREEN_W        224
#define WSC_SCREEN_H        144
#define WSC_FB_PIXELS       (WSC_SCREEN_W * WSC_SCREEN_H)  /* RGB565 output fb */

#define WSC_CPU_HZ          3072000u   /* NEC V30MZ */
#define WSC_CYCLES_PER_LINE 256u
#define WSC_LINES_DEFAULT   159u       /* LCDVtotal (I/O 0x16, reset 158) + 1 */
#define WSC_CYCLES_PER_FRAME_DEFAULT (WSC_CYCLES_PER_LINE * WSC_LINES_DEFAULT)
#define WSC_FRAME_HZ_X100   7547u      /* 3.072e6 / 40704 = 75.47 Hz */
#define WSC_AUDIO_RATE      48000u     /* host mix rate; APU resamples from 3.072MHz timebase */

#define WSC_RAM_SIZE        0x10000u   /* unified work + VRAM + sound-sample RAM */
#define WSC_SRAM_SIZE       0x10000u   /* cart backup window (banked via I/O 0xC1) */
#define WSC_PALETTE_OFFSET  0xFE00u    /* WSC palette RAM overlays RAM top: 16x16 x 12-bit BGR = 512B */

/* physical 20-bit map (bank nibble = (A >> 16) & 0xF) */
#define WSC_P_RAM    0x00000u   /* 64KB unified RAM                      */
#define WSC_P_SRAM   0x10000u   /* cart SRAM window,  bank sel I/O 0xC1  */
#define WSC_P_ROM20  0x20000u   /* 64KB cart window,   bank sel I/O 0xC2 */
#define WSC_P_ROM30  0x30000u   /* 64KB cart window,   bank sel I/O 0xC3 */
#define WSC_P_ROM40  0x40000u   /* .. 0xFFFFF: 12 slots, bank ((0xC0&0xF)<<4)|slot */
#define WSC_P_TOP    0xFFFFFu

/* ---- buttons (logical; platform layer maps host input to these) ------ */
/* WS shell: two 4-way groups (X1..X4, Y1..Y4) + A + B + START.
 * Exact keypad I/O bit mapping is owned by wsc_sys.c; these are the
 * logical bits used across the port. */
#define WSC_BTN_UP     0x0001
#define WSC_BTN_DOWN   0x0002
#define WSC_BTN_LEFT   0x0004
#define WSC_BTN_RIGHT  0x0008
#define WSC_BTN_Y1     0x0010  /* vertical group raw: Y1 */
#define WSC_BTN_Y2     0x0020
#define WSC_BTN_Y3     0x0040
#define WSC_BTN_Y4     0x0080
#define WSC_BTN_A      0x0100
#define WSC_BTN_B      0x0200
#define WSC_BTN_START  0x0400

/* ---- machine memory -------------------------------------------------- */
typedef struct WscMem {
    uint8_t  ram[WSC_RAM_SIZE];      /* bank 0: code data + tiles + maps + sprites + samples */
    uint8_t  sram[WSC_SRAM_SIZE];    /* save RAM image (single bank image for now) */
    uint8_t *rom;                    /* cart image, borrowed pointer */
    uint32_t rom_size;               /* bytes, multiple of 64KB */
    uint32_t rom_bank_mask;          /* (rom_size>>16)-1 : power-of-two mirroring */
    const uint8_t *bios;             /* console boot ROM dump (optional, 4/8KB) */
    uint32_t bios_size;              /* 0 = absent */
    uint8_t  bank[4];                /* latched I/O 0xC0..0xC3 */
    bool     bios_window_cart;       /* port 0xA0 bit0: 0xF0000 window -> cart bank F */
    uint16_t keys;                   /* WSC_BTN_* set = pressed */
    /* module backrefs wired by hal.cpp after creation (io dispatch uses them) */
    struct WscVideo *video;
    struct WscApu   *apu;
    struct WscSys   *sys;
} WscMem;

/* Reset WscMem and attach the cart image (borrows rom, copies nothing). */
void wsc_mem_init(WscMem *m, const uint8_t *rom, uint32_t rom_size);

/* Map physical 0x20000..0xFFFFF to a cart bank index (0..rom_bank_mask).
 * Returns false when phys is not inside a ROM window. */
bool wsc_phys_rom_bank(const WscMem *m, uint32_t phys, uint32_t *bank_out);

/* Physical-space bus accessors (dispatch to RAM/SRAM/ROM + I/O hooks in
 * wsc_io.c for the register ranges). ROM writes are ignored (open-bus read
 * of 0xFF semantics for unmapped). */
uint8_t  wsc_phys_r8 (WscMem *m, uint32_t phys);
uint16_t wsc_phys_r16(WscMem *m, uint32_t phys);
void     wsc_phys_w8 (WscMem *m, uint32_t phys, uint8_t  v);
void     wsc_phys_w16(WscMem *m, uint32_t phys, uint16_t v);

/* V30MZ 8086-style logical -> physical translation helper. */
static inline uint32_t wsc_segoff_phys(uint16_t seg, uint16_t off) {
    return (((uint32_t)seg << 4) + (uint32_t)off) & 0xFFFFFu;
}

#ifdef __cplusplus
}
#endif

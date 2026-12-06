/*
 * wsc_modules.h — factory + I/O contracts for the HAL submodules.
 * Ownership:
 *   wsc_ppu.cpp  (video)   — agent-owned, implements WscVideo factory
 *   wsc_apu.cpp  (audio)   — agent-owned, implements WscApu factory
 *   wsc_sys.cpp  (timers/IRQ/input/RTC) — agent-owned, implements WscSys
 *   wsc_io.cpp   (I/O dispatch), wsc_bus.cpp (bus) — agent-owned
 *   hal.cpp      (glue)    — integration-owned; DO NOT modify without
 *                            updating this file.
 * Submodules may add their own private headers; they must not change this
 * contract file or wsc_hw.h.
 */
#pragma once
#include "wsc_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WscVideo WscVideo;
typedef struct WscApu   WscApu;
typedef struct WscSys   WscSys;

/* ---- video (wsc_ppu.cpp) --------------------------------------------- */
/* sys is provided because per-line rendering drives LCD line/line-compare/
 * vblank interrupt triggers via wsc_sys_on_line(). */
WscVideo *wsc_video_create(WscMem *mem, WscSys *sys);
void      wsc_video_destroy(WscVideo *v);
/* Render one full frame from RAM/register state into fb (RGB565,
 * WSC_FB_PIXELS entries). Internally walks lines 0..LCDVtotal and calls
 * wsc_sys_on_line() per line (-1 at vblank start) so timers/IRQs fire. */
void      wsc_video_frame(WscVideo *v, uint16_t *fb);
/* Optional per-line entry point (frame() is a loop over this). */
void      wsc_video_render_line(WscVideo *v, int line, uint16_t *out224);
/* I/O hooks for the video port ranges (0x00..0x3F, 0x60, and the
 * 0xA0..0xAF gfx-dispatched subset owned by video). */
uint8_t   wsc_video_io_read (WscVideo *v, uint8_t port);
void      wsc_video_io_write(WscVideo *v, uint8_t port, uint8_t val);
/* Time-driven scanline for port 0x02 reads between renders (sys drives it). */
void      wsc_video_set_line(WscVideo *v, int line);

/* ---- audio (wsc_apu.cpp) ---------------------------------------------- */
WscApu   *wsc_apu_create(WscMem *mem);
void     wsc_apu_destroy(WscApu *a);
/* Mix `frames` stereo s16 frames (interleaved L,R) at WSC_AUDIO_RATE,
 * advancing channel state on the 3.072MHz timebase. */
void     wsc_apu_mix(WscApu *a, int16_t *out, size_t frames);
/* Sound DMA + HyperVoice + PSG register hooks (0x80..0x95, 0x6A..0x6B and
 * DMA regs as documented in the module). */
uint8_t  wsc_apu_io_read (WscApu *a, uint8_t port);
void     wsc_apu_io_write(WscApu *a, uint8_t port, uint8_t val);
/* Sound DMA tick: called by sys advance with elapsed cycles; pulls samples
 * from RAM per configured rate (4k/6k/12k/24k) into HyperVoice/ch2. */
void     wsc_apu_dma_tick(WscApu *a, uint32_t cycles_delta);

/* ---- system: timers / IRQ / input / RTC (wsc_sys.cpp) ----------------- */
WscSys  *wsc_sys_create(WscMem *mem);
void    wsc_sys_destroy(WscSys *s);
/* Advance wall state by cycles; updates HBlank/VBlank timers, RTC, and
 * latches pending IRQs from the video line counter. */
void    wsc_sys_advance(WscSys *s, uint32_t cycles_delta, WscVideo *video);
/* IRQ sources (MAME order/priority, HBLTMR highest .. STX lowest). */
enum {
    WSC_IRQ_STX = 0, WSC_IRQ_KEY, WSC_IRQ_RTC, WSC_IRQ_SRX,
    WSC_IRQ_LCMP, WSC_IRQ_VBLTMR, WSC_IRQ_VBL, WSC_IRQ_HBLTMR,
    WSC_IRQ_COUNT
};
extern "C" void wsc_sys_irq_reassert(WscSys *s, int src_index); /* If an enabled IRQ is pending: acknowledge it (clears IF bit like the
 * hardware write-1-to-clear) and return its vector number = IRQ base
 * (I/O 0xB0) + source index. Returns -1 when none pending. */
int     wsc_sys_irq_take(WscSys *s, uint8_t *vector_out);
uint8_t wsc_sys_istatus_dbg(WscSys *s);
uint8_t wsc_sys_ienable_dbg(WscSys *s);
uint8_t wsc_sys_ivec_dbg(WscSys *s);
uint8_t wsc_sys_btimer_dbg(WscSys *s);
uint16_t wsc_sys_hbcount_dbg(WscSys *s);
/* Notify sys of line transitions (called by video). */
void    wsc_sys_on_line(WscSys *s, int line);       /* -1 = vblank start */
/* Register hooks for the sys-owned port range (0xA2..0xAF timers etc.,
 * 0xB0..0xBF IRQ controller, keypad read port). */
uint8_t wsc_sys_io_read (WscSys *s, uint8_t port);
void    wsc_sys_io_write(WscSys *s, uint8_t port, uint8_t val);
/* Keypad interrupt auto-fire support: ports write selects row; polling
 * this returns the raw keypad nibble for the selected group. Kept in sys
 * because the KEY IRQ lives here. */
uint8_t wsc_sys_keypad_scan(WscSys *s);

#ifdef __cplusplus
}
#endif

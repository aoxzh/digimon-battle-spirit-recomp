/*
 * wsc_sys.cpp — HBlank/VBlank timers, interrupt controller, keypad, RTC-lite.
 * Spec: Mednafen src/wswan/interrupt.cpp (0xB0/0xB2/0xB6), gfx.cpp (0xA2-0xAB),
 *       memory.cpp (keypad port 0xB5: write V>>4 selects groups,
 *       read = (which<<4)|latch; latch = buttons/X/Y nibbles).
 * Button bits: X1-4 b0-3, Y1-4 b4-7, START b8, B b9, A b10.
 * IRQ bit order: 0=STX 1=KEY 2=RTC 3=SRX 4=LCMP 5=VBLTMR 6=VBL 7=HBLTMR.
 * Vector index = IVectorBase + source; V30 fetches IVT entry at index*4.
 */
#include "wsc_modules.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>

struct WscSys {
    WscMem  *mem;
    uint8_t  btimer_ctrl;        /* I/O 0xA2 */
    uint16_t hb_period, vb_period;
    uint16_t hb_count,  vb_count;
    bool     hb_run, vb_run;
    uint8_t  ivec_base;          /* I/O 0xB0 */
    uint8_t  ienable, istatus;   /* 0xB2 / 0xB6(ack w1c) */
    uint8_t  line_compare;       /* I/O 0x03 (routed here, not to video) */
    uint16_t last_keys;
    uint32_t vbl_count;          /* frames since boot */
    int      frame_line;         /* 0..158 scanline time model */
    uint8_t  rtc_regs[4];        /* minimal RTC image (TODO full RTC) */
    uint8_t  serial[8];          /* stub */
    uint8_t  button_which;       /* I/O 0xB5 group select (V>>4) */
    uint8_t  button_latch;
};

extern "C" WscSys *wsc_sys_create(WscMem *mem) {
    WscSys *s = new WscSys();
    std::memset(s, 0, sizeof *s);
    s->mem = mem;
    s->line_compare = 0xBB;      /* reset value */
    return s;
}
extern "C" void wsc_sys_destroy(WscSys *s) { delete s; }

/* MAME set_irq_line(): a source latches only if its enable bit is set at
 * assert time — MiSTer IRQ.vhd agrees ("断言需该源已使能才锁存").  Without the
 * gate, VBL latches during HBLTMR storms (PCM playback) and the BIOS frame
 * semaphore [0xF754] would be delivered mid-jingle instead of after it. */
static inline void irq_assert(WscSys *s, int bit) {
    if ((s->ienable & (1u << bit)) && !(s->istatus & (1u << bit)))
        s->istatus |= (uint8_t)(1u << bit);                        /* edge style */
}

extern "C" void wsc_sys_on_line(WscSys *s, int line) {
    if (line < 0) { irq_assert(s, WSC_IRQ_VBL); s->vbl_count++; return; }
    if (line == s->line_compare) irq_assert(s, WSC_IRQ_LCMP);
}

extern "C" int wsc_sys_irq_take(WscSys *s, uint8_t *vector_out) {
    /* MAME handle_irqs() priority: HBLTMR > VBL > VBLTMR > LCMP > SRX >
     * RTC > KEY > STX.  The old low-bit-first order handed VBL to the CPU
     * ahead of a pending HBLTMR; with the PCM streamer firing every line
     * that let the BIOS frame-wait [0xF754] release mid-jingle and the
     * main loop skipped the logo hold entirely (MAME parks it ~158 frames,
     * and the early wake corrupts later phase state: f463 slot flip,
     * f1519 white screen). */
    for (int i = 7; i >= 0; i--) {
        const uint8_t bit = 1u << i;
        if ((s->ienable & s->istatus) & bit) {
            s->istatus &= ~bit;                    /* take = ack (game also writes 0xB6) */
            if (vector_out) *vector_out = (uint8_t)(s->ivec_base + i);
            return i;
        }
    }
    return -1;
}

/* Put back a taken IRQ (used when the dispatch target turns out invalid —
 * real hardware never takes an interrupt through a half-installed vector). */
extern "C" uint8_t wsc_sys_istatus_dbg(WscSys *s) { return s->istatus; }
extern "C" uint8_t wsc_sys_ienable_dbg(WscSys *s) { return s->ienable; }
extern "C" uint8_t wsc_sys_ivec_dbg(WscSys *s)    { return s->ivec_base; }
extern "C" uint8_t wsc_sys_btimer_dbg(WscSys *s)  { return s->btimer_ctrl; }
extern "C" uint16_t wsc_sys_hbcount_dbg(WscSys *s) { return s->hb_count; }

extern "C" void wsc_sys_irq_reassert(WscSys *s, int src_index) {
    if (src_index >= 0 && src_index < 8) s->istatus |= (uint8_t)(1u << src_index);
}

extern "C" void wsc_sys_advance(WscSys *s, uint32_t cycles_delta, WscVideo *video) {
    if (s->mem->apu) wsc_apu_dma_tick(s->mem->apu, cycles_delta);
    /* keypad change IRQ (edge on state change) */
    if (s->mem->keys != s->last_keys) {
        s->last_keys = s->mem->keys;
        irq_assert(s, WSC_IRQ_KEY);
    }
    uint32_t lines = cycles_delta / WSC_CYCLES_PER_LINE;
    for (uint32_t l = 0; l < lines; l++) {
        /* scanline time model: video line counter + line events */
        s->frame_line = (s->frame_line + 1) % (int)WSC_LINES_DEFAULT;
        if (video) wsc_video_set_line(video, s->frame_line);
        if (s->frame_line == 144) {          /* MAME: single VBL per frame @144 */
            irq_assert(s, WSC_IRQ_VBL);
            s->vbl_count++;
            if ((s->btimer_ctrl & 0x04) && s->vb_count != 0) {
                s->vb_count--;
                if (s->vb_count == 0) {
                    if (s->btimer_ctrl & 0x08) s->vb_count = s->vb_period;
                    irq_assert(s, WSC_IRQ_VBLTMR);
                }
            }
        }
        if (s->frame_line == s->line_compare) irq_assert(s, WSC_IRQ_LCMP);
        /* One-shot expiry leaves the period intact and stops at counter zero. */
        if ((s->btimer_ctrl & 0x01) && s->hb_count != 0) {
            s->hb_count--;
            if (s->hb_count == 0) {
                if (s->btimer_ctrl & 0x02) s->hb_count = s->hb_period;
                irq_assert(s, WSC_IRQ_HBLTMR);
            }
        }
    }
}

extern "C" uint8_t wsc_sys_io_read(WscSys *s, uint8_t port) {
    switch (port) {
    case 0x03:  return s->line_compare;
    case 0xA2:  return s->btimer_ctrl;
    case 0xA4:  return (uint8_t)(s->hb_period & 0xFF);
    case 0xA5:  return (uint8_t)(s->hb_period >> 8);
    case 0xA6:  return (uint8_t)(s->vb_period & 0xFF);
    case 0xA7:  return (uint8_t)(s->vb_period >> 8);
    case 0xA8:  return (uint8_t)(s->hb_count & 0xFF);
    case 0xA9:  return (uint8_t)(s->hb_count >> 8);
    case 0xAA:  return (uint8_t)(s->vb_count & 0xFF);
    case 0xAB:  return (uint8_t)(s->vb_count >> 8);
    case 0xB0:  return s->ivec_base;
    case 0xB2:  return s->ienable;
    case 0xB6: {                                   /* highest-priority pending bit */
        for (int i = 0; i < 8; i++)
            if ((s->ienable & s->istatus) & (1u << i)) return 1u << i;
        return 0;
    }
    case 0xB4:  return s->istatus;                 /* raw status (TBC against hw) */
    case 0xB5:  return (uint8_t)((s->button_which << 4) | (s->button_latch & 0xF));
    default:    return 0x00;
    }
}

extern "C" void wsc_sys_io_write(WscSys *s, uint8_t port, uint8_t val) {
    if (getenv("WSC_TIMERDBG") && (port == 0xA2 || (port >= 0xA4 && port <= 0xAB)))
        std::fprintf(stderr, "[timer] f? port=%02x val=%02x hb=%04x/%04x vb=%04x/%04x ctrl=%02x\\n",
                     port, val, s->hb_count, s->hb_period, s->vb_count, s->vb_period, s->btimer_ctrl);
    switch (port) {
    case 0x03:  s->line_compare = val; break;
    case 0xA2:  s->btimer_ctrl = val; break;   /* enable/mode bits, gated per line */
    case 0xA4:  s->hb_period = (s->hb_period & 0xFF00) | val; break;
    case 0xA5:  s->hb_period = (s->hb_period & 0x00FF) | (val << 8);
                s->hb_count = s->hb_period; break;
    case 0xA6:  s->vb_period = (s->vb_period & 0xFF00) | val; break;
    case 0xA7:  s->vb_period = (s->vb_period & 0x00FF) | (val << 8);
                s->vb_count = s->vb_period; break;
    case 0xA8:  s->hb_count = (s->hb_count & 0xFF00) | val; break;
    case 0xA9:  s->hb_count = (s->hb_count & 0x00FF) | (val << 8); break;
    case 0xAA:  s->vb_count = (s->vb_count & 0xFF00) | val; break;
    case 0xAB:  s->vb_count = (s->vb_count & 0x00FF) | (val << 8); break;
    case 0xB0:  s->ivec_base = val; break;
    case 0xB2:
        s->ienable = val; s->istatus &= val;
        if (getenv("WSC_B2DBG"))
            std::fprintf(stderr, "[b2] val=%02x\n", val);
        break;
    case 0xB6:
        s->istatus &= ~val; break;         /* write-1-to-clear; ack bits 5/7 */
    case 0xB7:  s->istatus &= ~val; break; /* secondary ack (TBC) */
    case 0xB5: {                                   /* keypad group select + latch */
        s->button_which = val >> 4;
        uint8_t latch = 0;
        const uint16_t k = s->mem->keys;
        if (s->button_which & 0x4) latch |= (uint8_t)(((k >> 8) << 1) & 0xF); /* START,B,A */
        if (s->button_which & 0x2) latch |= (uint8_t)(k & 0xF);               /* X group */
        if (s->button_which & 0x1) latch |= (uint8_t)((k >> 4) & 0xF);        /* Y group */
        s->button_latch = latch;
        break;
    }
    default: break;
    }
}

extern "C" uint8_t wsc_sys_keypad_scan(WscSys *s) {
    return (uint8_t)(s->mem->keys & 0xFF);
}

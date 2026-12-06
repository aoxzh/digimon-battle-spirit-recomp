/*
 * wsc_io.cpp — V30 IN/OUT port dispatch + parallel DMA.
 * Authoritative map (Mednafen src/wswan/memory.cpp ReadPort/WritePort):
 *   0x00-0x3F, 0x60, 0xA0(read 0x87)   -> video
 *   0x03                              -> sys (line compare; intercepted)
 *   0x40-0x48                         -> parallel DMA (b7 start, b6 descending)
 *   0x4A-0x52, 0x6A/0x6B, 0x80-0x95   -> apu (sound DMA + synth + HyperVoice)
 *   0xA0(write b0 BIOS-window), 0xA1  -> system ctrl
 *   0xA2-0xAF, 0xB0-0xB7              -> sys (timers, IRQ, keypad 0xB5)
 *   0xB1/0xB3                         -> serial (stub 0)
 *   0xBA-0xBE, 0xC4-0xC8              -> EEPROM (stub, warn once)
 *   0xC0-0xC3                         -> cart banking (0xC0 readback |0x20)
 *   0xCA/0xCB                         -> RTC (stub)
 *   >=0xC8 (unhandled)                -> 0xD0 | language(0=JP)
 */
#include "wsc_modules.h"
#include <cstdio>

static struct {
    uint32_t src;      /* 20-bit physical source */
    uint16_t dst;      /* RAM (bank0) destination */
    uint16_t len;
    uint8_t  ctrl;     /* b7 start, b6 descending */
} g_pdma;

static bool g_eeprom_warned = false;

/* Console internal EEPROM (1KB) — register model per Mednafen eeprom.cpp:
 * 0xBC/0xBD = word address lo/hi, data at (addr<<1), 0xBE = command
 * (status read forces bits 0x20->bit1, 0x10->bit0). Boot content zeros. */
static uint8_t  g_ieeprom[0x400];
static uint16_t g_iee_addr = 0;
static uint8_t  g_iee_cmd  = 0;

/* MAME's reference internal_eeprom.wsc (BAD_DUMP) is an empty console whose
 * only content is the owner name "WONDERSWANCOLOR" at offset 0 — seeding our
 * EEPROM identically keeps RAM-state diffs against the reference meaningful. */
static struct IeeSeed { IeeSeed() {
    const char *name = "WONDERSWANCOLOR";
    for (int i = 0; name[i]; i++) g_ieeprom[i] = (uint8_t)name[i];
} } g_iee_seed;


/* ---- RTC (0xCA/0xCB) — Mednafen rtc.cpp protocol ----
 * 0xCA write: command (0x15 = read time, 0x14 = program time)
 * 0xCA read : command | 0x80
 * 0xCB read : 0x80 | BCD byte (year,mon,mday,wday,hour,min,sec)
 * Seeded from host local time, ticks 1 Hz. */
#include <ctime>
static uint8_t  g_rtc_bcd[7];        /* year,mon,mday,wday,hour,min,sec */
static uint8_t  g_rtc_cmd = 0, g_rtc_buf[7], g_rtc_idx = 0, g_rtc_cnt = 0;
static uint32_t g_rtc_subsec = 0;    /* 0..WSC_CPU_HZ-1 within the second */
static bool     g_rtc_inited = false;

static uint8_t rtc_bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

static void rtc_init(void) {
    std::time_t t = std::time(nullptr);
    std::tm lt = *std::localtime(&t);
    g_rtc_bcd[0] = rtc_bcd(lt.tm_year % 100);
    g_rtc_bcd[1] = rtc_bcd(lt.tm_mon + 1);
    g_rtc_bcd[2] = rtc_bcd(lt.tm_mday);
    g_rtc_bcd[3] = rtc_bcd(lt.tm_wday);
    g_rtc_bcd[4] = rtc_bcd(lt.tm_hour);
    g_rtc_bcd[5] = rtc_bcd(lt.tm_min);
    g_rtc_bcd[6] = rtc_bcd(lt.tm_sec);
    g_rtc_inited = true;
}

static bool rtc_bcd_inc(uint8_t &v, uint8_t thresh, uint8_t reset_val = 0) {
    v = (uint8_t)(((v + 1) & 0x0F) | (v & 0xF0));
    if ((v & 0x0F) >= 0x0A) v &= 0xF0;
    if (v >= thresh) { v = reset_val; return true; }
    return false;
}

static void rtc_tick_second(void) {
    if (rtc_bcd_inc(g_rtc_bcd[6], 0x60)) {
        if (rtc_bcd_inc(g_rtc_bcd[5], 0x60)) {
            if (rtc_bcd_inc(g_rtc_bcd[4], 0x24)) {
                uint8_t mt = 0x32;
                if (g_rtc_bcd[1] == 0x01) {
                    mt = 0x29;
                    if (((g_rtc_bcd[0] & 0x0F) % 4) == ((g_rtc_bcd[0] & 0x10) ? 2 : 0)) mt = 0x30;
                } else if (g_rtc_bcd[1] == 0x03 || g_rtc_bcd[1] == 0x05 ||
                           g_rtc_bcd[1] == 0x08 || g_rtc_bcd[1] == 0x10) mt = 0x31;
                rtc_bcd_inc(g_rtc_bcd[3], 0x07);
                if (rtc_bcd_inc(g_rtc_bcd[2], mt, 0x01)) {
                    if (rtc_bcd_inc(g_rtc_bcd[1], 0x12)) rtc_bcd_inc(g_rtc_bcd[0], 0xA0);
                }
            }
        }
    }
}

static void rtc_advance(uint32_t cycles) {
    if (!g_rtc_inited) rtc_init();
    g_rtc_subsec += cycles;
    while (g_rtc_subsec >= 3072000u) {
        g_rtc_subsec -= 3072000u;
        rtc_tick_second();
    }
}

static uint8_t rtc_read(uint8_t port) {
    if (!g_rtc_inited) rtc_init();
    if (port == 0xCA) return (uint8_t)(g_rtc_cmd | 0x80);
    uint8_t ret = 0x80;
    if (g_rtc_cmd == 0x15 && g_rtc_idx < g_rtc_cnt)
        ret = g_rtc_buf[g_rtc_idx++];
    return ret;
}

extern "C" void wsc_io_rtc_tick(uint32_t cycles) { rtc_advance(cycles); }

static void rtc_write(uint8_t port, uint8_t val) {
    if (!g_rtc_inited) rtc_init();
    if (port == 0xCA) {
        g_rtc_cmd = val & 0x1F;
        if (g_rtc_cmd == 0x15) {
            for (int i = 0; i < 7; i++) g_rtc_buf[i] = g_rtc_bcd[i];
            g_rtc_idx = 0; g_rtc_cnt = 7;
        } else if (g_rtc_cmd == 0x14) {
            g_rtc_idx = 0; g_rtc_cnt = 7;
        }
    } else if (port == 0xCB && g_rtc_cmd == 0x14 && g_rtc_idx < g_rtc_cnt) {
        g_rtc_buf[g_rtc_idx++] = val;   /* programming time: ignore (keep host clock) */
    }
}

extern "C" uint8_t wsc_io_read(WscMem *m, uint8_t port) {
    if (port <= 0x3F || port == 0x60) {
        if (port == 0x03) return m->sys ? wsc_sys_io_read(m->sys, 0x03) : 0;
        return m->video ? wsc_video_io_read(m->video, port) : 0;
    }
    if (port >= 0x4A && port <= 0x52) return m->apu ? wsc_apu_io_read(m->apu, port) : 0;
    if (port == 0x6A || port == 0x6B || (port >= 0x80 && port <= 0x95))
        return m->apu ? wsc_apu_io_read(m->apu, port) : 0;
    if (port == 0xA0) return m->video ? wsc_video_io_read(m->video, 0xA0) : 0x87;
    if ((port >= 0xA2 && port <= 0xAF) || (port >= 0xB0 && port <= 0xB7))
        return m->sys ? wsc_sys_io_read(m->sys, port) : 0;

    switch (port) {
    case 0x40: return (uint8_t)(g_pdma.src);
    case 0x41: return (uint8_t)(g_pdma.src >> 8);
    case 0x42: return (uint8_t)(g_pdma.src >> 16) & 0x0F;
    case 0x44: return (uint8_t)(g_pdma.dst);
    case 0x45: return (uint8_t)(g_pdma.dst >> 8);
    case 0x46: return (uint8_t)(g_pdma.len);
    case 0x47: return (uint8_t)(g_pdma.len >> 8);
    case 0x48: return g_pdma.ctrl & 0x7F;
    case 0xC0: return m->bank[0] | 0x20;
    case 0xC1: return m->bank[1];
    case 0xC2: return m->bank[2];
    case 0xC3: return m->bank[3];
    default: break;
    }
    /* internal EEPROM register model (0xBA-0xBE) */
    switch (port) {
    case 0xBA: return g_ieeprom[(g_iee_addr << 1) & 0x3FF];
    case 0xBB: return g_ieeprom[((g_iee_addr << 1) | 1) & 0x3FF];
    case 0xBC: return (uint8_t)(g_iee_addr & 0xFF);
    case 0xBD: return (uint8_t)(g_iee_addr >> 8);
    case 0xBE:
        if (g_iee_cmd & 0x20) return (uint8_t)(g_iee_cmd | 2);
        if (g_iee_cmd & 0x10) return (uint8_t)(g_iee_cmd | 1);
        return (uint8_t)(g_iee_cmd | 3);
    default: break;
    }
    if (port == 0xCA || port == 0xCB) return rtc_read(port);
    if (port >= 0xC8) return 0xD0;    /* system type: WSC, language JP */
    return 0x00;                       /* serial stub */
}

extern "C" void wsc_io_write(WscMem *m, uint8_t port, uint8_t val) {
    if (port == 0xCA || port == 0xCB) { rtc_write(port, val); return; }
    if (port <= 0x3F || port == 0x60) {
        if (port == 0x03) { if (m->sys) wsc_sys_io_write(m->sys, 0x03, val); return; }
        if (m->video) wsc_video_io_write(m->video, port, val);
        return;
    }
    if (port >= 0x4A && port <= 0x52) { if (m->apu) wsc_apu_io_write(m->apu, port, val); return; }
    if (port == 0x6A || port == 0x6B || (port >= 0x80 && port <= 0x95)) {
        if (m->apu) wsc_apu_io_write(m->apu, port, val);
        return;
    }
    /* port 0xA0: read = hardware ID (0x87 WSC). Writes: BIOS boot uses
     * bit2/3 (0x04/0x08) early while the boot-rom window stays live; the
     * launch trampoline writes 0x88 (in 0xA0=0x87; inc al) — bit7 set is
     * the only encoding that coincides with handing the top 64K window
     * back to the cartridge, so decode the window switch from bit7. */
    if (port == 0xA0) { m->bios_window_cart = (val & 0x80) != 0; return; }
    if (port == 0xA1) return;                        /* waitstates: ignore */
    if ((port >= 0xA2 && port <= 0xAF) || (port >= 0xB0 && port <= 0xB7)) {
        if (m->sys) wsc_sys_io_write(m->sys, port, val);
        return;
    }

    /* internal EEPROM register model (0xBA-0xBE) */
    if (port >= 0xBA && port <= 0xBE) {
        switch (port) {
        case 0xBA: g_ieeprom[(g_iee_addr << 1) & 0x3FF] = val; break;
        case 0xBB: g_ieeprom[((g_iee_addr << 1) | 1) & 0x3FF] = val; break;
        case 0xBC: g_iee_addr = (uint16_t)((g_iee_addr & 0xFF00) | val); break;
        case 0xBD: g_iee_addr = (uint16_t)((g_iee_addr & 0x00FF) | (val << 8)); break;
        case 0xBE: g_iee_cmd = val; break;
        }
        return;
    }

    switch (port) {
    case 0x40: g_pdma.src = (g_pdma.src & 0xFFFF00) | (val & ~1u); break;
    case 0x41: g_pdma.src = (g_pdma.src & 0xFF00FF) | (val << 8);  break;
    case 0x42: g_pdma.src = (g_pdma.src & 0x00FFFF) | ((val & 0x0F) << 16); break;
    case 0x44: g_pdma.dst = (uint16_t)((g_pdma.dst & 0xFF00) | val); break;
    case 0x45: g_pdma.dst = (uint16_t)((g_pdma.dst & 0x00FF) | (val << 8)); break;
    case 0x46: g_pdma.len = (uint16_t)((g_pdma.len & 0xFF00) | (val & ~1u)); break;
    case 0x47: g_pdma.len = (uint16_t)((g_pdma.len & 0x00FF) | (val << 8)); break;
    case 0x48: {
        g_pdma.ctrl = (uint8_t)(val & 0xC0);         /* keep b7/b6 only */
        if (val & 0x80) {                            /* immediate copy */
            /* Mednafen ws_CheckDMA: word-wise copy, DMALength -= 2 until 0.
             * Games poll 0x46/0x47 for length==0 to detect completion — the
             * length must end at zero or `in ax,0x46; or ax,ax; jne` spins
             * forever (observed at 4fff:0cfa, task progress stuck at 0x23). */
            const bool down = val & 0x40;
            uint32_t src = g_pdma.src & 0xFFFFEu;
            uint32_t dst = g_pdma.dst;
            while (g_pdma.len) {
                wsc_phys_w8(m, (uint16_t)dst, wsc_phys_r8(m, src));
                wsc_phys_w8(m, (uint16_t)(dst + 1), wsc_phys_r8(m, src + 1));
                if (down) { src = (src - 2) & 0xFFFFEu; dst = (dst - 2) & 0xFFFFu; }
                else     { src = (src + 2) & 0xFFFFEu; dst = (dst + 2) & 0xFFFFu; }
                g_pdma.len -= 2;
            }
            g_pdma.ctrl &= ~0x80;                    /* done */
        }
        break;
    }
    case 0xC0: m->bank[0] = val & 0x0F; break;
    case 0xC1: m->bank[1] = val;      break;
    case 0xC2: m->bank[2] = val;      break;
    case 0xC3: m->bank[3] = val;      break;
    default: break;
    }
}

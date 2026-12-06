/*
 * wsc_ppu.cpp — WonderSwan Color PPU: two 8x8 tile layers + 128 sprites,
 * WSC palette RAM at RAM[0xFE00..0xFFFF] (16 palettes x 16 colors, 12-bit BGR).
 * Spec: Mednafen src/wswan/gfx.cpp + tcache.cpp (mode = VideoMode(0x60)>>5):
 *   mode 7  (0xE0): 4bpp packed tiles (nibbles), 32B, bank0 0x4000 bank1 0x8000
 *   mode 6  (0xC0): 4bpp layered tiles (4 planes), 32B, bank0 0x4000 bank1 0x8000
 *   other   : 2bpp tiles, 16B, bank0 0x2000 bank1 0x4000
 *   color palettes when mode&2 (2,3,6,7); 2bpp "opaque color0" when palette&4.
 *   mode 0 (0x00): true mono — 16-shade gray ramp, wsMonoPal-style.
 * Map entry: tile b0-8, palette b9-12, b13 bank, b14/b15 = V/H flip.
 * FG layer marks pixels with 0x10; sprites draw over BG unless FG-marked
 * (unless sprite attr 0x20). Sprite tiles always from bank0.
 */
#include "wsc_modules.h"
#include <cstring>
#include <cstdio>

struct WscVideo {
    WscMem *mem;
    WscSys *sys;
    uint8_t regs[0x40];
    uint8_t vmode;               /* I/O 0x60 raw */
    int     line;                /* current scanline, exposed on 0x02 */
};

extern "C" WscVideo *wsc_video_create(WscMem *mem, WscSys *sys) {
    WscVideo *v = new WscVideo();
    std::memset(v, 0, sizeof *v);
    v->mem = mem; v->sys = sys;
    v->regs[0x16] = 158;         /* LCDVtotal reset */
    return v;
}
extern "C" void wsc_video_destroy(WscVideo *v) { delete v; }

extern "C" uint8_t wsc_video_io_read(WscVideo *v, uint8_t port) {
    if (port == 0x02) return (uint8_t)v->line;
    if (port == 0xA0) return 0x87;                 /* WSC version ID */
    if (port < 0x40)  return v->regs[port];
    if (port == 0x60) return v->vmode;
    return 0;
}
extern "C" void wsc_video_set_line(WscVideo *v, int line) { v->line = line; }
extern "C" void wsc_video_io_write(WscVideo *v, uint8_t port, uint8_t val) {
    if (port < 0x40 && port != 0x02) { v->regs[port] = val; return; }
    if (port == 0x60) v->vmode = val;
}

static inline uint16_t pal565(const WscMem *m, int pal, int idx) {
    const unsigned a = WSC_PALETTE_OFFSET + (unsigned)((pal & 15) * 16 + (idx & 15)) * 2;
    /* Palette word is 0x0RGB (Mednafen gfx.cpp: r=(raw>>8)&0xF, g=(raw>>4)&0xF,
     * b=raw&0xF). The old BGR read also pulled B from undefined bits 15-12,
     * which garbled every color. 4->8 bit expansion is *17; G needs 6 bits
     * for RGB565. */
    const unsigned raw = m->ram[a] | ((unsigned)m->ram[a + 1] << 8);
    const int R = (raw >> 8) & 0xF, G = (raw >> 4) & 0xF, B = raw & 0xF;
    return (uint16_t)(((R * 17) >> 3) << 11 | ((G * 17) >> 2) << 5 | ((B * 17) >> 3));
}

/* Fetch one 8-pixel tile row following Mednafen tcache.cpp. */
static void get_tile_row(const uint8_t *ram, int mode, int number, int row,
                         int flipv, int fliph, int bank, uint8_t out[8]) {
    if (flipv) row = 7 - row;
    number &= 0x1FF;
    if (mode == 7 || mode == 6) {
        const uint32_t base = (mode == 7 || mode == 6)
            ? (bank ? 0x8000u : 0x4000u) : 0;
        const uint32_t a = base + ((uint32_t)number << 5) + (uint32_t)row * 4u;
        const uint8_t b0 = ram[a & 0xFFFF], b1 = ram[(a + 1) & 0xFFFF],
                      b2 = ram[(a + 2) & 0xFFFF], b3 = ram[(a + 3) & 0xFFFF];
        if (mode == 7) {                        /* packed nibbles */
            const int n[8] = { b0 >> 4, b0 & 15, b1 >> 4, b1 & 15,
                               b2 >> 4, b2 & 15, b3 >> 4, b3 & 15 };
            for (int x = 0; x < 8; x++) out[x] = (uint8_t)n[fliph ? 7 - x : x];
        } else {                                /* layered planes, MSB first */
            for (int x = 0; x < 8; x++) {
                const int s = fliph ? x : 7 - x;
                out[x] = (uint8_t)(((b0 >> s) & 1) | (((b1 >> s) & 1) << 1) |
                                   (((b2 >> s) & 1) << 2) | (((b3 >> s) & 1) << 3));
            }
        }
    } else {                                    /* 2bpp, 2 planes */
        const uint32_t a = (bank ? 0x4000u : 0x2000u) + ((uint32_t)number << 4) + (uint32_t)row * 2u;
        const uint8_t b0 = ram[a & 0xFFFF], b1 = ram[(a + 1) & 0xFFFF];
        for (int x = 0; x < 8; x++) {
            const int s = fliph ? x : 7 - x;
            out[x] = (uint8_t)(((b0 >> s) & 1) | (((b1 >> s) & 1) << 1));
        }
    }
}

extern "C" void wsc_video_render_line(WscVideo *v, int line, uint16_t *out224) {
    WscMem  *m = v->mem;
    const uint8_t *r = v->regs;
    const uint8_t *ram = m->ram;
    const uint8_t disp = r[0x00];
    const int  mode = v->vmode >> 5;
    const bool color = (mode & 2) != 0;

    /* b_bg: pixel nibble + 0x10 FG marker; b_bg_pal: palette per pixel */
    uint8_t b_bg[224 + 16], b_pal[224 + 16];
    const uint8_t backdrop = r[0x01] & 0x0F, backdrop_pal = (r[0x01] >> 4) & 0xF;
    for (int x = 0; x < 224 + 16; x++) { b_bg[x] = backdrop; b_pal[x] = backdrop_pal; }

    const int winX0 = r[0x08], winY0 = r[0x09], winX1 = r[0x0A], winY1 = r[0x0B];
    const int swX0  = r[0x0C], swY0  = r[0x0D], swX1  = r[0x0E], swY1  = r[0x0F];
    const uint8_t wintype = disp & 0x30;

    uint8_t row[8];

    /* ---- BG + FG tile layers (Mednafen order: BG, then FG with |0x10) ---- */
    for (int layer = 0; layer < 2; layer++) {
        const bool fg = layer == 1;
        if (!(disp & (fg ? 0x02 : 0x01))) continue;
        const uint32_t map_base = (uint32_t)(((fg ? (r[0x07] >> 4) : (r[0x07])) & 0xF) << 11);
        const int sx = r[fg ? 0x12 : 0x10], sy = r[fg ? 0x13 : 0x11];
        const int py = (line + sy) & 0xFF;
        const uint32_t map_a = (map_base + (uint32_t)((py & 0xF8) << 3)) & 0xFFFF;
        int startindex = sx >> 3, adrbuf = 7 - (sx & 7);
        for (int t = 0; t < 29; t++) {
            const uint32_t e = (map_a + ((uint32_t)startindex << 1)) & 0x1FFFF;
            const uint8_t b1 = ram[e & 0xFFFF], b2 = ram[(e + 1) & 0xFFFF];
            const int palette = (b2 >> 1) & 15;
            const uint32_t b2w = ((uint32_t)b2 << 8) | b1;
            get_tile_row(ram, mode, (int)(b2w & 0x1FF), py & 7,
                         (b2w & 0x4000) != 0, (b2w & 0x8000) != 0, (b2w & 0x2000) != 0, row);
            for (int x = 0; x < 8; x++) {
                const int px = adrbuf + x;
                if (px < 0 || px >= 224) continue;
                if (fg && wintype) {
                    const bool inside = px >= winX0 && px <= winX1 && line >= winY0 && line <= winY1;
                    if (wintype == 0x20 && !inside) continue;   /* FG inside window only */
                    if (wintype == 0x30 &&  inside) continue;   /* FG outside window only */
                }
                const bool opaque0 = color ? true : !(palette & 4);
                if (row[x] || opaque0) {
                    b_bg[px] = (uint8_t)(row[x] | (fg ? 0x10 : 0));
                    b_pal[px] = (uint8_t)palette;
                }
            }
            adrbuf += 8;
            startindex = (startindex + 1) & 31;
        }
    }

    /* ---- sprites (bank0 tiles, palette 8+n, over BG unless FG-marked) ---- */
    if (disp & 0x04) {
        const int count = r[0x06] & 0x7F;
        const uint32_t base = ((uint32_t)(r[0x04] & 0x3F) << 9) & 0xFFFF;
        const uint8_t start = r[0x05] & 0x3F;
        for (int i = 0; i < count; i++) {
            const uint32_t e = (base + (uint32_t)((start + i) & 0x3F) * 4u) & 0xFFFF;
            const uint8_t ts = ram[e], as = ram[e + 1], yy = ram[e + 2], xx = ram[e + 3];
            const int ys = (yy > 150) ? (int)(int8_t)yy : yy;
            const int ty = line - ys;
            if (ty < 0 || ty >= 8) continue;
            int xs = (xx >= 249) ? xx - 256 : xx;
            if (xs < -8 || xs >= 224) continue;
            const int palette = 8 + ((as >> 1) & 7);
            const int tile = ts | ((as & 1) << 8);
            get_tile_row(ram, mode, tile, ty, as & 0x40, as & 0x80, 0, row);
            const bool opaque0 = color ? true : !(((as >> 1) & 7) & 4);
            for (int x = 0; x < 8; x++) {
                const int px = xs + x;
                if (px < 0 || px >= 224) continue;
                if (!row[x] && !opaque0) continue;
                if (!(as & 0x20) && (b_bg[px] & 0x10)) continue;   /* under FG */
                if (disp & 0x08) {                                 /* sprite window */
                    const bool inside = px >= swX0 && px <= swX1 && line >= swY0 && line <= swY1;
                    if (((as & 0x10) != 0) != inside) continue;
                }
                b_bg[px] = (uint8_t)(row[x] | (b_bg[px] & 0x10));
                b_pal[px] = (uint8_t)palette;
            }
        }
    }

    if (mode == 0) {                       /* true mono: 16-shade gray ramp */
        for (int x = 0; x < WSC_SCREEN_W; x++) {
            const int g = b_bg[x] & 0xF;
            const uint16_t c = (uint16_t)((g << 1) | (g >> 3));
            out224[x] = (uint16_t)((c << 11) | (c << 5) | c);
        }
    } else {
        for (int x = 0; x < WSC_SCREEN_W; x++)
            out224[x] = pal565(m, b_pal[x], b_bg[x] & 0xF);
    }
}

extern "C" void wsc_video_frame(WscVideo *v, uint16_t *fb) {
    const int lines = 1 + (v->regs[0x16] > 144 ? v->regs[0x16] : 144);
    for (int line = 0; line < lines; line++) {
        if (line < WSC_SCREEN_H)
            wsc_video_render_line(v, line, fb + (size_t)line * WSC_SCREEN_W);
    }
    v->line = lines - 1;    /* line events (LCMP/VBL) driven by sys advance */
}

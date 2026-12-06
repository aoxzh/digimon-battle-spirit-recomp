/*
 * wsc_apu.cpp — WonderSwan audio: 2 wavetable channels (+ch1 D/A voice),
 * ch2 sweep, ch3 noise, HyperVoice, sound DMA (0x4A-0x52), 48kHz mix.
 * Spec: Mednafen src/wswan/sound.cpp + memory.cpp sound-DMA ports:
 *   0x4A/4B/4C SoundDMA source (20-bit), 0x4E/4F/50 length,
 *   0x52 control: b7 enable, b6 decrement source, b3 loop,
 *                 b4 feed target (1=port 0x95 HyperVoice, 0=port 0x89),
 *                 b1-0 rate: div {6,4,2,1} of 24kHz -> 4/6/12/24 kHz.
 * Tone regs: 0x80-0x87 periods (11-bit), 0x88-0x8B vol (L<<4|R),
 *   0x8C/8D sweep, 0x8E noise ctrl, 0x8F SampleRAMPos, 0x90 enable
 *   (b0-3 ch, b5 ch1 voice mode, b6 ch2 sweep mode), 0x91 master,
 *   0x92/93 noise seed, 0x94 voice vol, 0x95 voice/HV data, 0x6A/6B HV.
 */
#include "wsc_modules.h"
#include <cstring>

struct WscApu {
    WscMem  *mem;
    uint16_t period[4];
    uint8_t  vol[4];
    uint8_t  sweep_value, sweep_step, noise_ctrl, sample_ram_pos;
    uint8_t  enable, output_ctrl, voice_vol, data_95;
    uint8_t  hv_ctrl, hv_chan;
    uint16_t nreg;
    uint32_t acc[4];
    uint8_t  sample_pos[4];
    uint32_t sweep_acc;
    /* sound DMA */
    uint32_t dma_src, dma_src_saved, dma_len, dma_len_saved;
    uint8_t  dma_ctrl;
    uint32_t dma_clocks;
};

extern "C" WscApu *wsc_apu_create(WscMem *mem) {
    WscApu *a = new WscApu(); std::memset(a, 0, sizeof *a); a->mem = mem; return a;
}
extern "C" void wsc_apu_destroy(WscApu *a) { delete a; }

static const uint8_t kNoiseTap[8] = {14, 10, 13, 4, 8, 6, 9, 11};

static inline int wav_step(WscApu *a, int ch) {
    const unsigned pos = a->sample_pos[ch];
    const uint32_t base = ((uint32_t)a->sample_ram_pos << 6) + (pos >> 1) + ((uint32_t)ch << 4);
    const uint8_t  b    = a->mem->ram[base & 0xFFFF];
    return (pos & 1) ? (b >> 4) : (b & 0x0F);
}

static void dma_feed(WscApu *a, uint32_t cycles) {
    if (!(a->dma_ctrl & 0x80)) return;
    static const uint32_t div[4] = {6, 4, 2, 1};
    const uint32_t per = (WSC_CPU_HZ / 24000u) * div[a->dma_ctrl & 3];  /* clocks/sample */
    a->dma_clocks += cycles;
    while (a->dma_clocks >= per) {
        a->dma_clocks -= per;
        if (a->dma_len == 0) {
            if (a->dma_ctrl & 0x08) {                 /* loop: reload */
                a->dma_src = a->dma_src_saved;
                a->dma_len = a->dma_len_saved;
            } else {
                a->dma_ctrl &= ~0x80;
                break;
            }
        }
        const uint8_t s = wsc_phys_r8(a->mem, a->dma_src & 0xFFFFFu);
        if (a->dma_ctrl & 0x40) a->dma_src--; else a->dma_src++;
        a->dma_src &= 0xFFFFFu;
        a->dma_len--;
        if (a->dma_ctrl & 0x10) a->data_95 = s;       /* -> HyperVoice */
        else                    a->vol[1]  = s;       /* -> 0x89 D/A voice quirk */
    }
}

extern "C" void wsc_apu_dma_tick(WscApu *a, uint32_t cycles_delta) { dma_feed(a, cycles_delta); }

extern "C" void wsc_apu_mix(WscApu *a, int16_t *out, size_t frames) {
    const uint32_t cps = WSC_CPU_HZ / WSC_AUDIO_RATE;   /* 64 clocks/output sample */
    for (size_t f = 0; f < frames; f++) {
        int l = 0, r = 0;
        for (int ch = 0; ch < 4; ch++) {
            if (!(a->enable & (1u << ch))) continue;
            if (ch == 1 && (a->enable & 0x20)) continue;     /* handled as voice below */
            a->acc[ch] += cps;
            const uint32_t step = (2048u - (a->period[ch] & 0x7FF)) + 1u;
            while (a->acc[ch] >= step) {
                a->acc[ch] -= step;
                a->sample_pos[ch] = (a->sample_pos[ch] + 1) & 0x1F;
            }
            int s;
            if (ch == 3 && (a->noise_ctrl & 0x10)) {
                const uint8_t tap = kNoiseTap[a->noise_ctrl & 7];
                for (uint32_t i = 0; i < 8; i++)
                    a->nreg = ((a->nreg << 1) |
                               ((1 ^ (a->nreg >> 7) ^ (a->nreg >> tap)) & 1)) & 0x7FFF;
                s = (a->nreg & 1) ? 15 : 0;
            } else {
                s = wav_step(a, ch);
            }
            const int vl = (a->vol[ch] >> 4) & 0xF, vr = a->vol[ch] & 0xF;
            l += s * vl; r += s * vr;
        }
        /* ch1 D/A voice (0x90 b5): sample from 0x95/0x89 path, volume via 0x94 */
        if ((a->enable & 0x20) && (a->enable & 0x02)) {
            const int v = a->voice_vol;
            const int s = ((int)a->data_95 - 128) * 15 / 128;
            const int gl = ((v & 0x10) ? 15 : 0) + ((v & 0x08) ? 7 : 0);
            const int gr = ((v & 0x01) ? 15 : 0) + ((v & 0x02) ? 7 : 0);
            l += s * gl; r += s * gr;
        }
        if (a->hv_ctrl & 0x80) {                            /* HyperVoice */
            int s = (int8_t)a->data_95;
            s >>= 8 - (a->hv_ctrl & 3);
            s >>= 5;                                        /* -> 11-bit signed */
            if (a->hv_chan & 0x40) l += s * 2;
            if (a->hv_chan & 0x20) r += s * 2;
        }
        const int master = a->output_ctrl & 0xF;
        l = l * master / (15 * 4); r = r * master / (15 * 4);
        if (l >  32767) l =  32767; if (l < -32768) l = -32768;
        if (r >  32767) r =  32767; if (r < -32768) r = -32768;
        out[f * 2 + 0] = (int16_t)l;
        out[f * 2 + 1] = (int16_t)r;
        if ((a->enable & 0x40) && a->sweep_value) {         /* sweep: 8192 clocks */
            a->sweep_acc += cps;
            while (a->sweep_acc >= 8192) {
                a->sweep_acc -= 8192;
                a->period[2] = (a->period[2] + (int8_t)a->sweep_value) & 0x7FF;
            }
        }
    }
}

extern "C" uint8_t wsc_apu_io_read(WscApu *a, uint8_t port) {
    switch (port) {
    case 0x4A: return (uint8_t)(a->dma_src);
    case 0x4B: return (uint8_t)(a->dma_src >> 8);
    case 0x4C: return (uint8_t)(a->dma_src >> 16) & 0x0F;
    case 0x4E: return (uint8_t)(a->dma_len);
    case 0x4F: return (uint8_t)(a->dma_len >> 8);
    case 0x50: return (uint8_t)(a->dma_len >> 16) & 0x0F;
    case 0x52: return a->dma_ctrl;
    case 0x80: case 0x82: case 0x84: case 0x86:
        return (uint8_t)(a->period[(port - 0x80) >> 1] & 0xFF);
    case 0x81: case 0x83: case 0x85: case 0x87:
        return (uint8_t)((a->period[(port - 0x81) >> 1] >> 8) & 0x07);
    case 0x88: case 0x89: case 0x8A: case 0x8B: return a->vol[port - 0x88];
    case 0x8C: return a->sweep_value;  case 0x8D: return a->sweep_step;
    case 0x8E: return a->noise_ctrl;   case 0x8F: return a->sample_ram_pos;
    case 0x90: return a->enable;       case 0x91: return a->output_ctrl | 0x80;
    case 0x94: return a->voice_vol;    case 0x95: return a->data_95;
    case 0x6A: return a->hv_ctrl;      case 0x6B: return a->hv_chan;
    default:   return 0;
    }
}

extern "C" void wsc_apu_io_write(WscApu *a, uint8_t port, uint8_t val) {
    switch (port) {
    case 0x4A: a->dma_src = (a->dma_src & 0xFFFF00) | val;             a->dma_src_saved = a->dma_src; break;
    case 0x4B: a->dma_src = (a->dma_src & 0xFF00FF) | (val << 8);      a->dma_src_saved = a->dma_src; break;
    case 0x4C: a->dma_src = (a->dma_src & 0x00FFFF) | ((val & 0xF) << 16); a->dma_src_saved = a->dma_src; break;
    case 0x4E: a->dma_len = (a->dma_len & 0xFFFF00) | val;             a->dma_len_saved = a->dma_len; break;
    case 0x4F: a->dma_len = (a->dma_len & 0xFF00FF) | (val << 8);      a->dma_len_saved = a->dma_len; break;
    case 0x50: a->dma_len = (a->dma_len & 0x00FFFF) | ((val & 0xF) << 16);  a->dma_len_saved = a->dma_len; break;
    case 0x52: a->dma_ctrl = val & ~0x20; break;
    case 0x80: case 0x82: case 0x84: case 0x86: {
        const int ch = (port - 0x80) >> 1;
        a->period[ch] = (a->period[ch] & 0x0700) | val; break;
    }
    case 0x81: case 0x83: case 0x85: case 0x87: {
        const int ch = (port - 0x81) >> 1;
        a->period[ch] = (a->period[ch] & 0x00FF) | ((val & 0x07) << 8); break;
    }
    case 0x88: case 0x89: case 0x8A: case 0x8B: a->vol[port - 0x88] = val; break;
    case 0x8C: a->sweep_value = val; break;
    case 0x8D: a->sweep_step  = val; break;
    case 0x8E: a->noise_ctrl = val & 0x1F; if (val & 0x08) a->nreg = 0; break;
    case 0x8F: a->sample_ram_pos = val; break;
    case 0x90:
        for (int ch = 0; ch < 4; ch++)
            if ((val & (1u << ch)) && !(a->enable & (1u << ch))) {
                a->acc[ch] = 0; a->sample_pos[ch] = 0x1F;   /* enable resets phase */
            }
        a->enable = val; break;
    case 0x91: a->output_ctrl = val & 0xF; break;
    case 0x92: a->nreg = (a->nreg & 0xFF00) | val; break;
    case 0x93: a->nreg = (a->nreg & 0x00FF) | ((val & 0x7F) << 8); break;
    case 0x94: a->voice_vol = val & 0x1F; break;
    case 0x95: a->data_95 = val; break;
    case 0x6A: a->hv_ctrl = val; break;
    case 0x6B: a->hv_chan = val; break;
    default: break;
    }
}

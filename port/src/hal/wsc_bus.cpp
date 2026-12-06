/*
 * wsc_bus.cpp — 20-bit physical bus + cart banking.
 * Spec: Mednafen src/wswan/memory.cpp (bank nibble scheme, SRAM mirroring).
 */
#include "wsc_hw.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
extern "C" uint16_t wsc_rt_last_cs, wsc_rt_last_ip;   /* defined in recomp/wsc_rt.cpp */

extern "C" void wsc_mem_init(WscMem *m, const uint8_t *rom, uint32_t rom_size) {
    std::memset(m, 0, sizeof *m);
    m->rom           = (uint8_t *)rom;            /* borrowed */
    m->rom_size      = rom_size;
    m->rom_bank_mask = (rom_size >> 16) - 1u;     /* power-of-two bank mirroring */
}

extern "C" bool wsc_phys_rom_bank(const WscMem *m, uint32_t phys, uint32_t *bank_out) {
    const uint32_t slot = (phys >> 16) & 0xFu;
    if (slot < 2) return false;
    uint32_t bank;
    if (slot == 2)      bank = m->bank[2];
    else if (slot == 3) bank = m->bank[3];
    else                bank = ((m->bank[0] & 0xFu) << 4) | slot;
    if (bank_out) *bank_out = bank & m->rom_bank_mask;
    return true;
}

extern "C" uint8_t wsc_phys_r8(WscMem *m, uint32_t phys) {
    phys &= WSC_P_TOP;
    if (phys < WSC_P_SRAM)  return m->ram[phys];
    if (phys < WSC_P_ROM20) return m->sram[phys - WSC_P_SRAM];      /* bank1 window (single 64K image) */
    /* console boot ROM window (until port 0xA0 bit0 maps the cart there) */
    if (phys >= 0xF0000u && !m->bios_window_cart && m->bios_size)
        return m->bios[(phys & 0xFFFFu) & (m->bios_size - 1u)];
    uint32_t bank = 0;
    if (wsc_phys_rom_bank(m, phys, &bank))
        return m->rom[((uint64_t)bank << 16) | (phys & 0xFFFFu)];
    return 0xFF;
}

extern "C" uint16_t wsc_phys_r16(WscMem *m, uint32_t phys) {
    return (uint16_t)(wsc_phys_r8(m, phys) | ((uint16_t)wsc_phys_r8(m, phys + 1) << 8));
}

extern "C" void wsc_phys_w8(WscMem *m, uint32_t phys, uint8_t v) {
    phys &= WSC_P_TOP;
    {   /* WSC_WATCH=lo:hi — log writes into a physical range */
        static int lo = -2, hi = -2;
        if (lo == -2) {
            const char *e = getenv("WSC_WATCH");
            lo = hi = -1;
            if (e && sscanf(e, "%x:%x", (unsigned *)&lo, (unsigned *)&hi) == 2) {}
        }
        if (lo >= 0 && phys >= (uint32_t)lo && phys <= (uint32_t)hi)
            std::fprintf(stderr, "[watch] w %05x<=%02x @%04x:%04x\n", phys, v, wsc_rt_last_cs, wsc_rt_last_ip);
    }
    if (phys < WSC_P_SRAM)       m->ram[phys] = v;
    else if (phys < WSC_P_ROM20) m->sram[phys - WSC_P_SRAM] = v;
    /* ROM window writes ignored */
}

extern "C" void wsc_phys_w16(WscMem *m, uint32_t phys, uint16_t v) {
    wsc_phys_w8(m, phys, (uint8_t)(v & 0xFF));
    wsc_phys_w8(m, phys + 1, (uint8_t)(v >> 8));
}

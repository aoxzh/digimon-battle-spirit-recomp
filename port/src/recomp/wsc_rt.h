/*
 * wsc_rt.h — V30MZ recompilation runtime: CPU state + helpers used by
 * lift-generated C blocks (tools/lift.py). Pure native execution model:
 * every control transfer goes through wsc_exec(); no interpreter loop.
 *
 * Block id space: RAM/SRAM phys 0x0000_0000..0x0001_FFFF,
 *                 ROM 0x0100_0000 + rom_offset (bank windows canonicalized
 *                 at dispatch time via the live bank registers).
 */
#pragma once
#include <stdint.h>
#include "../hal/wsc_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { WSC_SEG_ES = 0, WSC_SEG_CS = 1, WSC_SEG_SS = 2, WSC_SEG_DS = 3 };
enum {
    WSC_F_CF = 1u << 0, WSC_F_PF = 1u << 2, WSC_F_AF = 1u << 4, WSC_F_ZF = 1u << 6,
    WSC_F_SF = 1u << 7, WSC_F_TF = 1u << 8, WSC_F_IF = 1u << 9, WSC_F_DF = 1u << 10,
    WSC_F_OF = 1u << 11
};

typedef struct WscCpu {
    uint16_t ax, cx, dx, bx, sp, bp, si, di;
    uint16_t es, cs, ss, ds;
    uint16_t ip;
    uint32_t flags;
    uint64_t icount, insn_budget;
    uint64_t line_end;          /* scanline boundary: dispatch chains unwind
                                   here so the frame pump advances the sys
                                   timers every line (BIOS polls port 0x02
                                   for the line value — a chain that spans
                                   lines would spin on a frozen register) */
    int      halted;            /* 0 running, 1 dispatch miss/fault, 2 hlt */
    uint8_t  boot_frames;       /* >0: burn-in phase; then jump to OS init */
    uint8_t  task_hop;          /* 1: running OS init; then enter first task */
    WscMem  *mem;
} WscCpu;

void wsc_cpu_boot(WscCpu *c, WscMem *m);   /* entry 0x4FFF:0x06FC, SS:SP=0:0xFFFE, IF=1 */
void wsc_recomp_frame(WscCpu *c);
void wsc_exec(WscCpu *c, uint32_t phys);

typedef void (*WscBlockFn)(WscCpu *);
WscBlockFn wsc_block_lookup(uint32_t id);  /* generated: src/game/generated/gen_registry.c */

uint32_t wsc_phys_to_id(WscMem *m, uint32_t phys);

/* port-space I/O (defined in hal/wsc_io.cpp) */
uint8_t wsc_io_read(WscMem *m, uint8_t port);
void    wsc_io_write(WscMem *m, uint8_t port, uint8_t val);

uint8_t  wsc_rb(WscCpu *, int i); void wsc_wb(WscCpu *, int i, uint8_t);
uint16_t wsc_rw(WscCpu *, int i); void wsc_ww(WscCpu *, int i, uint16_t);
uint16_t wsc_sg(WscCpu *, int i); void wsc_ws(WscCpu *, int i, uint16_t);

uint8_t  wsc_mr8 (WscCpu *, int sidx, uint16_t off);
void     wsc_mw8 (WscCpu *, int sidx, uint16_t off, uint8_t);
uint16_t wsc_mr16(WscCpu *, int sidx, uint16_t off);
void     wsc_mw16(WscCpu *, int sidx, uint16_t off, uint16_t);

void     wsc_push16(WscCpu *, uint16_t);
uint16_t wsc_pop16(WscCpu *);

void wsc_park_report(const char *why, uint32_t phys);   /* halted=3 site diagnostic */

void wsc_f_add   (WscCpu *, uint32_t a, uint32_t b, uint32_t cin, uint32_t res, int w);
void wsc_f_sub   (WscCpu *, uint32_t a, uint32_t b, uint32_t cin, uint32_t res, int w);
void wsc_f_logic (WscCpu *, uint32_t res, int w);
void wsc_f_incdec(WscCpu *, uint32_t res, int w);
int  wsc_cond    (WscCpu *, int cc);          /* x86 Jcc order: O NO B AE E NE BE A S NS P NP L GE LE G */
uint16_t wsc_get_flags(WscCpu *);
void     wsc_set_flags(WscCpu *, uint16_t);

enum { WSC_S_ROL = 0, WSC_S_ROR, WSC_S_RCL, WSC_S_RCR, WSC_S_SHL, WSC_S_SHR, WSC_S_SAR };
uint16_t wsc_shift(WscCpu *, int op, uint16_t v, uint8_t cnt, int w);

void wsc_mul (WscCpu *, uint16_t a, uint16_t b, int w);   /* dx:ax unsigned */
void wsc_imul(WscCpu *, uint16_t a, uint16_t b, int w);   /* dx:ax signed */
int  wsc_imul3(WscCpu *, int32_t a, int32_t b);           /* 186 r,rm,imm form */
void wsc_div (WscCpu *, uint16_t divisor, int w);
void wsc_idiv(WscCpu *, uint16_t divisor, int w);

enum { WSC_STR_MOVS = 0, WSC_STR_STOS, WSC_STR_LODS, WSC_STR_SCAS, WSC_STR_CMPS };
enum { WSC_REP_NONE = 0, WSC_REP, WSC_REPE, WSC_REPNE };
void wsc_rep_str(WscCpu *, int op, int sseg, int w, int rep);  /* dst seg = ES */

void wsc_do_int(WscCpu *, uint8_t n);
uint8_t wsc_bcd(WscCpu *, int op, uint8_t v);   /* 0 daa 1 das 2 aaa 3 aas */
void wsc_aam(WscCpu *, uint8_t base);
void wsc_aad(WscCpu *, uint8_t base);
void wsc_miss(uint32_t id, uint32_t phys);

#ifdef __cplusplus
}
#endif

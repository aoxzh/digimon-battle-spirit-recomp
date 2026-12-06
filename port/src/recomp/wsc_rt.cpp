/*
 * wsc_rt.cpp — V30MZ recompilation runtime implementation.
 */
#include "wsc_rt.h"
#include "../hal/wsc_modules.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
extern "C" void wsc_io_rtc_tick(uint32_t cycles);
#include <cstdlib>

static inline bool parity_even(uint8_t v) {
    return __builtin_parity(v) == 0;      /* PF set on even popcount */
}

uint16_t wsc_rt_last_cs = 0, wsc_rt_last_ip = 0;   /* live cs:ip for bus watch */
static uint32_t g_frame;
static WscCpu  *g_cpu = nullptr;     /* current cpu, for RAM-exec diagnostics */
int g_sp_watch = 0;                  /* windowed push/pop tracer (env WSC_SPTRACE) */

void wsc_park_report(const char *why, uint32_t phys) {
    std::fprintf(stderr, "[park] %s @0x%05x f=%u cs:ip=%04x:%04x\n",
                 why, phys, g_frame,
                 g_cpu ? g_cpu->cs : wsc_rt_last_cs, g_cpu ? g_cpu->ip : wsc_rt_last_ip);
}

extern "C" void wsc_push16(WscCpu *c, uint16_t v) {
    c->sp = (uint16_t)(c->sp - 2);
    if (g_sp_watch) std::fprintf(stderr, "[sp] PUSH ip=%04x sp=%04x v=%04x\n", c->ip, c->sp, v);
    wsc_mw16(c, WSC_SEG_SS, c->sp, v);
}
extern "C" uint16_t wsc_pop16(WscCpu *c) {
    const uint16_t v = wsc_mr16(c, WSC_SEG_SS, c->sp);
    if (g_sp_watch) std::fprintf(stderr, "[sp] POP  ip=%04x sp=%04x v=%04x\n", c->ip, c->sp, v);
    c->sp = (uint16_t)(c->sp + 2);
    return v;
}

/* ---- dispatch ---------------------------------------------------------- */

extern "C" uint32_t wsc_phys_to_id(WscMem *m, uint32_t phys) {
    const uint32_t slot = (phys >> 16) & 0xFu;
    if (slot <= 1) return phys & 0x1FFFFu;                    /* RAM / SRAM */
    if (slot == 0xF && !m->bios_window_cart && m->bios_size)
        return 0x02000000u | (phys & (m->bios_size - 1u));    /* boot ROM */
    uint32_t bank;
    if (slot == 2)      bank = m->bank[2];
    else if (slot == 3) bank = m->bank[3];
    else                bank = ((m->bank[0] & 0xFu) << 4) | slot;
    bank &= m->rom_bank_mask;
    return 0x01000000u | (bank << 16) | (phys & 0xFFFFu);
}

extern "C" void wsc_miss(uint32_t id, uint32_t phys) {
    std::fprintf(stderr, "[recomp] MISS f=%u id=0x%08x phys=0x%05x cs:ip=%04x:%04x\n",
                 g_frame, id, phys, wsc_rt_last_cs, wsc_rt_last_ip);
    if (g_cpu) {   /* stack trace: up to 8 far return addresses */
        for (int k = 0; k < 16; k += 2) {
            const uint32_t sa = ((((uint32_t)g_cpu->ss) << 4) + g_cpu->sp + k) & 0xFFFF;
            const uint16_t o = g_cpu->mem->ram[sa] | (g_cpu->mem->ram[(sa + 1) & 0xFFFF] << 8);
            const uint16_t s = g_cpu->mem->ram[(sa + 2) & 0xFFFF] | (g_cpu->mem->ram[(sa + 3) & 0xFFFF] << 8);
            std::fprintf(stderr, "[recomp]   stk+%d: %04x:%04x (phys %05x)\n", k, s, o, (s << 4) + o);
        }
        std::fprintf(stderr, "[recomp]   regs ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x"
                             " ds=%04x es=%04x ss=%04x sp=%04x bp=%04x\n",
                     g_cpu->ax, g_cpu->bx, g_cpu->cx, g_cpu->dx, g_cpu->si, g_cpu->di,
                     g_cpu->ds, g_cpu->es, g_cpu->ss, g_cpu->sp, g_cpu->bp);
    }
    FILE *f = std::fopen("recomp_miss.log", "a");
    if (f) { std::fprintf(f, "0x%08x 0x%05x\n", id, phys); std::fclose(f); }
    if (phys < 0x10000 && g_cpu) {                   /* RAM exec: dump image for template hunt */
        char path[64];
        std::snprintf(path, sizeof path, "/tmp/wsc_ram_%05x.bin", phys);
        FILE *d = std::fopen(path, "wb");
        if (d) { std::fwrite(g_cpu->mem->ram, 1, WSC_RAM_SIZE, d); std::fclose(d); }
    }
}

static int g_trace = -1;
static inline bool trace_on() {
    if (g_trace < 0) g_trace = getenv("WSC_TRACE") ? 1 : 0;
    return g_trace == 1;
}

/* BIOS RAM-service HLE: entries installed by the console's internal boot ROM
 * are not distributable firmware; we HLE them per call-site continuation.
 * id = RAM phys of the service entry, cont = OS continuation phys. */
struct RamHle { uint32_t id; uint32_t cont; uint16_t cs, ip, ss, sp, ret_cs, ret_ip; };
static const RamHle kRamHle[] = {
    /* OS SRAM service[0]: 'no save' continuation */
    { 0x0370F, 0x86126, 0, 0, 0, 0, 0, 0 },
};

static void try_inject_irq(WscCpu *c) {
    if (!(c->flags & WSC_F_IF) || !c->mem->sys) {
        if (getenv("WSC_IRQDBG") && c->mem->sys)
            std::fprintf(stderr, "[irqskip] f=%u IF=0 st=%02x en=%02x at=%04x:%04x\n",
                         g_frame, wsc_sys_istatus_dbg(c->mem->sys), wsc_sys_ienable_dbg(c->mem->sys),
                         wsc_rt_last_cs, wsc_rt_last_ip);
        return;
    }
        uint8_t vec = 0;
        const uint8_t st0 = wsc_sys_istatus_dbg(c->mem->sys);
        const int src = wsc_sys_irq_take(c->mem->sys, &vec);
        if (src >= 0) {
            c->icount += 4;                /* interrupt-ack: pushf + 2 pushes
                                              (Mednafen nec_interrupt) */
        const uint16_t o = (uint16_t)(c->mem->ram[(uint32_t)vec * 4u] |
                                       (c->mem->ram[(uint32_t)vec * 4u + 1u] << 8));
        const uint16_t s = (uint16_t)(c->mem->ram[(uint32_t)vec * 4u + 2u] |
                                       (c->mem->ram[(uint32_t)vec * 4u + 3u] << 8));
        const uint32_t t = (((uint32_t)s) << 4) + o;
        if (t < 0x1000 || (s == 0 && o == 0)) {
            /* vector not installed yet: put the IRQ back, do not disturb */
            wsc_sys_irq_reassert(c->mem->sys, src);
            return;
        }
        if (getenv("WSC_IRQDBG"))
            std::fprintf(stderr, "[irq] f=%u vec=%02x src=%d st=%02x en=%02x ivec=%02x ctrl=%02x hb=%04x -> %04x:%04x\n",
                         g_frame, vec, src, st0, wsc_sys_ienable_dbg(c->mem->sys),
                         wsc_sys_ivec_dbg(c->mem->sys), wsc_sys_btimer_dbg(c->mem->sys),
                         wsc_sys_hbcount_dbg(c->mem->sys), s, o);
        {   /* handler cost probe: cycles spent entering + running handler */
            static int probe = -1;
            if (probe < 0) probe = getenv("WSC_IRQPROBE") ? 60 : 0;
            if (probe > 0) {
                const uint64_t ic0 = c->icount;
                c->halted = 0;
                wsc_push16(c, wsc_get_flags(c));
                wsc_push16(c, c->cs);
                wsc_push16(c, c->ip);
                c->flags &= ~(WSC_F_IF | WSC_F_TF);
                c->cs = s; c->ip = o;
                wsc_exec(c, t);
                std::fprintf(stderr, "[irqprobe] f=%u vec=%02x cost=%llu\n",
                             g_frame, vec, (unsigned long long)(c->icount - ic0));
                probe--;
                return;
            }
        }
        c->halted = 0;                     /* HLT wakes on interrupt */
        wsc_push16(c, wsc_get_flags(c));
        wsc_push16(c, c->cs);
        wsc_push16(c, c->ip);
        c->flags &= ~(WSC_F_IF | WSC_F_TF);
        c->cs = s; c->ip = o;
        wsc_exec(c, t);
    }
}

static void wsc_exec_inner(WscCpu *c, uint32_t phys);

/* Depth guard: dispatch is C recursion whose depth scales with the per-line
 * cycle budget; a runaway chain here means the budget never cut in (observed
 * only on Android's small default thread stacks). Caps and reports once. */
static thread_local int g_exec_depth = 0;

extern "C" void wsc_exec(WscCpu *c, uint32_t phys) {
    if (g_exec_depth >= 65536) {
        if (g_exec_depth == 65536) {
            std::fprintf(stderr,
                         "[exec] depth limit hit: icount=%llu budget=%llu line_end=%llu at cs:ip=%04x:%04x phys=%05x\n",
                         (unsigned long long)c->icount, (unsigned long long)c->insn_budget,
                         (unsigned long long)c->line_end, c->cs, c->ip, phys);
            wsc_park_report("exec-depth", phys);
            c->halted = 1;
        }
        g_exec_depth++;
        wsc_exec_inner(c, phys);   /* unwind via normal checks */
        g_exec_depth--;
        return;
    }
    g_exec_depth++;
    wsc_exec_inner(c, phys);
    g_exec_depth--;
}

static void wsc_exec_inner(WscCpu *c, uint32_t phys) {
    {
        static int ev = -1;
        if (ev < 0) ev = getenv("WSC_EVDBG") ? 1 : 0;
        if (ev && g_frame >= 245 && g_frame <= 247)
            std::fprintf(stderr, "[ev] f=%u phys=%05x ic=%llu bud=%llu h=%d\n",
                g_frame, phys, (unsigned long long)c->icount,
                (unsigned long long)c->insn_budget, c->halted);
    }
    if (c->icount >= c->line_end || c->halted != 0) return;
    if (trace_on())
        std::fprintf(stderr, "[exec] phys=0x%05x cs:ip=%04x:%04x\n", phys, c->cs, c->ip);
    wsc_rt_last_cs = c->cs; wsc_rt_last_ip = c->ip;
    g_cpu = c;
    if (phys == 0x86890) {              /* windowed stack watch around vblank worker */
        static int sptrace = -1;
        if (sptrace < 0) sptrace = getenv("WSC_SPTRACE") ? 1 : 0;
        g_sp_watch = sptrace;
    } else if (phys == 0x07AC3 || phys == 0x07B1A) {
        g_sp_watch = 0;
    }
    /* IRQ injection moved to frame-pump slice boundaries (try_inject_irq)
     * — avoids nested injection between handler `sti` and `iret`. */
    /* cs/ip are owned by the generated blocks (author-segment context). */
    const uint32_t id = wsc_phys_to_id(c->mem, phys);
    const WscBlockFn fn = wsc_block_lookup(id);
    if (!fn) {
        const RamHle *pick = nullptr;
        for (const RamHle &h : kRamHle)
            if (h.id == id) { pick = &h; break; }
        if (pick) {
            if (pick->ss) {
                c->ss = pick->ss; c->sp = pick->sp;
                if (pick->ret_cs) {
                    wsc_push16(c, pick->ret_cs);
                    wsc_push16(c, pick->ret_ip);
                }
            }
            if (pick->cs) { c->cs = pick->cs; c->ip = pick->ip; }
            wsc_exec(c, pick->cont);
            return;
        }
        /* RAM-resident relocated BIOS code: the firmware copies both handler
         * stubs (0x0600:0x0142 <- BIOS 0x1942) and the launch trampoline
         * (RAM 0x400 <- BIOS 0x42A) into RAM. Alias the RAM dispatch to the
         * BIOS block when the first 8 bytes match the template — tried
         * BEFORE the null-callback interceptor so real code at low addresses
         * is executed rather than swallowed. */
        if (phys >= 0x100 && phys < 0x8000 && c->mem->bios_size) {
            /* degenerate fingerprints (all-zero/same byte) match everywhere —
             * refuse them or the alias sends execution into a data table */
            uint8_t f0 = c->mem->ram[phys];
            bool degenerate = true;
            for (int k = 1; k < 8; k++)
                if (c->mem->ram[phys + k] != f0) { degenerate = false; break; }
            if (!degenerate) {
                /* adaptive-length fingerprint: relocated BIOS snippets can be
                 * shorter than 8 bytes at the tail of the copied range (the
                 * launch trampoline dispatch at its `out` needs 6). The
                 * template copy preserves layout (dest 0x6006 <- BIOS 0x1806,
                 * delta 0x1800), so prefer the delta-consistent candidate when
                 * several identical sequences exist (fade handlers repeat). */
                static const int lens[] = { 8, 6, 4 };
                int hit = -1;
                const int want = (int)phys - 0x4800;   /* template copy: RAM 0x6006 <- BIOS 0x1806 */
                for (int li = 0; li < 3 && hit < 0; li++) {
                    const int klen = lens[li];
                    int t0 = -1;
                    for (int t = 0; t <= 0x2000 - 8; t++) {
                        if (!std::memcmp(c->mem->ram + phys, c->mem->bios + t, (size_t)klen)) {
                            if (t == want) { t0 = t; break; }
                            if (t0 < 0) t0 = t;
                            else if (t != t0) { t0 = -2; }   /* ambiguous */
                        }
                    }
                    if (t0 >= 0) hit = t0;
                }
                if (hit >= 0) {
                    char path[64];
                    std::snprintf(path, sizeof path, "/tmp/wsc_stub_%05x.bin", phys);
                    FILE *d = std::fopen(path, "wb");
                    if (d) { std::fwrite(c->mem->ram, 1, 0x8000, d); std::fclose(d); }
                    std::fprintf(stderr, "[stub] RAM %05x matches BIOS 0x%04x — alias\n", phys, hit);
                    /* dispatch the BIOS block DIRECTLY by id: routing through
                     * wsc_exec(0xFE000+t) would re-run phys_to_id, and after
                     * the trampoline flips port 0xA0 bit7 the top window maps
                     * the CART — 0xFE430 would resolve to game rom 0x7FE430
                     * instead of the BIOS reset stub (boot-loop bug #9). */
                    {
                        const WscBlockFn bfn =
                            wsc_block_lookup(0x02000000u | (uint32_t)hit);
                        if (bfn) { bfn(c); return; }
                        wsc_exec(c, 0xFE000u + (uint32_t)hit);
                    }
                    return;
                }
            }
        }
        /* NULL / tiny-value callback slots (empty table entries read as
         * near-0 pointers): no-op, far-return — but never chain: if the
         * popped frame is itself tiny/NULL, soft-park instead of looping. */
        if (phys < 0x1000 || phys == 0xFFFEF) {
            std::fprintf(stderr, "[ramlib] f=%u skip phys=0x%05x from cs:ip=%04x:%04x\n",
                         g_frame, phys, wsc_rt_last_cs, wsc_rt_last_ip);
            const uint16_t o = wsc_pop16(c), s = wsc_pop16(c);
            if ((s << 4) + o < 0x40) {
                /* task-exit with empty frame: park (OS idle resumes next frame) */
                return;
            }
            c->cs = s; c->ip = o;
            wsc_exec(c, ((uint32_t)s << 4) + o);
            return;
        }
        wsc_miss(id, phys); c->halted = 1; return;
    }
    if (phys == 0xFFFF0) {
        static uint32_t n = 0;
        if (n++ < 5) std::fprintf(stderr, "[dbg] f=%u phys=0xFFFF0 dispatch: icount=%llu budget=%llu halted=%d bioscart=%d\n",
            g_frame, (unsigned long long)c->icount, (unsigned long long)c->insn_budget, c->halted,
            (int)c->mem->bios_window_cart);
    }
    if ((phys == 0x54165 || phys == 0x542D0) && g_frame >= 235 && g_frame <= 470 && getenv("WSC_ANIMDBG")) {
        static uint32_t n = 0;
        if (n++ < 600) {
            const uint32_t sa = (((uint32_t)c->ss << 4) + c->sp) & 0xFFFFu;
            const uint16_t rip = (uint16_t)(c->mem->ram[sa] | (c->mem->ram[(sa + 1) & 0xFFFF] << 8));
            const uint16_t rcs = (uint16_t)(c->mem->ram[(sa + 2) & 0xFFFF] | (c->mem->ram[(sa + 3) & 0xFFFF] << 8));
            std::fprintf(stderr, "[anim] f=%u phys=%05x ret=%04x:%04x\n", g_frame, phys, rcs, rip);
        }
    }
    if (phys == 0x53FD9 && getenv("WSC_OSDBG")) {
        const uint16_t ss0 = c->ss;
        const uint16_t sp0 = c->sp;
        const uint32_t sa = (((uint32_t)ss0 << 4) + sp0) & 0xFFFFu;
        const uint16_t ret_ip = (uint16_t)(c->mem->ram[sa] | (c->mem->ram[(sa + 1) & 0xFFFF] << 8));
        const uint16_t ret_cs = (uint16_t)(c->mem->ram[(sa + 2) & 0xFFFF] | (c->mem->ram[(sa + 3) & 0xFFFF] << 8));
        std::fprintf(stderr, "[osdbg] f=%u enter 4fff:3fe9 ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x ds=%04x es=%04x ss:sp=%04x:%04x ret=%04x:%04x t=%04x,%04x,%04x,%04x\n",
                     g_frame, c->ax, c->bx, c->cx, c->dx, c->si, c->di, c->ds, c->es,
                     ss0, sp0, ret_cs, ret_ip,
                     wsc_mr16(c, WSC_SEG_DS, 0x5ee), wsc_mr16(c, WSC_SEG_DS, 0x642),
                     wsc_mr16(c, WSC_SEG_DS, 0x6ee), wsc_mr16(c, WSC_SEG_DS, 0x3754));
    }
    if (phys == 0x54F3D || phys == 0x54ED0) {
        static uint32_t nED0 = 0, nF3D = 0;
        uint32_t &n = (phys == 0x54F3D) ? nF3D : nED0;
        if (phys == 0x54F3D ? (nF3D++ < 8) : (nED0++ < 2)) {
            const uint16_t ss0 = c->ss, bp0 = c->bp;
            uint16_t v[6];
            for (int k = 0; k < 6; k++)
                v[k] = c->mem->ram[((ss0 << 4) + bp0 + 6 + k * 2) & 0xFFFF] |
                       (c->mem->ram[((ss0 << 4) + bp0 + 7 + k * 2) & 0xFFFF] << 8);
            {   uint16_t r2 = c->mem->ram[((ss0 << 4) + bp0 + 2) & 0xFFFF] |
                           (c->mem->ram[((ss0 << 4) + bp0 + 3) & 0xFFFF] << 8);
                uint16_t r4 = c->mem->ram[((ss0 << 4) + bp0 + 4) & 0xFFFF] |
                           (c->mem->ram[((ss0 << 4) + bp0 + 5) & 0xFFFF] << 8);
                std::fprintf(stderr, "[frame] f=%u phys=%05x bp=%04x sp=%04x ret=%04x:%04x args: +6=%04x +8=%04x +a=%04x +c=%04x +e=%04x +10=%04x\n",
                    g_frame, phys, bp0, c->sp, r4, r2, v[0], v[1], v[2], v[3], v[4], v[5]);
            }
        }
    }
    if (phys == 0xFE3B3 || phys == 0xFE362) {
        static uint32_t seen3b3 = 0, seen362 = 0;
        if (phys == 0xFE3B3 && !seen3b3++) std::fprintf(stderr, "[boot] f=%u LAUNCHER entered\n", g_frame);
        if (phys == 0xFE362 && !seen362++) std::fprintf(stderr, "[boot] f=%u wait-loop EXIT (key/timeout)\n", g_frame);
    }
    if (phys == 0xFE2F7) {
        static int lp = -1;
        if (lp < 0) lp = getenv("WSC_LPDBG") ? 3 : 0;
        if (lp == 3 || (lp == 2 && (c->icount % 1000000) < 10)) {
            std::fprintf(stderr, "[lp2f7] ds=%04x bx=%04x di=%04x cx=%04x ss=%04x\n",
                         c->ds, c->bx, c->di, c->cx, c->ss);
            lp = 2;
        }
    }
    if (g_sp_watch && phys >= 0x86000 && phys < 0x88000) {        const uint16_t sp0 = c->sp;
        fn(c);
        if (c->sp != sp0)
            std::fprintf(stderr, "[spblk] phys=0x%05x entry sp=%04x exit sp=%04x (d=%+d)\n",
                         phys, sp0, c->sp, (int)(uint16_t)(c->sp - sp0));
        return;
    }
    fn(c);
}

extern "C" void wsc_cpu_boot(WscCpu *c, WscMem *m) {
    memset(c, 0, sizeof *c);
    c->mem = m;
    if (m->bios_size) {                  /* run the console boot ROM natively */
        m->bank[0] = 0xF;                /* reset banking: slot n = last-(15-n) ROM bank */
        c->cs = 0xFFFF; c->ip = 0x0000;  /* V30 reset vector: phys 0xFFFF0 */
        c->ss = 0x0000; c->sp = 0x2000;  /* Mednafen reset convention */
        c->flags = 0;                    /* IF clear until the firmware sets it */
        return;
    }
    /* Mednafen-style pure-cart boot (no BIOS): reset port table sets
     * 0xC0=0x2F -> BS0=0xF -> slot F = bank 0x7F; PC=FFFF:0000 executes
     * the cart reset vector at rom 0x7FFFF0 (ljmp 0x4FFF:0x06FC). */
    m->bank[0] = 0xF;
    c->cs = 0xFFFF; c->ip = 0x0000;
    c->ss = 0x0000; c->sp = 0x2000;      /* Mednafen reset convention */
    c->flags = 0;
}

static void dump_ram_at_frame(WscCpu *c) {
    static int inited = 0;
    static unsigned lo = 0xFFFFFFFF, hi = 0xFFFFFFFF;
    static char path[256] = "";
    if (!inited) {
        inited = 1;
        const char *e = getenv("WSC_DUMPAT");
        if (e) {
            unsigned a; char p[256];
            if (sscanf(e, "%u:%u:%255s", &lo, &hi, p) == 3)
                std::snprintf(path, sizeof path, "%s", p);
            else lo = hi = 0xFFFFFFFF;
        }
    }
    if (lo != 0xFFFFFFFF && g_frame >= lo && g_frame <= hi && path[0]) {
        char full[300];
        std::snprintf(full, sizeof full, "%s_%u.bin", path, g_frame);
        FILE *f = std::fopen(full, "wb");
        if (f) { std::fwrite(c->mem->ram, 1, 0x10000, f); std::fclose(f); }
    }
}

extern "C" void wsc_recomp_frame(WscCpu *c) {
    g_frame++;
    dump_ram_at_frame(c);
    /* Cycle budget: icount now counts V30MZ cycles (Mednafen v30mz.cpp
     * model, charged by lift.py per instruction).  Default = one hardware
     * line = WSC_CYCLES_PER_LINE; WSC_BUDGET / WSC_GAME_BUDGET override
     * cycles-per-line (boot / game window). */
    /* One sub-slice per scanline: the CPU must be able to observe every
     * scanline value via port 0x02 polls (BIOS waits for line 0x92). */
    const int subs = (int)WSC_LINES_DEFAULT;                    /* 159 */
    const uint32_t sub_cycles = WSC_CYCLES_PER_LINE;            /* 256 */
    static int boot_budget = -1;
    static int game_budget = -1;
    if (boot_budget < 0) {
        const char *e = getenv("WSC_BUDGET");
        boot_budget = e ? atoi(e) : (int)WSC_CYCLES_PER_LINE;
        if (boot_budget < 1) boot_budget = 1;
        const char *g = getenv("WSC_GAME_BUDGET");
        game_budget = g ? atoi(g) : boot_budget;
        if (game_budget < 1) game_budget = 1;
    }
    const int frame_budget = (c->mem->bios_window_cart && game_budget != boot_budget)
        ? game_budget : boot_budget;
    /* frame_budget IS the per-line cycle allotment (cycles, not instructions
     * — the old budget/subs division was for the insn-count model and made
     * the default run 1/159th speed, freezing the CPU after any one large
     * rep). */
    const uint64_t budget = (uint64_t)frame_budget;
    for (int sub = 0; sub < subs; sub++) {
        try_inject_irq(c);                /* every line boundary: VBL@144 must
        * reach its handler while the line counter is still near 144 — the
        * BIOS worker busy-waits line==0x92 and would otherwise spin a full
        * frame (once per 2 frames), halving every BIOS tick. */
        /* Re-anchor the budget every line: `insn_budget = icount + budget`.
         * A cumulative budget accumulates debt across HLT-parked lines and
         * the first wake-up chain then grinds through the whole backlog with
         * the sys line register advancing only once per line (observed as a
         * ~1000x slowdown past frame ~1000). Re-anchoring gives each line
         * exactly one budget worth of execution regardless of park time —
         * matching real hardware where halted time simply passes. */
        c->insn_budget = c->icount + budget;        /* hard ceiling per line */
        c->line_end = c->insn_budget;
        while (c->icount < c->insn_budget && c->halted == 0)
            wsc_exec(c, (((uint32_t)c->cs) << 4) + c->ip);
        if (c->halted == 1) break;         /* fatal */
        /* halted==2 (HLT): parked — wait out this line for IRQ */
        if (c->mem->sys)
            wsc_sys_advance(c->mem->sys, sub_cycles, c->mem->video);
        wsc_io_rtc_tick(sub_cycles);
    }
    if (c->boot_frames && --c->boot_frames == 0) {
        /* legacy shim path (unused in pure-cart boot) */
        c->cs = 0x4FFF; c->ip = 0x06FC;
        c->task_hop = 0;
    }
}

/* ---- register/stack/memory helpers ------------------------------------- */

extern "C" uint8_t wsc_rb(WscCpu *c, int i) {
    switch (i) {
    case 0: return (uint8_t)(c->ax);      case 1: return (uint8_t)(c->cx);
    case 2: return (uint8_t)(c->dx);      case 3: return (uint8_t)(c->bx);
    case 4: return (uint8_t)(c->ax >> 8); case 5: return (uint8_t)(c->cx >> 8);
    case 6: return (uint8_t)(c->dx >> 8); case 7: return (uint8_t)(c->bx >> 8);
    }
    return 0;
}
extern "C" void wsc_wb(WscCpu *c, int i, uint8_t v) {
    switch (i) {
    case 0: c->ax = (uint16_t)((c->ax & 0xFF00) | v); break;
    case 1: c->cx = (uint16_t)((c->cx & 0xFF00) | v); break;
    case 2: c->dx = (uint16_t)((c->dx & 0xFF00) | v); break;
    case 3: c->bx = (uint16_t)((c->bx & 0xFF00) | v); break;
    case 4: c->ax = (uint16_t)((c->ax & 0x00FF) | (v << 8)); break;
    case 5: c->cx = (uint16_t)((c->cx & 0x00FF) | (v << 8)); break;
    case 6: c->dx = (uint16_t)((c->dx & 0x00FF) | (v << 8)); break;
    case 7: c->bx = (uint16_t)((c->bx & 0x00FF) | (v << 8)); break;
    }
}
extern "C" uint16_t wsc_rw(WscCpu *c, int i) {
    switch (i) {
    case 0: return c->ax; case 1: return c->cx; case 2: return c->dx; case 3: return c->bx;
    case 4: return c->sp; case 5: return c->bp; case 6: return c->si; case 7: return c->di;
    }
    return 0;
}
extern "C" void wsc_ww(WscCpu *c, int i, uint16_t v) {
    switch (i) {
    case 0: c->ax = v; break; case 1: c->cx = v; break; case 2: c->dx = v; break; case 3: c->bx = v; break;
    case 4: c->sp = v; break; case 5: c->bp = v; break; case 6: c->si = v; break; case 7: c->di = v; break;
    }
}
extern "C" uint16_t wsc_sg(WscCpu *c, int i) {
    switch (i) { case 0: return c->es; case 1: return c->cs; case 2: return c->ss; default: return c->ds; }
}
extern "C" void wsc_ws(WscCpu *c, int i, uint16_t v) {
    switch (i) { case 0: c->es = v; break; case 1: c->cs = v; break; case 2: c->ss = v; break; default: c->ds = v; }
}

extern "C" uint8_t wsc_mr8(WscCpu *c, int sidx, uint16_t off) {
    return wsc_phys_r8(c->mem, (((uint32_t)wsc_sg(c, sidx)) << 4) + off);
}
extern "C" void wsc_mw8(WscCpu *c, int sidx, uint16_t off, uint8_t v) {
    wsc_phys_w8(c->mem, (((uint32_t)wsc_sg(c, sidx)) << 4) + off, v);
}
extern "C" uint16_t wsc_mr16(WscCpu *c, int sidx, uint16_t off) {
    return wsc_phys_r16(c->mem, (((uint32_t)wsc_sg(c, sidx)) << 4) + off);
}
extern "C" void wsc_mw16(WscCpu *c, int sidx, uint16_t off, uint16_t v) {
    wsc_phys_w16(c->mem, (((uint32_t)wsc_sg(c, sidx)) << 4) + off, v);
}

extern "C" void wsc_push16(WscCpu *c, uint16_t v);   /* traced impl above */
extern "C" uint16_t wsc_pop16(WscCpu *c);

/* ---- flags -------------------------------------------------------------- */

extern "C" void wsc_f_add(WscCpu *c, uint32_t a, uint32_t b, uint32_t cin, uint32_t res, int w) {
    const uint32_t mask = w ? 0xFFFFu : 0xFFu, sign = w ? 0x8000u : 0x80u;
    c->flags &= ~(WSC_F_CF | WSC_F_OF | WSC_F_SF | WSC_F_ZF | WSC_F_AF | WSC_F_PF);
    if (((a & mask) + (b & mask) + cin) > mask) c->flags |= WSC_F_CF;
    if (~(a ^ b) & (a ^ res) & sign)            c->flags |= WSC_F_OF;
    if (res & sign)                             c->flags |= WSC_F_SF;
    if (!(res & mask))                          c->flags |= WSC_F_ZF;
    if (((a ^ b ^ res) & 0x10))                 c->flags |= WSC_F_AF;
    if (parity_even((uint8_t)res))              c->flags |= WSC_F_PF;
}
extern "C" void wsc_f_sub(WscCpu *c, uint32_t a, uint32_t b, uint32_t cin, uint32_t res, int w) {
    const uint32_t mask = w ? 0xFFFFu : 0xFFu, sign = w ? 0x8000u : 0x80u;
    c->flags &= ~(WSC_F_CF | WSC_F_OF | WSC_F_SF | WSC_F_ZF | WSC_F_AF | WSC_F_PF);
    const uint32_t bb = (b & mask) + cin;
    if ((a & mask) < bb || bb > mask)           c->flags |= WSC_F_CF;
    if (((a ^ b) & (a ^ res) & sign))           c->flags |= WSC_F_OF;
    if (res & sign)                             c->flags |= WSC_F_SF;
    if (!(res & mask))                          c->flags |= WSC_F_ZF;
    if (((a ^ b ^ res) & 0x10))                 c->flags |= WSC_F_AF;
    if (parity_even((uint8_t)res))              c->flags |= WSC_F_PF;
}
extern "C" void wsc_f_logic(WscCpu *c, uint32_t res, int w) {
    const uint32_t mask = w ? 0xFFFFu : 0xFFu, sign = w ? 0x8000u : 0x80u;
    c->flags &= ~(WSC_F_CF | WSC_F_OF | WSC_F_SF | WSC_F_ZF | WSC_F_PF);
    if (res & sign)    c->flags |= WSC_F_SF;
    if (!(res & mask)) c->flags |= WSC_F_ZF;
    if (parity_even((uint8_t)res)) c->flags |= WSC_F_PF;
}
extern "C" void wsc_f_incdec(WscCpu *c, uint32_t res, int w) {
    const uint32_t mask = w ? 0xFFFFu : 0xFFu, sign = w ? 0x8000u : 0x80u;
    c->flags &= ~(WSC_F_OF | WSC_F_SF | WSC_F_ZF | WSC_F_PF);
    if (res & sign)    c->flags |= WSC_F_SF;
    if (!(res & mask)) c->flags |= WSC_F_ZF;
    if (parity_even((uint8_t)res)) c->flags |= WSC_F_PF;
    if (!(res & 0xF))  c->flags |= WSC_F_AF;
}

extern "C" int wsc_cond(WscCpu *c, int cc) {
    const bool f = (c->flags & WSC_F_CF) != 0, z = (c->flags & WSC_F_ZF) != 0,
               s = (c->flags & WSC_F_SF) != 0, o = (c->flags & WSC_F_OF) != 0,
               p = (c->flags & WSC_F_PF) != 0;
    switch (cc) {
    case 0:  return !o;        case 1:  return o;
    case 2:  return !f && !z;  case 3:  return f || z;
    case 4:  return !f;        case 5:  return f;
    case 6:  return !z;        case 7:  return z;
    case 8:  return !s;        case 9:  return s;
    case 10: return !p;        case 11: return p;
    case 12: return s == o;    case 13: return s != o;
    case 14: return (s == o) && !z; case 15: return (s != o) || z;
    }
    return 0;
}

extern "C" uint16_t wsc_get_flags(WscCpu *c) {
    return (uint16_t)((c->flags & 0x0FD5u) | 0x0002u);
}
extern "C" void wsc_set_flags(WscCpu *c, uint16_t f) {
    c->flags = f & 0x0FD5u;
}

/* ---- shifts / mul / div -------------------------------------------------- */

extern "C" uint16_t wsc_shift(WscCpu *c, int op, uint16_t v, uint8_t cnt, int w) {
    const uint32_t bits = w ? 16 : 8;
    const uint32_t mask = w ? 0xFFFFu : 0xFFu, sign = 1u << (bits - 1);
    uint32_t x = v & mask;
    if (!cnt) return (uint16_t)x;
    const uint32_t carry_in = (c->flags & WSC_F_CF) ? 1u : 0u;
    c->flags &= ~(WSC_F_CF | WSC_F_OF | WSC_F_SF | WSC_F_ZF | WSC_F_PF);
    for (uint32_t i = 0; i < cnt && i < 32; i++) {
        uint32_t cf = 0;
        switch (op) {
        case WSC_S_ROL: cf = (x >> (bits - 1)) & 1; x = ((x << 1) | cf) & mask; break;
        case WSC_S_ROR: cf = x & 1; x = (x >> 1) | (cf << (bits - 1)); break;
        case WSC_S_RCL: { uint32_t oc = i ? ((c->flags & WSC_F_CF) ? 1u : 0u) : carry_in;
                          cf = (x >> (bits - 1)) & 1; x = ((x << 1) | oc) & mask; break; }
        case WSC_S_RCR: { uint32_t oc = i ? ((c->flags & WSC_F_CF) ? 1u : 0u) : carry_in;
                          cf = x & 1; x = (x >> 1) | (oc << (bits - 1)); break; }
        case WSC_S_SHL: cf = (x >> (bits - 1)) & 1; x = (x << 1) & mask; break;
        case WSC_S_SHR: cf = x & 1; x = x >> 1; break;
        case WSC_S_SAR: cf = x & 1; x = (x >> 1) | (x & sign); break;
        }
        if (cf) c->flags |= WSC_F_CF; else c->flags &= ~WSC_F_CF;
    }
    if (op >= WSC_S_SHL) {
        if (x & sign) c->flags |= WSC_F_SF;
        if (!x)       c->flags |= WSC_F_ZF;
        if (parity_even((uint8_t)x)) c->flags |= WSC_F_PF;
    }
    return (uint16_t)x;
}

extern "C" void wsc_mul(WscCpu *c, uint16_t a, uint16_t b, int w) {
    uint32_t r;
    c->flags &= ~(WSC_F_CF | WSC_F_OF);
    if (w) { r = (uint32_t)a * b;
             c->ax = (uint16_t)r; c->dx = (uint16_t)(r >> 16);
             if (c->dx) c->flags |= WSC_F_CF | WSC_F_OF; }
    else   { r = (uint32_t)(a & 0xFF) * (b & 0xFF);
             c->ax = (uint16_t)((c->ax & 0xFF00) | (r & 0xFF));
             if (r & 0xFF00) c->flags |= WSC_F_CF | WSC_F_OF; }
}
extern "C" void wsc_imul(WscCpu *c, uint16_t a, uint16_t b, int w) {
    int32_t r;
    if (w) { r = (int16_t)a * (int16_t)b;
             c->ax = (uint16_t)r; c->dx = (uint16_t)((uint32_t)r >> 16); }
    else   { r = (int8_t)(uint8_t)a * (int8_t)(uint8_t)b;
             c->ax = (uint16_t)((c->ax & 0xFF00) | ((uint32_t)r & 0xFF)); }
    c->flags &= ~(WSC_F_CF | WSC_F_OF);
    if (w ? (r != (int16_t)r) : (r != (int8_t)r)) c->flags |= WSC_F_CF | WSC_F_OF;
}
extern "C" int wsc_imul3(WscCpu *c, int32_t a, int32_t b) {
    const int32_t r = a * b;
    c->flags &= ~(WSC_F_CF | WSC_F_OF);
    if (r != (int16_t)r) c->flags |= WSC_F_CF | WSC_F_OF;
    return (int)r;
}
extern "C" void wsc_div(WscCpu *c, uint16_t dv, int w) {
    /* Overflow condition is exactly quotient overflow (INT 0), same as
     * real 8086/V30.  The old extra `dv > n/dv` test misfired on plenty of
     * legal divisions (e.g. n=0x10000, dv=0x200), and INT 0's vector is
     * 0:0 here, whose bogus far-return path corrupted the stack until a
     * dispatch to 0:0x38b1 missed. */
    if (w) {
        const uint32_t n = ((uint32_t)c->dx << 16) | c->ax;
        if (!dv || n / dv > 0xFFFFu) { wsc_do_int(c, 0); return; }
        c->ax = (uint16_t)(n / dv); c->dx = (uint16_t)(n % dv);
    } else {
        const uint16_t d = (uint8_t)dv;
        const uint32_t n = c->ax;
        if (!d || n / d > 0xFFu) { wsc_do_int(c, 0); return; }
        c->ax = (uint16_t)(((n % d) << 8) | (n / d));
    }
}
extern "C" void wsc_idiv(WscCpu *c, uint16_t dv, int w) {
    if (w) {
        const int32_t n = (int32_t)(((uint32_t)c->dx << 16) | c->ax);
        const int32_t d = (int16_t)dv;
        if (!d || (n == INT32_MIN && d == -1)) { wsc_do_int(c, 0); return; }
        const int32_t q = n / d, r = n % d;
        if (q != (int16_t)q || r != (int16_t)r) { wsc_do_int(c, 0); return; }
        c->ax = (uint16_t)q; c->dx = (uint16_t)r;
    } else {
        const int16_t n = (int16_t)c->ax;
        const int8_t  d = (int8_t)(uint8_t)dv;
        if (!d) { wsc_do_int(c, 0); return; }
        const int16_t q = (int16_t)(n / d), r = (int16_t)(n % d);
        if (q != (int8_t)q) { wsc_do_int(c, 0); return; }
        c->ax = (uint16_t)(((uint32_t)(uint16_t)r << 8) | ((uint8_t)q));
    }
}

/* ---- strings / bcd / int ------------------------------------------------- */

extern "C" void wsc_rep_str(WscCpu *c, int op, int sseg, int w, int rep) {
    /* A rep-string is one instruction: run it to completion atomically.
     * (BIOS 0x12e template copy was silently truncated at ~39% by an
     * insn_budget break here — the block then fell through to the next
     * instruction with CX!=0, leaving RAM stubs half-installed. Every
     * rep form terminates: CX decrements per iteration.) */
    /* word string ops advance SI/DI by 2 (bug #5: step was always 1, which
     * half-cleared the boot RAM stosw and smeared the BIOS template movsw) */
    const int step = (c->flags & WSC_F_DF) ? (w ? -2 : -1) : (w ? 2 : 1);
    /* Mednafen cycle model: REP prefix entry is a fixed 5; each iteration
     * charges the string op's own cost, and cmps/scas under REPE/REPNE add
     * 3 more (Mednafen's explicit 6+3=9 comment). */
    const uint32_t per_iter =
        op == WSC_STR_MOVS ? 5 :
        op == WSC_STR_STOS ? 3 :
        op == WSC_STR_LODS ? 3 :
        op == WSC_STR_SCAS ? 4 : 6;   /* CMPS */
    const uint32_t cond_extra =
        (rep == WSC_REPE || rep == WSC_REPNE) &&
        (op == WSC_STR_SCAS || op == WSC_STR_CMPS) ? 3 : 0;
    if (rep != WSC_REP_NONE) c->icount += 5;
    const int dbg = (getenv("WSC_STRDBG") && op == WSC_STR_MOVS && w && rep == WSC_REP && c->cx > 100);
    if (dbg) std::fprintf(stderr, "[str] enter cx=%04x si=%04x di=%04x ds=%04x es=%04x icount=%llu\n",
                          c->cx, c->si, c->di, c->ds, c->es, (unsigned long long)c->icount);
    const uint16_t cx0 = c->cx;
    for (;;) {
        if (rep != WSC_REP_NONE && c->cx == 0) break;
        c->icount += per_iter + cond_extra;
        switch (op) {
        case WSC_STR_MOVS:
            if (w) wsc_mw16(c, WSC_SEG_ES, c->di, wsc_mr16(c, sseg, c->si));
            else   wsc_mw8 (c, WSC_SEG_ES, c->di, wsc_mr8 (c, sseg, c->si));
            c->si = (uint16_t)(c->si + step); c->di = (uint16_t)(c->di + step);
            break;
        case WSC_STR_STOS:
            if (w) wsc_mw16(c, WSC_SEG_ES, c->di, c->ax);
            else   wsc_mw8 (c, WSC_SEG_ES, c->di, (uint8_t)c->ax);
            c->di = (uint16_t)(c->di + step);
            break;
        case WSC_STR_LODS:
            if (w) c->ax = wsc_mr16(c, sseg, c->si);
            else   wsc_wb(c, 0, wsc_mr8(c, sseg, c->si));
            c->si = (uint16_t)(c->si + step);
            break;
        case WSC_STR_SCAS: {
            const uint32_t a = c->ax & (w ? 0xFFFFu : 0xFFu);
            const uint32_t b = w ? wsc_mr16(c, WSC_SEG_ES, c->di) : wsc_mr8(c, WSC_SEG_ES, c->di);
            wsc_f_sub(c, a, b, 0, a - b, w);
            c->di = (uint16_t)(c->di + step);
            break;
        }
        case WSC_STR_CMPS: {
            const uint32_t a = w ? wsc_mr16(c, sseg, c->si) : wsc_mr8(c, sseg, c->si);
            const uint32_t b = w ? wsc_mr16(c, WSC_SEG_ES, c->di) : wsc_mr8(c, WSC_SEG_ES, c->di);
            wsc_f_sub(c, a, b, 0, a - b, w);
            c->si = (uint16_t)(c->si + step); c->di = (uint16_t)(c->di + step);
            break;
        }
        }
        if (rep != WSC_REP_NONE) c->cx = (uint16_t)(c->cx - 1);
        if (rep == WSC_REP_NONE) break;
        if (rep == WSC_REPE  && !(c->flags & WSC_F_ZF)) break;
        if (rep == WSC_REPNE &&  (c->flags & WSC_F_ZF)) break;
    }
    if (dbg) std::fprintf(stderr, "[str] exit  cx=%04x (did %d) si=%04x di=%04x icount=%llu\n",
                          c->cx, (int)(cx0 - c->cx), c->si, c->di, (unsigned long long)c->icount);
}

extern "C" void wsc_do_int(WscCpu *c, uint8_t n) {
    c->icount += 2;                    /* pushf cost (Mednafen i_real_pushf) */
    wsc_push16(c, wsc_get_flags(c));
    wsc_push16(c, c->cs);
    wsc_push16(c, c->ip);
    c->flags &= ~(WSC_F_IF | WSC_F_TF);
    const uint32_t v = (uint32_t)n * 4u;
    const uint16_t o = c->mem->ram[v], s = c->mem->ram[v + 2];
    c->cs = s; c->ip = o;
    wsc_exec(c, (((uint32_t)s) << 4) + o);
}

extern "C" uint8_t wsc_bcd(WscCpu *c, int op, uint8_t v) {
    const bool af = (c->flags & WSC_F_AF) != 0, cf = (c->flags & WSC_F_CF) != 0;
    uint8_t al = v;
    switch (op) {
    case 0: {  /* DAA */
        const uint8_t old = al;
        if ((al & 0x0F) > 9 || af) {
            al += 6;
            if (old + 6 > 0xFF) c->flags |= WSC_F_CF;
            c->flags |= WSC_F_AF;
        } else c->flags &= ~WSC_F_AF;
        if (old > 0x99 || cf) { al += 0x60; c->flags |= WSC_F_CF; }
        wsc_f_logic(c, al, 0);
        return al;
    }
    case 1: {  /* DAS */
        const uint8_t old = al;
        if ((al & 0x0F) > 9 || af) {
            al -= 6;
            if (old < 6) c->flags |= WSC_F_CF;
            c->flags |= WSC_F_AF;
        } else c->flags &= ~WSC_F_AF;
        if (old > 0x99 || cf) { al -= 0x60; c->flags |= WSC_F_CF; }
        wsc_f_logic(c, al, 0);
        return al;
    }
    default: return al;    /* AAA/AAS pass-through (rare) */
    }
}
extern "C" void wsc_aam(WscCpu *c, uint8_t base) {
    if (!base) { wsc_do_int(c, 0); return; }
    const uint8_t al = (uint8_t)c->ax;
    c->ax = (uint16_t)((((al / base) & 0xFF) << 8) | ((al % base) & 0xFF));
    wsc_f_logic(c, al % base, 0);
}
extern "C" void wsc_aad(WscCpu *c, uint8_t base) {
    const uint16_t ax = c->ax;
    c->ax = (uint16_t)((((ax >> 8) * base + (ax & 0xFF)) & 0xFF));
    wsc_f_logic(c, c->ax & 0xFF, 0);
}

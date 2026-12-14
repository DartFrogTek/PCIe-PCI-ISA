/*
 * DOSBox-X glue for the ISA8888 bridge: real ISA card passthrough.
 *
 * Guest port I/O in the configured ranges goes to the real card through the
 * it8888vdma driver; guest 8237 DMA on the card's channel is carried by an
 * IT8888 DDMA transfer; the card's IRQ is raised on the emulated PIC.
 * All of the logic is in isa8888_bridge.c; this file only adapts it to
 * DOSBox-X (config section, I/O handlers, DmaChannel, PIC, 1 ms tick).
 *
 * Files: isa8888.cpp isa8888_bridge.[ch] isa8888_backend_win32.[ch]
 *        isa8888_backend_sim.[ch] (backend=sim: a simulated card, no driver)
 *        it8888_public.h   (all in src/hardware/)
 */
#include <stdio.h>
#include <stdlib.h> /* atexit */
#include <string.h>
#include <string>
#ifdef _WIN32
#include <io.h> /* _commit */
#endif
#include <chrono> /* steady_clock = QueryPerformanceCounter on Windows */

#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "regs.h"
#include "callback.h"
#include "dma.h"
#include "timer.h"
#include "setup.h"
#include "control.h"

#include "isa8888_bridge.h"
#include "isa8888_backend_win32.h"
#include "isa8888_backend_sim.h"

void Null_Init(Section *sec);

static struct {
    isa8888_bridge *br = NULL;
    isa8888_backend be;
    isa8888_config cfg;
    bool backend_open = false;
    bool sim = false;         /* backend=sim: simulated card, the driver is never opened */
    std::string sim_wav_p, sim_wav_i;
    bool dma_hooked = false;
    bool tick_added = false;
    int irq_poll_us = 0;      /* gus irq poll us (0 = off) */
    bool dead_reported = false;
    FILE *trace = NULL;
    double trace_t0 = 0.0;
    bool trace_io = false;    /* "trace io": every guest access and tick to the trace, on disk before the access */
    IO_ReadHandleObject rd[ISA8888_MAX_RANGES];
    IO_WriteHandleObject wr[ISA8888_MAX_RANGES];
    /* sim position metric (sim_oracle) */
    uint64_t pe_n, pe_64, pe_128, pe_256, pe_burst; int64_t pe_sum, pe_min, pe_max;
    uint64_t tap_used, tap_miss; /* oracle bytes from the bridge's 8237 tap; card bytes not yet passed by the guest's 8237 view */
    /* the card's ring offset against the bridge's clock (tap by ring slot) */
    int64_t off_min, off_max, off_t_min, off_t_max; uint64_t off_n, off_xfers, off_moved; int64_t off_moved_max; bool off_in; uint64_t off_unused_;
    uint32_t off_id, off_logged; uint64_t off_k0, off_kn; int64_t off_first, off_last, off_prev; uint64_t off_same;
    /* sim stall injection: the emulator stops in the tick handler, outside
       any card access, while the simulated card plays on */
    uint32_t stall_ms, stall_every_ms, stalls; double stall_last;
} isa;

/* ---- emulator side of the bridge ---- */

static void trace_line(const char *msg, bool commit);
static bool trace_io_on(void);
static void host_raise_irq(void *, unsigned irq) {
    if (trace_io_on()) { char m[40]; sprintf(m, "IRQ %u raised", irq); trace_line(m, false); }
    PIC_ActivateIRQ(irq);
}
static void host_lower_irq(void *, unsigned irq) {
    if (trace_io_on()) { char m[40]; sprintf(m, "IRQ %u lowered", irq); trace_line(m, false); }
    PIC_DeActivateIRQ(irq);
}

static int host_dma_get(void *, unsigned ch, isa8888_dma_state *st) {
    DmaChannel *c = GetDMAChannel((uint8_t)ch);
    if (c == NULL) return -1;
    memset(st, 0, sizeof(*st));
    st->page_base = c->pagebase;
    st->base_addr = c->baseaddr;
    st->cur_addr = (uint16_t)c->curraddr;
    st->base_count = c->basecnt;
    st->cur_count = c->currcnt;
    st->masked = c->masked ? 1 : 0;
    st->autoinit = c->autoinit ? 1 : 0;
    st->decrement = c->increment ? 0 : 1;
    st->dir = c->transfer_mode; /* DMAT_WRITE=1 (to memory), DMAT_READ=2 */
    st->tc = c->tcount ? 1 : 0;
    st->is16 = c->DMA16 ? 1 : 0;
    return 0;
}

static void host_dma_set(void *, unsigned ch, const isa8888_dma_state *st) {
    DmaChannel *c = GetDMAChannel((uint8_t)ch);
    if (c == NULL) return;
    /* Plain field updates: SetMask()/ReachedTC() would call back into us. */
    c->curraddr = st->cur_addr;
    c->currcnt = st->cur_count;
    if (st->tc) c->tcount = true;
    c->masked = st->masked != 0;
}

static void host_mem_read(void *, uint32_t phys, uint8_t *dst, uint32_t n) {
    const uint64_t limit = (uint64_t)MEM_TotalPages() * 4096u;
    if ((uint64_t)phys + n > limit) {
        memset(dst, 0x80, n);
        return;
    }
    memcpy(dst, MemBase + phys, n);
}

/* backend=sim oracle: the byte a real SB + 8237 would fetch as byte k of the
   current transfer, from guest memory as it is now. */
static double wall_ms(void);
static void trace_line(const char *msg, bool commit);
static void sim_off_end(void) {
    if (!isa.off_in) return;
    const int64_t w = isa.off_t_max - isa.off_t_min;
    /* each transfer's offset (2026-12-13, ST3: -56..+64 and "moved 56 within
       a transfer", when transfers were told apart by k going down) */
    /* only transfers whose offset differs from the one before, or that moved
       (the offset changes at a DSP reset or masked start, by the card's ppm
       times the time into the transfer; a plain re-issue keeps it) */
    const bool same = isa.off_xfers > 1u && w == 0 && isa.off_first == isa.off_prev;
    if (same) isa.off_same++;
    isa.off_prev = isa.off_last;
    if (!same && isa.off_logged < 40u) {
        isa.off_logged++;
        LOG_MSG("ISA8888: SIM ring offset, transfer %u: card bytes %llu..%llu compared, offset %+lld at the first, %+lld at the last (%+lld..%+lld)",
                (unsigned)isa.off_id, (unsigned long long)isa.off_k0, (unsigned long long)isa.off_kn,
                (long long)isa.off_first, (long long)isa.off_last, (long long)isa.off_t_min, (long long)isa.off_t_max);
    }
    if (w > 2) isa.off_moved++;
    if (w > isa.off_moved_max) isa.off_moved_max = w;
    isa.off_in = false;
}
static int sim_oracle(void *, uint64_t k, uint32_t slot) {
    if (isa.cfg.dma < 0) return -1;
    DmaChannel *c = GetDMAChannel((uint8_t)isa.cfg.dma);
    if (c == NULL || c->masked) return -1;
    const uint64_t len = (uint64_t)c->basecnt + 1u, lag = isa.br ? isa8888_sb_ring_lag(isa.br) : 0u;
    if (k < lag) return 0x80; /* the lag's silence */
    k -= lag;
    if (!c->autoinit && k >= len) return -1;
    /* The simulated card catches up in one burst after the emulator was
       stopped (it only advances on a card access): those bytes are compared
       against a guest position already moved on, so they are left out. */
    static double pe_wall = 0.0; static uint64_t pe_k0 = 0;
    const double wnow = wall_ms();
    if (wnow - pe_wall > 0.2) { pe_wall = wnow; pe_k0 = k; }
    const bool burst = k - pe_k0 > 33u;
    if (burst) isa.pe_burst++;
    /* 2026-12-13 (Second Reality, Scream Tracker 3): with the session ring the
       reference is the bridge's 8237 tap: each byte as guest memory held it
       when the guest's emulated 8237 moved past it, which is when a real SB +
       8237 would have fetched it.  Reading guest memory now (below) is wrong
       for a program that mixes into the part of its buffer the 8237 has just
       passed (the next lap) and for a single-cycle transfer that starts in the
       middle of a looping 8237 buffer: 530926 of 570813 bytes "differed". */
    if (isa.br && isa.cfg.sb_tap) {
        uint64_t view = 0;
        int64_t off = 0;
        /* 2026-12-13: by ring slot.  Looked up by k, a card that sits a few
           bytes behind the bridge's clock (ST3: 243, then 79 after the reset
           fix; SR: 1) played the right bytes a little later, and 70 % of
           them "differed".  By slot, the data is compared exactly (a stale
           lap still differs); the offset is reported on its own. */
        const int tb = isa8888_sb_ring_tap_slot(isa.br, k + lag, slot, &off, &view);
        if (tb != -2) {
            const uint32_t id = isa8888_sb_ring_xfer_id(isa.br);
            if (!isa.off_in || id != isa.off_id) { /* a new transfer (the bridge's count, not k going down) */
                sim_off_end();
                isa.off_in = true; isa.off_xfers++;
                isa.off_id = id;
                isa.off_k0 = k;
                isa.off_first = off;
                isa.off_t_min = isa.off_t_max = off;
            }
            isa.off_kn = k;
            isa.off_last = off;
            if (off < isa.off_t_min) isa.off_t_min = off;
            if (off > isa.off_t_max) isa.off_t_max = off;
            if (!isa.off_n || off < isa.off_min) isa.off_min = off;
            if (!isa.off_n || off > isa.off_max) isa.off_max = off;
            isa.off_n++;
        }
        if (tb != -2) {
            if (!burst) {
                const int64_t e = (int64_t)k - (int64_t)view;
                isa.pe_n++;
                isa.pe_sum += e;
                if (e > isa.pe_max) isa.pe_max = e;
                if (e < isa.pe_min) isa.pe_min = e;
                const int64_t a = e < 0 ? -e : e;
                if (a >= 256) isa.pe_256++;
                else if (a >= 128) isa.pe_128++;
                else if (a >= 64) isa.pe_64++;
            }
            if (tb < 0) { isa.tap_miss++; return -1; }
            isa.tap_used++;
            return tb;
        }
    }
    if (c->autoinit && len >= 256u && !burst) {
        /* 2026-12-13: where the guest's 8237 says the transfer is, against the
           card's own byte k.  A game that writes "the block after the one
           playing" writes stale-lap data when this is off by more than its
           lead; the byte oracle below cannot see that (it reads the same
           guest memory the card got). */
        int64_t g = (int64_t)(((uint64_t)c->curraddr - c->baseaddr) % len), cd = (int64_t)(k % len);
        int64_t e = cd - g;
        if (e > (int64_t)len / 2) e -= (int64_t)len;
        if (e < -(int64_t)len / 2) e += (int64_t)len;
        isa.pe_n++;
        isa.pe_sum += e;
        if (isa.pe_n % 11111u == 1u) { /* about once a second: a time series in the trace */
            char m[220];
            uint64_t bk = 0;
            if (isa.br) { isa8888_stats st; isa8888_get_stats(isa.br, &st); bk = st.sb_irq_merged; }
            sprintf(m, "SIM position sample: card byte %llu (offset %lld), guest 8237 offset %lld (cur %05X base %04X count %u of %u), error %+lld, merged so far %llu",
                    (unsigned long long)k, (long long)cd, (long long)g, (unsigned)c->curraddr, (unsigned)c->baseaddr,
                    (unsigned)c->currcnt, (unsigned)c->basecnt, (long long)e, (unsigned long long)bk);
            trace_line(m, false);
        }
        if (e > isa.pe_max) isa.pe_max = e;
        if (e < isa.pe_min) isa.pe_min = e;
        const int64_t a = e < 0 ? -e : e;
        if (a >= 256) isa.pe_256++;
        else if (a >= 128) isa.pe_128++;
        else if (a >= 64) isa.pe_64++;
    }
    const uint64_t phys = (uint64_t)c->pagebase + c->baseaddr + (k % len);
    if (phys >= (uint64_t)MEM_TotalPages() * 4096u) return -1;
    return MemBase[phys];
}

static void sim_mismatch(void *, uint64_t k, uint32_t pos, uint8_t played, int ideal) {
    char d[300], m[420];
    if (isa.br) isa8888_sb_ring_debug(isa.br, d, sizeof(d)); else d[0] = 0;
    sprintf(m, "SIM mismatch: transfer byte %llu at ring %u: played %02X, a real SB %02X; bridge: %s",
            (unsigned long long)k, (unsigned)pos, played, ideal, d);
    LOG_MSG("ISA8888: %s", m);
}

/* Crash-safe trace: every bridge message, including the step-by-step DMA
   debug lines, committed to disk before the bridge goes on to the hardware
   access it describes.  After a hard freeze the last line says where it was. */
static double wall_ms(void) {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

static void trace_line(const char *msg, bool commit = true) {
    if (!isa.trace) return;
    /* real ms since the bridge started, then emulated ms */
    fprintf(isa.trace, "%11.3f [emu %10.3f] %s\n", wall_ms() - isa.trace_t0,
            (double)PIC_FullIndex(), msg);
    fflush(isa.trace);
#ifdef _WIN32
    if (commit) _commit(_fileno(isa.trace));
#endif
}

static void host_log(void *, int level, const char *msg) {
    /* Per-upload numbers come thousands of times a run and carry no hardware
       risk: into the trace, but without the ~6 ms disk commit. */
    trace_line(msg, level != ISA8888_LOG_STATS);
    if (level == ISA8888_LOG_STATS) return;
    if (level == ISA8888_LOG_DEBUG)
        LOG(LOG_MISC, LOG_DEBUG)("ISA8888: %s", msg);
    else
        LOG_MSG("ISA8888: %s%s", level == ISA8888_LOG_ERROR ? "ERROR: " : "", msg);
}

/* ---- DOSBox-X callbacks ---- */

static bool trace_io_on(void) { return isa.trace_io && isa.trace != NULL; }

/* trace io = true (2026-12-14, the first NE2000 run froze the PC with no
   log): each guest access is written and committed to the trace file before
   it reaches the card, so after a freeze the last line is the access that
   hung.  Each line costs a few ms of disk commit: diagnosis only. */
static Bitu isa8888_port_read(Bitu port, Bitu iolen) {
    if (!isa.br) return iolen == 2 ? 0xFFFF : 0xFF;
    char m[64];
    if (isa.trace_io) { sprintf(m, "IO in  %03X w%u ...", (unsigned)port, (unsigned)iolen); trace_line(m, false); }
    /* Word handlers are installed for card = ne2k only (the 16-bit data port). */
    const Bitu v = iolen == 2 ? (Bitu)isa8888_io_read16(isa.br, (uint16_t)port) : (Bitu)isa8888_io_read(isa.br, (uint16_t)port);
    if (isa.trace_io) { sprintf(m, "IO in  %03X = %0*X", (unsigned)port, iolen == 2 ? 4 : 2, (unsigned)v); trace_line(m, false); }
    return v;
}

static void isa8888_port_write(Bitu port, Bitu val, Bitu iolen) {
    if (!isa.br) return;
    char m[64];
    if (isa.trace_io) { sprintf(m, "IO out %03X w%u = %0*X ...", (unsigned)port, (unsigned)iolen, iolen == 2 ? 4 : 2, (unsigned)val); trace_line(m, false); }
    if (iolen == 2) isa8888_io_write16(isa.br, (uint16_t)port, (uint16_t)val);
    else isa8888_io_write(isa.br, (uint16_t)port, (uint8_t)val);

}

static void isa8888_dma_callback(DmaChannel *chan, DMAEvent event) {
    if (!isa.br) return;
    if (event == DMA_MASKED)
        isa8888_dma_mask_event(isa.br, chan->channum, 1);
    else if (event == DMA_UNMASKED)
        isa8888_dma_mask_event(isa.br, chan->channum, 0);
}

static void isa8888_hook_dma(void) {
    if (isa.dma_hooked || isa.cfg.dma < 0) return;
    DmaChannel *c = GetDMAChannel((uint8_t)isa.cfg.dma);
    if (c == NULL) return; /* 8237 not up yet; the tick retries */
    isa.dma_hooked = true;
    c->Register_Callback(isa8888_dma_callback);
}

/* gus irq poll us: an extra card IRQ status poll every this many us of
   emulated time, between the 1 ms ticks. */
static void isa8888_poll_event(Bitu /*val*/) {
    if (!isa.br || isa.irq_poll_us <= 0) return;
    isa8888_poll_irq(isa.br);
    PIC_AddEvent(isa8888_poll_event, (double)isa.irq_poll_us / 1000.0);
}

/* backend=sim: how the guest refills its DMA buffer.  Every 1 ms tick, the
   guest's 8237 buffer is compared with a copy; the first changes are logged
   with where its 8237 position was (offsets in the guest buffer). */
static struct { uint8_t copy[65536]; uint32_t len, base; unsigned logged; bool have; } gwatch;
static void sim_guest_watch(void) {
    if (!isa.sim || isa.cfg.dma < 0 || gwatch.logged >= 80) return;
    DmaChannel *c = GetDMAChannel((uint8_t)isa.cfg.dma);
    if (c == NULL || c->masked) return;
    const uint32_t len = (uint32_t)c->basecnt + 1u, base = c->pagebase + c->baseaddr;
    if ((uint64_t)base + len > (uint64_t)MEM_TotalPages() * 4096u) return;
    if (!gwatch.have || gwatch.len != len || gwatch.base != base) {
        memcpy(gwatch.copy, MemBase + base, len);
        gwatch.len = len; gwatch.base = base; gwatch.have = true;
        char m[160];
        sprintf(m, "SIM watch: guest buffer %05Xh, %u bytes, %s", (unsigned)base, (unsigned)len, c->autoinit ? "auto-init" : "single");
        host_log(NULL, ISA8888_LOG_INFO, m);
        return;
    }
    uint32_t first = len, last = 0, nch = 0;
    for (uint32_t i = 0; i < len; ++i)
        if (MemBase[base + i] != gwatch.copy[i]) { if (first == len) first = i; last = i; nch++; }
    if (!nch) return;
    memcpy(gwatch.copy, MemBase + base, len);
    char m[200];
    sprintf(m, "SIM watch: emu %.3f ms: guest wrote %u bytes in offsets %u..%u; its 8237 at offset %u",
            (double)PIC_FullIndex(), (unsigned)nch, (unsigned)first, (unsigned)last,
            (unsigned)((uint16_t)(c->curraddr - c->baseaddr)));
    host_log(NULL, ISA8888_LOG_INFO, m);
    gwatch.logged++;
}

static void isa8888_tick_handler(void) {
    if (!isa.br) return;
    sim_guest_watch();
    isa8888_hook_dma();
    if (isa.sim && isa.stall_ms) {
        const double t = wall_ms();
        if (isa.stall_last == 0.0)
            isa.stall_last = t;
        else if (t - isa.stall_last >= (double)isa.stall_every_ms) {
#ifdef _WIN32
            Sleep(isa.stall_ms);
#endif
            isa.stalls++;
            isa.stall_last = wall_ms();
        }
    }
    if (isa.trace_io) {
        /* every 100 ms: where the guest is, and whether the BIOS clock runs */
        static unsigned n = 0;
        if (++n % 100u == 0u) {
            char m[400];
            const unsigned gcs = (unsigned)SegValue(cs), gip = (unsigned)(reg_eip & 0xFFFFu);
            const PhysPt sp = ((PhysPt)SegValue(ss) << 4) + (reg_esp & 0xFFFFu);
            const char *cb = "";
            if (gcs == CB_SEG && gip >= CB_SOFFSET) {
                const char *d = CALLBACK_GetDescription((gip - CB_SOFFSET) / CB_SIZE);
                if (d) cb = d;
            }
            sprintf(m, "guest at %04X:%04X [%s] IF=%u AX=%04X BX=%04X CX=%04X DX=%04X SS:SP=%04X:%04X stack %04X %04X %04X %04X %04X %04X %04X %04X, BIOS ticks %u, PIC mask %02X/%02X",
                    gcs, gip, cb, GETFLAG(IF) ? 1u : 0u, (unsigned)reg_ax, (unsigned)reg_bx, (unsigned)reg_cx, (unsigned)reg_dx,
                    (unsigned)SegValue(ss), (unsigned)(reg_esp & 0xFFFFu),
                    mem_readw(sp), mem_readw(sp + 2), mem_readw(sp + 4), mem_readw(sp + 6),
                    mem_readw(sp + 8), mem_readw(sp + 10), mem_readw(sp + 12), mem_readw(sp + 14),
                    (unsigned)mem_readd(0x46C), (unsigned)IO_ReadB(0x21), (unsigned)IO_ReadB(0xA1));
            trace_line(m, false);
        }
    }
    isa8888_tick(isa.br);
    if (!isa.dead_reported && isa8888_is_dead(isa.br)) {
        isa.dead_reported = true;
        LOG_MSG("ISA8888: bridge disabled. Close DOSBox-X and reboot before using the card again.");
    }
}

/* ---- lifetime ---- */

static void isa8888_close_bridge(void);
static void isa8888_stop(void) {
    PIC_RemoveEvents(isa8888_poll_event);
    if (isa.tick_added) {
        TIMER_DelTickHandler(isa8888_tick_handler);
        isa.tick_added = false;
    }
    if (isa.dma_hooked && isa.cfg.dma >= 0) {
        DmaChannel *c = GetDMAChannel((uint8_t)isa.cfg.dma);
        if (c != NULL) c->Register_Callback(NULL);
    }
    isa.dma_hooked = false;
    for (int i = 0; i < ISA8888_MAX_RANGES; i++) {
        isa.rd[i].Uninstall();
        isa.wr[i].Uninstall();
    }
    isa8888_close_bridge();
}

/* The bridge's own shutdown: exit report, isa8888_destroy (the ring exit and
   the DDMA finish), backend close, trace.  No DOSBox-X structure is touched,
   so it also runs from the atexit handler below. */
static void isa8888_close_bridge(void) {
    if (isa.br) {
        isa8888_stats st;
        isa8888_get_stats(isa.br, &st);
        LOG_MSG("ISA8888: %llu port reads, %llu port writes, %u DDMA transfers (%llu bytes, %u without TC, %u fallbacks to PIO), %u GUS DMA requests skipped, %u IRQs raised to the guest, %u watchdog finishes",
                (unsigned long long)st.port_reads, (unsigned long long)st.port_writes,
                (unsigned)st.ddma_arms, (unsigned long long)st.dma_bytes, (unsigned)st.ddma_timeouts,
                (unsigned)st.ddma_fallbacks, (unsigned)st.gus_skips,
                (unsigned)st.irqs_raised, isa.sim ? 0u : (unsigned)isa8888_win32_watchdog_count(&isa.be));
        if (isa.cfg.card == ISA8888_CARD_NE2K)
            LOG_MSG("ISA8888: NE2000: %llu 16-bit data port reads, %llu writes; %u ISR polls by the bridge (%u skipped: guest on page 1-3), %u resets; slowest port access %u us",
                    (unsigned long long)st.ne_word_reads, (unsigned long long)st.ne_word_writes,
                    (unsigned)st.ne_isr_polls, (unsigned)st.ne_poll_skips, (unsigned)st.ne_resets, (unsigned)st.io_us_max);
        if (st.watch_samples)
            LOG_MSG("ISA8888: GUS voice watch: %u positions read, %u found a voice over 1 KB past its end",
                    (unsigned)st.watch_samples, (unsigned)st.watch_escapes);
        if (st.sb_ring_arms)
            LOG_MSG("ISA8888: SB session ring: %u armed (%u late, no 40h first), %u host ring writes; guest IRQs %u from the card's block end (mixer 82h, %u reads), %u from time; %u DDMA calls refused mid-session (must be 0)",
                    (unsigned)st.sb_ring_arms, (unsigned)st.sb_late_arms, (unsigned)st.sb_ring_writes,
                    (unsigned)st.sb_irq_card, (unsigned)st.sb_mixer_polls, (unsigned)st.sb_irq_timed,
                    (unsigned)st.sb_ring_ddma_late);
        if (st.sb_ring_arms)
            LOG_MSG("ISA8888: SB card writes while the card was in a transfer: %u by the bridge on its own (must be 0), %u the game's own, %u the bridge's stop at exit; %u mixer polls skipped (the game's mixer index was on the card); %u mixer index restores to 82h (sb mixer restore%s)",
                    (unsigned)st.sb_bridge_writes_dma, (unsigned)st.sb_guest_writes_dma, (unsigned)st.sb_exit_writes_dma,
                    (unsigned)st.sb_mixer_skipped, (unsigned)st.sb_mix_restores, isa.cfg.sb_mixer_restore ? "=true" : " off");
        if (st.sb_ring_arms || st.sb_protect_reads)
            LOG_MSG("ISA8888: SB read after write: %u card writes while the card was in a transfer, %u card writes right after another card write with no read between (must be 0); "
                    "%u reads of base+0 after a card write (%u during a transfer)%s%s",
                    (unsigned)st.sb_writes_dma_all, (unsigned)st.sb_ww_dma, (unsigned)st.sb_protect_reads, (unsigned)st.sb_protect_reads_dma,
                    isa.cfg.sb_opl_read_after_write ? "" : "; \"sb opl read after write\" OFF",
                    isa.cfg.sb_read_after_write_dma ? "" : "; \"sb read after write during transfer\" OFF");
        if (st.sb_opl_writes || st.sb_opl_reads || st.sb_opl_reads_local)
            LOG_MSG("ISA8888: AdLib (388h-38Bh to the card's OPL at base+0..3): %u writes (%u while the card was in a transfer), "
                    "%u status reads from the card (timer running or \"sb opl status from card\"), %u answered by the bridge (the card's timers-off status), "
                    "%u reads of 389h/38Bh answered by the bridge; %u writes reached the card (%u repeated values and %u selects not sent%s)",
                    (unsigned)st.sb_opl_writes, (unsigned)st.sb_opl_writes_dma, (unsigned)st.sb_opl_reads, (unsigned)st.sb_opl_status_local,
                    (unsigned)st.sb_opl_reads_local, (unsigned)st.sb_opl_card_writes, (unsigned)st.sb_opl_data_skipped,
                    (unsigned)st.sb_opl_sel_skipped, isa.cfg.sb_opl_all_writes ? "; \"sb opl all writes\" on" : "");
        if (st.sb_opl_writes)
            LOG_MSG("ISA8888: AdLib detail: first card status %02Xh%s; %u key-on writes, %u of them with the carrier at level 3Fh (silent), average carrier level %.1f "
                    "(0 loudest, 63 silent); %u writes to bank 2 (38Ah/38Bh); OPL3 enable 105h %s%s",
                    (unsigned)(st.sb_opl_status_first ? st.sb_opl_status_first - 1u : 0u), st.sb_opl_status_first ? "" : " (never read)",
                    (unsigned)st.sb_opl_keyons, (unsigned)st.sb_opl_keyons_silent,
                    st.sb_opl_keyons ? (double)st.sb_opl_keyon_tl_sum / (double)st.sb_opl_keyons : 0.0,
                    (unsigned)st.sb_opl_bank2, st.sb_opl_reg105 ? "last written " : "never written",
                    st.sb_opl_reg105 ? (st.sb_opl_reg105 - 1u ? "01h (on)" : "00h (off)") : "");
        if (isa.cfg.card == ISA8888_CARD_SB) {
            /* every DSP command the game sent, by value; "?" = one the bridge neither acts on nor knows to be harmless */
            static const uint8_t known[] = {0x04,0x0E,0x0F,0x10,0x14,0x16,0x17,0x1C,0x1F,0x20,0x24,0x2C,0x40,0x41,0x42,0x48,
                                            0x74,0x75,0x76,0x77,0x7D,0x7F,0x80,0x90,0x91,0x98,0x99,0xD0,0xD1,0xD3,0xD4,0xD5,0xD6,
                                            0xD8,0xD9,0xDA,0xE0,0xE1,0xE2,0xE3,0xE4,0xE8,0xF2,0xF3,0xF8,
                                            0xF9,0xFA}; /* F9h/FAh: 8051 RAM read/write (2026-12-14) */
            std::string list;
            unsigned unk = 0, total = 0;
            for (unsigned c = 0; c < 256; ++c) {
                bool k = (c >= 0xB0 && c <= 0xCF);
                char b[32];
                if (!st.sb_dsp_cmd_n[c]) continue;
                for (size_t i = 0; i < sizeof(known) && !k; ++i) k = known[i] == c;
                if (!k) unk++;
                total += st.sb_dsp_cmd_n[c];
                snprintf(b, sizeof(b), "%s%02Xh x%u%s", list.empty() ? "" : ", ", c, (unsigned)st.sb_dsp_cmd_n[c], k ? "" : " ?");
                list += b;
            }
            if (total)
                LOG_MSG("ISA8888: SB DSP commands from the game: %s; %u unknown to the bridge (marked ?)", list.c_str(), unk);
            if (st.sb_ring_arms)
                LOG_MSG("ISA8888: SB session: %u transfers started, %u time constant changes (no re-arm), %u DSP resets by the game while the ring was armed; "
                        "%u single-cycle transfers longer than the guest's looping 8237 buffer, %u started with the guest's channel masked",
                        (unsigned)st.sb_ses_starts, (unsigned)st.sb_rate_changes, (unsigned)st.sb_ses_resets,
                        (unsigned)st.sb_ses_sc_loop, (unsigned)st.sb_ses_masked_start);
        }
        if (st.sb_irq_card)
            LOG_MSG("ISA8888: SB card IRQs against the bridge's clock: estimate minus block end %+d to %+d bytes; %u seen after a stall or a held poll (position kept from the clock), "
                    "%u block ends found merged into one card IRQ (each one, the game got its own IRQ)",
                    (int)st.sb_irq_err_min, (int)st.sb_irq_err_max, (unsigned)st.sb_irq_late, (unsigned)st.sb_irq_merged);
        if (isa.cfg.sb_clock_steer && st.sb_ring_arms)
            LOG_MSG("ISA8888: SB clock steer: firmware rate %+d ppm against the nominal (last transfer), steering %+d ppm from %u fresh card IRQ pairs; %u block ends not counted as merged (the clock within a block + 5 ms)",
                    (int)st.sb_clock_model_ppm, (int)st.sb_clock_steer_ppm, (unsigned)st.sb_clock_steer_updates, (unsigned)st.sb_irq_merge_held);
        if (st.sb_irq_card > st.sb_irq_late)
            LOG_MSG("ISA8888: SB card IRQs seen fresh (%u, polled every tick since the last one): estimate minus block end %+d to %+d bytes (the clock's own error; the range above also holds IRQs seen late after a held poll)",
                    (unsigned)(st.sb_irq_card - st.sb_irq_late), (int)st.sb_irq_fresh_min, (int)st.sb_irq_fresh_max);
        if (isa.cfg.sb_self_ack)
            LOG_MSG("ISA8888: SB self ack: %u card IRQs acknowledged by the bridge, %u game 2xEh reads answered without the card",
                    (unsigned)st.sb_self_acks, (unsigned)st.sb_guest_acks_local);
        if (st.sb_holds || st.sb_card_stops)
            LOG_MSG("ISA8888: SB channel kept live on silence %u times (guest masked under a playing card); %u DSP resets by the bridge before a finish",
                    (unsigned)st.sb_holds, (unsigned)st.sb_card_stops);
        if (isa.cfg.card == ISA8888_CARD_SB && !isa.sim) {
            uint32_t bblocks = 0, breads = isa8888_win32_guard_count(&isa.be, &bblocks);
            LOG_MSG("ISA8888: SB rule 6: %u guard reads by the bridge (%u failed or slow), %u by the backend (%u failed or slow)",
                    (unsigned)st.sb_guard_reads, (unsigned)st.sb_guard_blocks, (unsigned)breads, (unsigned)bblocks);
        }
        if (isa.cfg.card == ISA8888_CARD_GUS && isa.cfg.gus_rule6_read)
            LOG_MSG("ISA8888: GUS rule 6 (gus read after write): %u reads of base+6 before DDMA arms (%u failed or slow); one more after the GF1 reset at exit, after this line",
                    (unsigned)st.gus_guard_reads, (unsigned)st.sb_guard_blocks);
        if (!isa.sim) {
            /* Part E: the driver's own checks (no bus cycle; older drivers: no line) */
            char dsafe[400];
            if (isa8888_win32_driver_safety(&isa.be, dsafe, sizeof(dsafe)) == 0) {
                LOG_MSG("ISA8888: driver checks: %s", dsafe);
                if (isa.trace) { std::string t = std::string("driver checks: ") + dsafe; trace_line(t.c_str()); }
            }
        }
        if (st.irq_polls)
            LOG_MSG("ISA8888: %u extra GUS IRQ status polls (gus irq poll us)", (unsigned)st.irq_polls);
        if (st.dram_pokes || st.dram_reads)
            LOG_MSG("ISA8888: GUS DRAM pokes %u, peeks %u (%u of bytes the guest had written), %u peeks gave a different value",
                    (unsigned)st.dram_pokes, (unsigned)st.dram_reads,
                    (unsigned)st.dram_reads_known, (unsigned)st.dram_read_mismatches);
        if (st.pio_uploads)
            LOG_MSG("ISA8888: %u GUS uploads by PIO (%llu bytes, %llu changed and written)",
                    (unsigned)st.pio_uploads, (unsigned long long)st.pio_bytes,
                    (unsigned long long)st.pio_written);
        if (st.batches)
            LOG_MSG("ISA8888: GUS port batches: %u calls, %llu port writes, %llu us in all", (unsigned)st.batches,
                    (unsigned long long)st.batch_ops, (unsigned long long)st.batch_us);
        if (st.gap_waits)
            LOG_MSG("ISA8888: GUS voice register gap: %u waits, %llu us in all", (unsigned)st.gap_waits,
                    (unsigned long long)st.gap_us);
        if (st.pio_verify_bad)
            LOG_MSG("ISA8888: %u GUS PIO verify mismatches", (unsigned)st.pio_verify_bad);
        {
            const unsigned long long n = st.port_reads + st.port_writes;
            LOG_MSG("ISA8888: port access time: %llu us total, %llu us average, %u us slowest",
                    (unsigned long long)st.io_us_total, n ? (unsigned long long)(st.io_us_total / n) : 0ull,
                    (unsigned)st.io_us_max);
        }
        isa8888_destroy(isa.br); /* finishes any armed channel first */
        isa.br = NULL;
    }
    if (isa.backend_open && isa.sim) {
        isa8888_sim_stats ss;
        isa8888_sim_get_stats(&isa.be, &ss);
        LOG_MSG("ISA8888: SIM card: %llu bytes played, %llu wanted with no channel, %u block IRQs, %u DSP commands, %u resets, %u mixer reads; %u host buffer writes (%llu bytes)",
                (unsigned long long)ss.played, (unsigned long long)ss.stalled, (unsigned)ss.irqs,
                (unsigned)ss.dsp_cmds, (unsigned)ss.resets, (unsigned)ss.mixer_reads,
                (unsigned)ss.dma_writes, (unsigned long long)ss.dma_write_bytes);
        LOG_MSG("ISA8888: SIM card against guest memory (a real SB + 8237): %llu bytes compared, %llu differed in %u runs (first at transfer byte %llu)",
                (unsigned long long)ss.compared, (unsigned long long)ss.mismatched, (unsigned)ss.mismatch_runs,
                (unsigned long long)ss.first_mismatch);
        if (ss.opl_addr_writes || ss.opl_data_writes || ss.opl_status_reads)
            LOG_MSG("ISA8888: SIM card OPL: %u register selects, %u data writes (%u to the timer registers), %u status reads; "
                    "data writes came in %u 1 ms slices, at most %u in one 1 ms slice, at most %u in one 10 ms slice",
                    (unsigned)ss.opl_addr_writes, (unsigned)ss.opl_data_writes, (unsigned)ss.opl_timer_writes, (unsigned)ss.opl_status_reads,
                    (unsigned)ss.opl_ticks, (unsigned)ss.opl_max_per_tick, (unsigned)ss.opl_max_per_10ms);
        LOG_MSG("ISA8888: SIM card speaker (SB 2.0 rule: D1h on, D3h and DSP reset off): %u D1h, %u D3h; %llu of %llu bytes played with the speaker OFF after the first D1h%s; %llu before it (detection transfers, silent on any SB 2.0)",
                (unsigned)ss.speaker_ons, (unsigned)ss.speaker_offs, (unsigned long long)ss.played_muted, (unsigned long long)ss.played,
                ss.played_muted ? " (silent on the PicoGUS)" : "", (unsigned long long)ss.played_muted_early);
        LOG_MSG("ISA8888: SIM card: %u card writes while it played, %u of them right after another card write with no read between (the wedge pattern)",
                (unsigned)ss.writes_playing, (unsigned)ss.ww_playing);
        if (isa.pe_n)
            LOG_MSG("ISA8888: SIM position: card byte minus the guest's 8237 position over %llu bytes: mean %+.1f, min %+lld, max %+lld; "
                    "|error| 64-127: %llu, 128-255: %llu, 256 or more: %llu (a game writing the next block sees stale data beyond its lead); %u injected emulator stalls, %llu bytes played in catch-up bursts not counted",
                    (unsigned long long)isa.pe_n, (double)isa.pe_sum / (double)isa.pe_n, (long long)isa.pe_min, (long long)isa.pe_max,
                    (unsigned long long)isa.pe_64, (unsigned long long)isa.pe_128, (unsigned long long)isa.pe_256, (unsigned)isa.stalls, (unsigned long long)isa.pe_burst);
        sim_off_end();
        if (isa.off_n)
            LOG_MSG("ISA8888: SIM ring offset: the card's byte k came from the bridge's transfer byte k%+lld..k%+lld (%llu bytes, %llu transfers); "
                    "within one transfer it moved at most %lld bytes (%llu transfers moved more than 2; %llu kept the offset of the transfer before, so only the others are listed above): a constant offset is latency, not wrong data",
                    (long long)isa.off_min, (long long)isa.off_max, (unsigned long long)isa.off_n, (unsigned long long)isa.off_xfers,
                    (long long)isa.off_moved_max, (unsigned long long)isa.off_moved, (unsigned long long)isa.off_same);
        if (isa.tap_used || isa.tap_miss)
            LOG_MSG("ISA8888: SIM reference from the bridge's 8237 tap (guest memory when the guest's 8237 passed each byte): %llu bytes; "
                    "%llu card bytes not compared (the guest's 8237 view had not reached them yet)",
                    (unsigned long long)isa.tap_used, (unsigned long long)isa.tap_miss);
        if (ss.held)
            LOG_MSG("ISA8888: SIM card (sim ack wait): %llu sample times (%.1f s) spent holding for an acknowledgement",
                    (unsigned long long)ss.held, (double)ss.held / 11111.0);
        isa8888_sim_close(&isa.be);
        isa.backend_open = false;
    }
    if (isa.backend_open) {
        isa8888_win32_close(&isa.be);
        isa.backend_open = false;
    }
    if (isa.trace) {
        trace_line("bridge stopped");
        fclose(isa.trace);
        isa.trace = NULL;
    }
}

/* 2026-12-13 (Scream Tracker 3 in the simulator: "E_Exit: Ran out of
   CacheBlocks"): DOSBox-X's E_Exit shows its message box, then calls exit(1),
   past the exit functions, so ISA8888_ShutDown never ran and a card session
   would have been left armed with the card in a transfer.  exit() still runs
   atexit handlers: this one stops the bridge the normal way (ring exit, DDMA
   finish).  After a normal shutdown isa.br is NULL and it does nothing.  While
   the message box is up the emulator is stopped and the card plays on from the
   ring (old data) until OK is pressed.  A crash or a kill runs no handler:
   dev_sb.ps1 then finds no "SB ring exit" line and writes the card-state marker. */
static bool isa8888_atexit_added = false;
static void isa8888_atexit(void) {
    if (!isa.br && !isa.backend_open) return;
    LOG_MSG("ISA8888: DOSBox-X is exiting past its exit functions (E_Exit or exit()): stopping the bridge from atexit");
    trace_line("atexit: DOSBox-X exiting past its exit functions; stopping the bridge");
    isa8888_close_bridge();
}

static void isa8888_start(Section *sec) {
    Section_prop *section = static_cast<Section_prop *>(sec);
    if (!section->Get_bool("enabled")) return;

    std::string card = section->Get_string("card");
    int kind = ISA8888_CARD_GENERIC;
    if (card == "gus") kind = ISA8888_CARD_GUS;
    else if (card == "sb") kind = ISA8888_CARD_SB;
    else if (card == "ne2k") kind = ISA8888_CARD_NE2K;
    else if (card != "generic") LOG_MSG("ISA8888: unknown card '%s', using generic", card.c_str());

    isa8888_config_defaults(&isa.cfg, kind);
    const unsigned base = (unsigned)section->Get_hex("base");
    if (base != 0) isa.cfg.base = (uint16_t)base;
    isa.cfg.irq = section->Get_int("irq");
    isa.cfg.dma = section->Get_int("dma");
    if (kind == ISA8888_CARD_NE2K) isa.cfg.dma = -1; /* PIO only */
    isa.cfg.ddma_rate = (uint32_t)section->Get_int("ddma rate");
    {
        const int poll = section->Get_int("status poll ms");
        isa.cfg.status_poll_ticks = poll > 0 ? (uint32_t)poll : 0;
    }
    isa.cfg.gus_pass_latches = section->Get_bool("gus pass latches") ? 1 : 0;
    isa.cfg.sb_ring = section->Get_bool("sb ring") ? 1 : 0;
    isa.cfg.sb_irq_time = section->Get_bool("sb irq from card") ? 0 : 1;
    isa.cfg.sb_mixer_restore = section->Get_bool("sb mixer restore") ? 1 : 0;
    isa.cfg.sb_clock_steer = section->Get_bool("sb clock steer") ? 1 : 0;
    isa.cfg.sb_mixer_0e_restore = section->Get_bool("sb mixer 0e restore") ? 1 : 0;
    isa.cfg.sb_lag_us = (uint32_t)section->Get_int("sb lag us");
    isa.cfg.sb_self_ack = section->Get_bool("sb self ack") ? 1 : 0;
    isa.cfg.sb_opl_card_status = section->Get_bool("sb opl status from card") ? 1 : 0;
    isa.cfg.sb_opl_all_writes = section->Get_bool("sb opl all writes") ? 1 : 0;
    isa.cfg.sb_opl_log = (uint32_t)section->Get_int("sb opl log");
    isa.cfg.sb_dsp_log = (uint32_t)section->Get_int("sb dsp log");
    {
        int fm = section->Get_int("sb mixer fm"), vo = section->Get_int("sb mixer voice");
        isa.cfg.sb_mixer_fm = (fm < 0 || fm > 255) ? 0u : (uint32_t)fm + 1u;
        isa.cfg.sb_mixer_voice = (vo < 0 || vo > 255) ? 0u : (uint32_t)vo + 1u;
    }
    isa.cfg.sb_opl_read_after_write = section->Get_bool("sb opl read after write") ? 1 : 0;
    isa.cfg.sb_read_after_write_dma = section->Get_bool("sb read after write during transfer") ? 1 : 0;
    isa.cfg.gus_raw_kick = section->Get_bool("gus raw kick") ? 1 : 0;
    isa.cfg.gus_rule6_read = section->Get_bool("gus read after write") ? 1 : 0;
    isa.cfg.gus_pio_word = section->Get_bool("gus pio word") ? 1 : 0;
    isa.cfg.gus_pio_dword = section->Get_bool("gus pio dword") ? 1 : 0;
    isa.cfg.gus_irq_trace = section->Get_bool("gus irq trace") ? 1 : 0;
    isa.cfg.gus_reg_gap_us = (uint32_t)section->Get_int("gus reg write gap us");
    {
        const int wm = section->Get_int("gus voice watch ms");
        isa.cfg.gus_watch_ms = wm > 0 ? (uint32_t)wm : 0;
    }
    isa.cfg.gus_pio_noskip = section->Get_bool("gus pio skip") ? 0 : 1;
    isa.cfg.gus_pio_verify = section->Get_bool("gus pio verify") ? 1 : 0;
    isa.cfg.gus_upload_ddma = std::string(section->Get_string("gus upload")) == "ddma" ? 1 : 0;
    isa.cfg.gus_batch_off = std::string(section->Get_string("gus batch")) == "off" ? 1 : 0;
    {
        const int pm = section->Get_int("gus dma poll ms");
        const int gm = section->Get_int("gus min dma gap ms");
        const int mu = section->Get_int("gus dma max uploads");
        isa.cfg.dma_poll_ms = pm > 0 ? (uint32_t)pm : 0;
        isa.cfg.dma_min_gap_ms = gm > 0 ? (uint32_t)gm : 0;
        isa.cfg.dma_max_uploads = mu > 0 ? (uint32_t)mu : 0;
    }
    const uint16_t alias = (uint16_t)section->Get_hex("alias");
    {
        std::string tf = section->Get_string("trace file");
        if (!tf.empty()) {
            isa.trace = fopen(tf.c_str(), "w");
            isa.trace_t0 = wall_ms();
            if (isa.trace == NULL)
                LOG_MSG("ISA8888: cannot open trace file '%s'", tf.c_str());
            else {
                trace_line("bridge starting (first column: real ms since start)");
                isa.trace_io = section->Get_bool("trace io");
                if (isa.trace_io) trace_line("trace io: every guest access, IRQ change, and guest CS:IP every 100 ms");
            }
        }
    }

    std::string ports = section->Get_string("ports");
    if (ports.empty()) {
        char tmp[64];
        if (kind == ISA8888_CARD_GUS)
            sprintf(tmp, "%x-%x,%x-%x", isa.cfg.base, isa.cfg.base + 0xF, isa.cfg.base + 0x100, isa.cfg.base + 0x107);
        else if (kind == ISA8888_CARD_SB)
            /* SB only.  AdLib on the card is opt-in: add 388-38b:8220 (the
               PicoGUS SB build's OPL at base+0..3, inside the proven SB
               window).  Never 388 + 8000: the IT8888's DDMA registers. */
            sprintf(tmp, "%x-%x", isa.cfg.base, isa.cfg.base + 0xF);
        else if (kind == ISA8888_CARD_NE2K)
            /* registers 00-0F, data port 10-17, reset port 18-1F */
            sprintf(tmp, "%x-%x", isa.cfg.base, isa.cfg.base + 0x1F);
        else
            tmp[0] = 0;
        ports = tmp;
    }
    if (isa8888_config_parse_ports(&isa.cfg, ports.c_str(), alias) != 0 || isa.cfg.n_ranges == 0) {
        LOG_MSG("ISA8888: bad or empty port list '%s', bridge not started", ports.c_str());
        return;
    }

    char err[400];   /* 2026-12-14: room for the busy / abandoned-arm messages */
    isa.sim = std::string(section->Get_string("backend")) == "sim";
    isa.cfg.sb_tap = isa.sim ? 1u : 0u; /* the oracle's reference: bytes as the guest's 8237 passed them */
    if (isa.sim) {
        /* No driver, no hardware: the simulated card in isa8888_backend_sim.c. */
        isa8888_sim_opts so;
        memset(&so, 0, sizeof(so));
        so.ppm = section->Get_int("sim ppm");
        std::string w = section->Get_string("sim wav");
        isa.sim_wav_p = w.empty() ? "" : w + "-played.wav";
        isa.sim_wav_i = w.empty() ? "" : w + "-ideal.wav";
        so.wav_played = isa.sim_wav_p.c_str();
        so.wav_ideal = isa.sim_wav_i.c_str();
        so.oracle = sim_oracle;
        so.on_mismatch = sim_mismatch;
        so.ack_wait = section->Get_bool("sim ack wait") ? 1 : 0;
        so.opl_status_low = section->Get_int("sim opl status") + 1;
        isa.stall_ms = (uint32_t)section->Get_int("sim stall ms");
        isa.stall_every_ms = (uint32_t)section->Get_int("sim stall every ms");
        if (kind != ISA8888_CARD_SB || isa8888_sim_open(&isa.be, &so) != 0) {
            LOG_MSG("ISA8888: backend=sim is for card=sb only. Bridge not started.");
            return;
        }
        isa.backend_open = true;
        trace_line("SIMULATED card (backend=sim): the it8888vdma driver is not opened");
        LOG_MSG("ISA8888: SIMULATED card (backend=sim, %d ppm): no driver, no hardware", so.ppm);
    } else {
#ifdef ISA8888_NO_DRIVER
    LOG_MSG("ISA8888: this is the simulator-only build (no driver code): only backend=sim works. Bridge not started.");
    return;
#endif
    trace_line(kind == ISA8888_CARD_NE2K ? "opening the it8888vdma driver (NE2000: no config cycles)" : "opening the it8888vdma driver");
    if ((kind == ISA8888_CARD_NE2K ? isa8888_win32_open_no_config(&isa.be, err, sizeof(err))
                                   : isa8888_win32_open(&isa.be, err, sizeof(err))) != 0) {
        LOG_MSG("ISA8888: %s. Bridge not started.", err);
        return;
    }
    isa.backend_open = true;
    }

    /* SB: only on the window layout proven on 2026-12-12 (dev_sb_setup.ps1):
       cfg58 E4000220 (power-on), cfg5C E3008340, cfg60 E4008220.  With 8220h
       in cfg58 and the power-on 5C/60 left enabled, one DSP read was followed
       by config completion timeouts, and the PC froze twice. */
    /* SB: every real port must be inside the proven SB window 8220-822F
       (cfg60).  The AdLib ports go there too: "388-38b:8220" (the PicoGUS SB
       build decodes OPL at its base +0..3).  The old default 388-38b:8788
       needs a window that has never been probed (2026-12-13). */
    if (kind == ISA8888_CARD_SB) {
        for (int i = 0; i < isa.cfg.n_ranges; ++i) {
            const isa8888_port_range &r = isa.cfg.ranges[i];
            const unsigned lo = r.host_first, hi = lo + (unsigned)(r.guest_last - r.guest_first);
            if (lo < 0x8220u || hi > 0x822Fu) {
                LOG_MSG("ISA8888: ports %03X-%03X map to real %04X-%04X, outside the proven SB window 8220-822F. "
                        "For AdLib use 388-38b:8220. Bridge not started.", r.guest_first, r.guest_last, lo, hi);
                if (isa.backend_open) {
                    if (isa.sim) isa8888_sim_close(&isa.be); else isa8888_win32_close(&isa.be);
                    isa.backend_open = false;
                }
                if (isa.trace) { trace_line("SB: port range outside 8220-822F, bridge not started"); trace_line("bridge stopped"); fclose(isa.trace); isa.trace = NULL; }
                return;
            }
        }
    }
    if (kind == ISA8888_CARD_SB && !isa.sim) {
        uint32_t c58 = 0, c5c = 0, c60 = 0;
        trace_line("SB: reading the IT8888 I/O windows (cfg58, 5C, 60)");
        const bool rd = isa8888_win32_cfg_read(&isa.be, 0x58, &c58) == 0 &&
                        isa8888_win32_cfg_read(&isa.be, 0x5C, &c5c) == 0 &&
                        isa8888_win32_cfg_read(&isa.be, 0x60, &c60) == 0;
        char msg[200];
        sprintf(msg, "SB: cfg58=%08X cfg5C=%08X cfg60=%08X", (unsigned)c58, (unsigned)c5c, (unsigned)c60);
        trace_line(msg);
        if (!rd || c58 == 0xFFFFFFFFu || c5c != 0xE3008340u || c60 != 0xE4008220u || c58 == 0xE4008220u) {
            LOG_MSG("ISA8888: %s is not the proven SB layout (cfg5C E3008340, cfg60 E4008220, 8220h not in cfg58). "
                    "Run dev_sb_setup.ps1 once after a full power-on. Bridge not started: no SB in this session.", msg + 4);
            trace_line("SB: window layout refused, bridge not started");
            isa8888_win32_close(&isa.be);
            isa.backend_open = false;
            if (isa.trace) { trace_line("bridge stopped"); fclose(isa.trace); isa.trace = NULL; }
            return;
        }
        /* Rule 6: after a card write, the backend reads base+0Ch (DSP
           write-buffer status) before any config or DDMA-window IOCTL. */
        for (int i = 0; i < isa.cfg.n_ranges; ++i) {
            const isa8888_port_range &r = isa.cfg.ranges[i];
            const unsigned gp = (unsigned)isa.cfg.base + 0x0Cu;
            if (gp >= r.guest_first && gp <= r.guest_last) {
                isa8888_win32_set_guard(&isa.be, (uint16_t)(r.host_first + (gp - r.guest_first)));
                sprintf(msg, "SB: rule 6 guard read port %04X", (unsigned)(r.host_first + (gp - r.guest_first)));
                trace_line(msg);
            }
        }
        /* 2026-12-14: the session ring keeps the proven arm path unless asked. */
        if (section->Get_bool("sb arm via driver")) {
            isa8888_win32_set_ring_via_driver(&isa.be, 1);
            LOG_MSG("ISA8888: sb arm via driver = true: the session ring uses the driver's auto-init flag if the driver has it (UNPROVEN on the card)");
            trace_line("SB: sb arm via driver = true (unproven driver auto-init path)");
        }
    }

    /* NE2000 (2026-12-14): no IT8888 config cycle at all, not even a read of
       cfg64: the first config cycle after NE2000 port I/O froze the whole PC
       twice (GET_INFO at this open, after the PROM/ARP tests).  The window
       (cfg64 = E5008300) is checked by dev_ne2k.ps1 through the boot marker
       dev_ne2k_prom.ps1 writes.  Ports: one 32-port range at the card base. */
    if (kind == ISA8888_CARD_NE2K && !isa.sim) {
        if (isa.cfg.n_ranges != 1 ||
            (unsigned)(isa.cfg.ranges[0].guest_last - isa.cfg.ranges[0].guest_first) != 0x1Fu ||
            isa.cfg.ranges[0].guest_first != (uint16_t)isa.cfg.base) {
            LOG_MSG("ISA8888: NE2000: the ports must be one 32-port range at the card base (leave 'ports' empty). Bridge not started.");
            isa8888_win32_close(&isa.be);
            isa.backend_open = false;
            if (isa.trace) { trace_line("NE2000: port range refused, bridge not started"); trace_line("bridge stopped"); fclose(isa.trace); isa.trace = NULL; }
            return;
        }
        trace_line("NE2000: driver open, no config cycle (window checked by the launcher's boot marker)");
    }

    isa8888_host host;
    memset(&host, 0, sizeof(host));
    host.raise_irq = host_raise_irq;
    host.lower_irq = host_lower_irq;
    host.dma_get = host_dma_get;
    host.dma_set = host_dma_set;
    host.mem_read = host_mem_read;
    host.log = host_log;

    trace_line("creating the bridge (allocates the DMA buffer if DMA is on)");
    isa.br = isa8888_create(&isa.cfg, &isa.be, &host);
    if (isa.br == NULL) {
        LOG_MSG("ISA8888: could not create the bridge");
        isa8888_stop();
        return;
    }

    /* Byte handlers: DOSBox-X splits word I/O into two byte accesses, low
       port first, which is what the 8-bit cards expect.  NE2000: byte and
       word handlers, so the data port gets real 16-bit cycles (rep insw);
       the bridge splits a word access to any other port itself. */
    const Bitu iomask = kind == ISA8888_CARD_NE2K ? (IO_MB | IO_MW) : IO_MB;
    for (int i = 0; i < isa.cfg.n_ranges; i++) {
        const isa8888_port_range &r = isa.cfg.ranges[i];
        const Bitu count = (Bitu)(r.guest_last - r.guest_first) + 1u;
        isa.rd[i].Install(r.guest_first, isa8888_port_read, iomask, count);
        isa.wr[i].Install(r.guest_first, isa8888_port_write, iomask, count);
        LOG_MSG("ISA8888: guest ports %03X-%03X -> real %04X-%04X",
                r.guest_first, r.guest_last, r.host_first, (unsigned)(r.host_first + count - 1));
    }
    isa.dead_reported = false;
    if (!isa8888_atexit_added) {
        atexit(isa8888_atexit);
        isa8888_atexit_added = true;
    }
    isa8888_hook_dma();
    TIMER_AddTickHandler(isa8888_tick_handler);
    isa.tick_added = true;
    isa.irq_poll_us = kind == ISA8888_CARD_GUS ? section->Get_int("gus irq poll us") :
                      kind == ISA8888_CARD_NE2K ? section->Get_int("ne2k irq poll us") : 0;
    if (isa.irq_poll_us > 0) {
        if (isa.irq_poll_us < 50) isa.irq_poll_us = 50;
        PIC_AddEvent(isa8888_poll_event, (double)isa.irq_poll_us / 1000.0);
        LOG_MSG("ISA8888: %s IRQ status also polled every %d us", kind == ISA8888_CARD_NE2K ? "NE2000" : "GUS", isa.irq_poll_us);
    }
    LOG_MSG("ISA8888: %s card at %03Xh, IRQ %d, DMA %d%s", card.c_str(), isa.cfg.base, isa.cfg.irq, isa.cfg.dma,
            kind == ISA8888_CARD_GUS && isa.cfg.dma >= 0 ? (isa8888_gus_uploads_ddma(isa.br) ?
            (isa.cfg.gus_rule6_read ? ", uploads by DDMA, read of base+6 after a card write before each arm (gus read after write)" : ", uploads by DDMA") :
            ", uploads by PIO") : kind == ISA8888_CARD_SB && isa.cfg.dma >= 0 ? (isa.cfg.sb_ring ?
            (isa.be.ddma_arm_ring ? ", session ring (armed once, after the first 40h)" : ", sb ring asked but this driver cannot: segments") :
            ", auto-init in segments") : "");
}

static void ISA8888_ShutDown(Section * /*sec*/) { isa8888_stop(); }



static void ISA8888_OnReset(Section * /*sec*/) {
    isa8888_stop();
    isa8888_start(control->GetSection("isa8888"));
}

void ISA8888_Init() {
    LOG(LOG_MISC, LOG_DEBUG)("Initializing ISA8888 passthrough");
    AddExitFunction(AddExitFunctionFuncPair(ISA8888_ShutDown), true);
    AddVMEventFunction(VM_EVENT_RESET, AddVMEventFunctionFuncPair(ISA8888_OnReset));
}

/* Called from DOSBOX_SetupConfigSections(). */
void ISA8888_AddConfigSection(void) {
    Section_prop *secprop = control->AddSection_prop("isa8888", &Null_Init, false);
    Prop_bool *Pbool;
    Prop_string *Pstring;
    Prop_hex *Phex;
    Prop_int *Pint;

    Pbool = secprop->Add_bool("enabled", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("Pass a real ISA card behind the ISA8888 (IT8888) bridge through to the guest.\n"
                    "Needs Windows and the it8888vdma driver. Turn off the emulated device that\n"
                    "uses the same ports (sbtype=none, gus=false, oplmode=none).");

    const char *cards[] = { "generic", "gus", "sb", "ne2k", 0 };
    Pstring = secprop->Add_string("card", Property::Changeable::OnlyAtStart, "generic");
    Pstring->Set_values(cards);
    Pstring->Set_help("What the card is:\n"
                      "  generic  port I/O only (AdLib/OPL, MPU-401 output, card setup tools)\n"
                      "  gus      Gravis Ultrasound / PicoGUS in GUS mode: ports, IRQ, DMA sample upload\n"
                      "  sb       Sound Blaster / PicoGUS in SB mode: ports, IRQ, 8-bit DMA playback\n"
                      "  ne2k     NE2000 Ethernet card: ports (16-bit data port), IRQ from the polled ISR;\n"
                      "           set [ne2000] ne2000=false, base=300, irq=3 (the packet driver's IRQ)");

    Phex = secprop->Add_hex("base", Property::Changeable::OnlyAtStart, 0);
    Phex->Set_help("Base port the guest uses for the card (0 = 240 for gus, 220 for sb, 300 for ne2k).");

    Pint = secprop->Add_int("irq", Property::Changeable::OnlyAtStart, 5);
    Pint->Set_help("IRQ raised in the guest for the card (-1 = none).");

    Pint = secprop->Add_int("dma", Property::Changeable::OnlyAtStart, 1);
    Pint->Set_help("8-bit DMA channel the card is jumpered/configured for: 1 or 3 (-1 = no DMA).\n"
                   "Only a channel the card really drives may be used.");

    Pstring = secprop->Add_string("ports", Property::Changeable::OnlyAtStart, "");
    Pstring->Set_help("Guest ports to pass through, hex, e.g. 220-22f,388-38b:8220.\n"
                      "Each range goes to guest port + alias, or to the real port given after ':'\n"
                      "(388-38b:8220 sends AdLib 388h-38Bh to real 8220h-8223h, the PicoGUS SB build's\n"
                      "OPL at its base+0..3). Real ports 8380-83FF are reserved for the IT8888's own\n"
                      "DDMA registers; a range that lands there is refused. In SB mode every real port\n"
                      "must be inside the proven window 8220-822F.\n"
                      "Empty = the usual ports for the card type (gus: base-base+f,base+100-base+107;\n"
                      "sb: base-base+f, no AdLib: DOSBox-X's own OPL keeps 388h).");

    Phex = secprop->Add_hex("alias", Property::Changeable::OnlyAtStart, 0x8000);
    Phex->Set_help("Added to a guest port to get the real port (the high alias window the\n"
                   "bridges forward to the IT8888; 8000 with the standard it8888ctl setup).");

    Pint = secprop->Add_int("ddma rate", Property::Changeable::OnlyAtStart, 120000);
    Pint->Set_help("DDMA throughput in bytes per second used to time GUS uploads. The bridge stays\n"
                   "off the ISA bus until an upload would end at this rate, then polls for TC every\n"
                   "10 ms. Keep it at or above the real rate (110-120 KB/s measured).");

    Pbool = secprop->Add_bool("sb arm via driver", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("sb ring: arm the session ring with the driver's 8237 auto-init flag (driver feature 08h)\n"
                    "instead of the proven path (arm masked, one config read, the mode register write with\n"
                    "auto-init added, start). false (default) = the proven path on every driver. true is\n"
                    "for testing once 'sb-step-test 7 mode=autoinit via=driver' has passed on the card.");

    Pbool = secprop->Add_bool("sb ring", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("SB DMA playback by a session ring (default): the IT8888 channel is armed ONCE, right after\n"
                    "the game's first DSP 40h time constant has reached the card (the point every clean hardware\n"
                    "run armed at), as an 8237 auto-init ring over a fixed 32 KB host buffer, and is finished only\n"
                    "when DOSBox-X lets go of the card. No DDMA call in between: the game's single-cycle and\n"
                    "auto-init data is written into the ring ahead of the card. A game that plays without a 40h\n"
                    "first gets the arm at its start command (a 'late arm', logged). Off: the older segments\n"
                    "(finish + arm per segment, behind the rule 6 guard and the finish gate).");
    {
        const char *backends[] = { "driver", "sim", 0 };
        Pstring = secprop->Add_string("backend", Property::Changeable::OnlyAtStart, "driver");
        Pstring->Set_values(backends);
        Pstring->Set_help("driver  the real card through the it8888vdma driver (default)\n"
                          "sim     a simulated SB card (card=sb only): the driver is never opened and no\n"
                          "        port is touched. For testing the bridge with a game, no hardware.");
    }
    Pint = secprop->Add_int("sb lag us", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("sb ring, auto-init: the card plays the game's data this many us after the game's 8237\n"
                   "position says (at most one block; 11520 = one 128-byte block at 11111 Hz). For games that\n"
                   "refill just ahead of the play position, against the emulator being paused.\n"
                   "0 = none (default).");
    Pint = secprop->Add_int("sb mixer fm", Property::Changeable::OnlyAtStart, -1);
    Pint->Set_help("sb: write the card's mixer register 26h (FM / OPL volume, high nibble left, low right) once,\n"
                   "at the game's first SB access, card idle. -1 = leave it (default). 255 = FFh, the loudest.");
    Pint = secprop->Add_int("sb mixer voice", Property::Changeable::OnlyAtStart, -1);
    Pint->Set_help("sb: the same for mixer register 04h (voice / digital sound volume). -1 = leave it (default).");
    Pint = secprop->Add_int("sb dsp log", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("Card sb: log the game's first N DSP commands (with arguments) and DSP resets, with the session ring's state (0 = none).");
    Pint = secprop->Add_int("sb opl log", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("sb, AdLib on the card: log the first N OPL data writes of the game (register, value, and\n"
                   "whether the bridge skipped it as unchanged). 0 = none (default).");
    Pbool = secprop->Add_bool("sb opl all writes", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("sb, AdLib on the card: send every OPL write as the game makes it. Off (default): skip a data\n"
                    "write of the value the register already holds (timer and test registers always go) and a register\n"
                    "select the card already has. A card write while the SB plays can wedge the IT8888 (2026-12-13).");
    Pbool = secprop->Add_bool("sb opl read after write", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("sb, AdLib on the card: send each OPL write as select, read of base+0 (OPL status), data, read of\n"
                    "base+0: the pattern that ran 600 000 times during SB DMA with no wedge (2026-12-13). The select is\n"
                    "then sent with every data write; an unchanged data value still skips the whole pair.");
    Pbool = secprop->Add_bool("sb read after write during transfer", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("sb: follow every other card write made while the card is in a transfer (the game's DSP and mixer\n"
                    "writes, the bridge's stop at exit) with a read of base+0, so no two card writes come back to back.");
    Pbool = secprop->Add_bool("sb opl status from card", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("sb, AdLib on the card (ports with 388-38b:8220): send every 388h status read to the card.\n"
                    "Off: the first read and reads while the game runs an OPL timer (AdLib detection) go to the card;\n"
                    "otherwise the bridge answers the card's timers-off status learned from that first read. Doom reads the status ~24 times per register write.");
    Pbool = secprop->Add_bool("sb self ack", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("sb ring: the bridge acknowledges the card's block IRQ (2xEh) as soon as it sees it, and\n"
                    "answers the game's own 2xEh reads during a transfer itself. For a card that waits for\n"
                    "the acknowledgement before its next block. Off by default (not yet tried on hardware).");
    Pbool = secprop->Add_bool("sim ack wait", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("backend=sim: the simulated card holds its next auto-init block until its IRQ is\n"
                    "acknowledged (2xEh read). A model to test, not a measured behaviour.");
    Pint = secprop->Add_int("sim opl status", Property::Changeable::OnlyAtStart, 6);
    Pint->Set_help("backend=sim: the OPL status the simulated card answers with no timer running: 6 (06h, the\n"
                   "OPL2 build, default) or 0 (00h, what the owner's picogus-sb-dbopl3 card answers: OPL3).");
    Pint = secprop->Add_int("sim stall ms", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("backend=sim: every 'sim stall every ms' of real time the emulator stops this long\n"
                   "while the simulated card plays on (Windows descheduling DOSBox-X). 0 = off.");
    Pint = secprop->Add_int("sim stall every ms", Property::Changeable::OnlyAtStart, 2000);
    Pint->Set_help("backend=sim: period of the injected emulator stalls.");
    Pint = secprop->Add_int("sim ppm", Property::Changeable::OnlyAtStart, -932);
    Pint->Set_help("backend=sim: the simulated card's clock against the host (the real card measured -932).");
    Pstring = secprop->Add_string("sim wav", Property::Changeable::OnlyAtStart, "");
    Pstring->Set_help("backend=sim: write <this>-played.wav (what the card played) and <this>-ideal.wav (what a\n"
                      "real SB + 8237 would have played from guest memory at the same moments). Empty = none.");
    Pbool = secprop->Add_bool("sb irq from card", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("sb ring: time the game's IRQs by the card's own block-end IRQ (mixer 82h bit 0, read\n"
                    "only near each expected block end; the game's mixer index is put back). Off: from the\n"
                    "host clock alone (the card runs about 0.1% slow).");
    Pbool = secprop->Add_bool("sb mixer restore", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("sb ring (default on since 2026-12-14; proven on the card: Duke3D, ROTT, tool stage): after each game access to the mixer data\n"
                    "port while the card is in a transfer, write the card's mixer index back to 82h (then the\n"
                    "usual read of base+0), so the block-end IRQs keep coming from the card. A bridge card\n"
                    "write during a transfer. Off: polls stop until the card is idle; IRQs from the clock.");

    Pbool = secprop->Add_bool("sb clock steer", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("sb ring (2026-12-14, NOT YET RUN ON THE CARD): the bridge's position clock runs at the PicoGUS\n"
                    "firmware's rate for the time constant (its 44.1 kHz resampler, x2 per frame in SB Pro stereo),\n"
                    "steered from fresh card IRQs (at most +-0.5 %), and a block end counts as merged only when\n"
                    "the clock is more than a block plus 5 ms past it. Off: the nominal 1e6/(256-tc) (A/B).");

    Pbool = secprop->Add_bool("sb mixer 0e restore", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("sb ring (2026-12-14, NOT YET RUN ON THE CARD): at exit, after the finish with the card idle, put\n"
                    "mixer 0Eh back to mono when the game set SB Pro stereo (a DSP reset does not clear it; a later\n"
                    "mono program would play on a card left in stereo). Each write followed by a read.");

    Pint = secprop->Add_int("gus dma poll ms", Property::Changeable::OnlyAtStart, 1);
    Pint->Set_help("GUS upload: after the expected transfer time, read reg 41h for TC every this many ms.");

    Pint = secprop->Add_int("gus min dma gap ms", Property::Changeable::OnlyAtStart, 2);
    Pint->Set_help("GUS upload: least real time between finishing one DDMA transfer and arming the next.");

    Pint = secprop->Add_int("gus dma max uploads", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("GUS: stop arming DDMA after this many uploads (0 = no limit). Later kicks get a fake TC\n"
                   "and no data, so a test can be bounded.");

    {
        const char *uploads[] = { "pio", "ddma", 0 };
        Pstring = secprop->Add_string("gus upload", Property::Changeable::OnlyAtStart, "ddma");
        Pstring->Set_values(uploads);
        Pstring->Set_help("How a GUS DMA upload reaches the card's DRAM:\n"
                          "  ddma  real IT8888 DDMA (default; proven 2026-12-12). Needs an it8888vdma that reports\n"
                          "        DDMA config settle; otherwise, and after any failed upload, the bridge uses pio.\n"
                          "  pio   the CPU writes it byte by byte, never arms DMA");
    }

    {
        const char *batch[] = { "auto", "off", 0 };
        Pstring = secprop->Add_string("gus batch", Property::Changeable::OnlyAtStart, "auto");
        Pstring->Set_values(batch);
        Pstring->Set_help("GUS PIO uploads as batches of port writes, one driver call per batch:\n"
                          "  auto  when the installed it8888vdma has PORT_BATCH (else one call per write)\n"
                          "  off   always one driver call per port write");
    }

    Pbool = secprop->Add_bool("gus pio word", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("GUS PIO: set the DRAM address with one 16-bit write instead of two byte writes\n"
                    "(2 instead of 3 driver calls per changed byte). Relies on the IT8888 splitting a\n"
                    "16-bit I/O write for the 8-bit card. Default on: proven on 2026-12-11\n"
                    "(Doom at 96% speed, 6.7 ms per 512-byte upload, clean sound).");

    Pbool = secprop->Add_bool("gus pio dword", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("GUS PIO: write each changed byte with ONE 32-bit write to base+104h (address\n"
                    "low, address high, a filler byte to 106h, the data byte to 107h) instead of a\n"
                    "16-bit address write plus a data write: one bus round trip per byte instead of two.\n"
                    "Relies on the IT8888 splitting a 32-bit I/O write low byte first. Default on:\n"
                    "io-timing on 2026-12-11 read the byte back correctly, 9.5 instead of 15 us per byte.\n"
                    "Off: the gus pio word path.");

    Pint = secprop->Add_int("gus reg write gap us", Property::Changeable::OnlyAtStart, 50);
    Pint->SetMinMax(0, 2000);
    Pint->Set_help("GUS: minimum real time in microseconds after the game writes a voice register\n"
                   "(00h-0Dh) before its next GF1 register write. The PicoGUS misses voice stops\n"
                   "written in a burst (droning notes). 0 = off.");

    Pbool = secprop->Add_bool("gus pio skip", Property::Changeable::OnlyAtStart, true);
    Pbool->Set_help("GUS PIO: skip bytes the card already holds (the bridge keeps a copy of what it wrote).");

    Pbool = secprop->Add_bool("gus pio verify", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("GUS PIO: read 3 bytes of every upload of 512 bytes or less back from the card and\n"
                    "warn if they differ.");

    Pbool = secprop->Add_bool("gus irq trace", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("Write every GUS IRQ raise/lower (with the status port value), every read of\n"
                    "GF1 reg 8Fh and every timer control write to the trace file.");

    Pbool = secprop->Add_bool("gus pass latches", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("GUS: send the game's IRQ/DMA latch writes (base+0Bh) to the card. Off (default): the\n"
                    "card keeps its own IRQ/DMA setup, as in the proven it8888ctl tests.");

    Pbool = secprop->Add_bool("gus read after write", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("GUS: after a card write, read base+6 (IRQ status, no side effect) before the next DDMA arm, and\n"
                    "once more after the GF1 reset at exit, so the driver's rule 6 check sees a read. No wait after\n"
                    "the read. Off (default): as in the clean 2026-12-13 23:42 run (one rule 6 'no read' per upload).");
    Pbool = secprop->Add_bool("gus raw kick", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("GUS: send the game's DMA start value unchanged. Off (default): the DMA rate bits and\n"
                    "DMA IRQ enable are cleared on the card (fastest rate, like the proven 01h kick).");
    Pbool = secprop->Add_bool("trace io", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("With a trace file: write every guest port access, every guest IRQ raise/lower, and\n"
                    "every 100 ms the guest's CS:IP and BIOS tick count to it (not committed per line).");

    Pstring = secprop->Add_string("trace file", Property::Changeable::OnlyAtStart, "");
    Pstring->Set_help("Write every bridge message and each DMA step to this file, flushed to disk\n"
                      "line by line, so it survives a hard freeze. Empty = off.");

    Pint = secprop->Add_int("gus voice watch ms", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("GUS: every this many ms (real time), read the card position of each voice left running\n"
                   "with rollover and no loop, and log any that ran over 1 KB past its end. 0 (default) = off.");

    Pint = secprop->Add_int("gus irq poll us", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("GUS: also read the card's IRQ status every this many us of emulated time (min 50),\n"
                   "so a voice IRQ reaches the game sooner. 0 (default) = only the 'status poll ms' poll.");

    Pint = secprop->Add_int("status poll ms", Property::Changeable::OnlyAtStart, 2);
    Pint->Set_help("GUS: read the card's IRQ status port every this many ms of emulated time.\n"
                   "Each read is a round trip through the driver; 1 can starve the emulator.");
    Pint = secprop->Add_int("ne2k irq poll us", Property::Changeable::OnlyAtStart, 0);
    Pint->Set_help("card=ne2k: also read the 8390 ISR every this many us of emulated time, between\n"
                   "the 1 ms status polls, so a received frame reaches the packet driver sooner (0 = off).");
}

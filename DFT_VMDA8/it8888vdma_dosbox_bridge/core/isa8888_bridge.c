/*
 * isa8888_bridge core.  See isa8888_bridge.h and ../README.md.
 *
 * Bring-up rules from DDMA_PROVEN_2026-12-01.md that this file enforces:
 *
 *  1. Nothing here ever reads the IT8888 DDMA slave window or its config
 *     space.  Completion is detected on the ISA device (GF1 reg 41h) or
 *     predicted from the DSP sample rate.
 *  2. The moment a transfer is known to be complete the very next bridge
 *     access is ddma_finish (mask + master clear, posted writes).
 *  3. A DDMA channel is only ever unmasked for the one channel the card is
 *     configured on, and only 1 or 3 (the channels with a DREQ source).
 *  4. If the IT8888 stops answering after a finish the bridge goes dead and
 *     refuses every further access until the emulator is restarted.
 *  5. (SB, 2026-12-12) Never leave the card's channel masked while the card
 *     may still be asking for a byte.  PicoGUS v4.1.1: D0h and a DSP reset
 *     keep the request the card's DMA state machine already holds (DREQ
 *     stays high until one more DACK); a finish under a playing card leaves
 *     that DREQ pending, and the next command after such a stop froze
 *     (sb-step-test 7 16:27:36 -> 16:28:12).  So: stop the card while the
 *     channel is live (guest DAh + last block, D0h, DSP reset), give the live
 *     channel SB_DRQ_SETTLE_US to serve the last request, then finish; while
 *     the guest has its channel masked, keep the real one live on silence.
 *     A finish immediately followed by a re-arm (segment boundary) is the
 *     proven exception: the card waits a few ms, then is served.
 */
#include "isa8888_bridge.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 8237 state the stream mapping was built from at arm time. */
typedef struct stream_map {
  uint32_t page_base;
  uint16_t start_addr;
  uint32_t rem0;      /* bytes left before the first terminal count */
  uint16_t base_addr;
  uint32_t base_len;
  int autoinit;
} stream_map;

typedef struct sb_run {
  int active;
  int autoinit;      /* DSP auto-init: IRQ every block, never stops */
  int exit_auto;     /* 0xDA seen: stop at the next block boundary */
  int silence;       /* DSP 0x80: no DMA, just an IRQ after the duration */
  int paused;        /* DSP 0xD0 */
  int wait_unmask;   /* 8237 channel is masked, arm when it is unmasked */
  uint32_t block;    /* bytes per IRQ */
  uint32_t rate;     /* DMA bytes per second */
  uint32_t into_block; /* bytes of the current block already played */
  /* current DDMA segment */
  uint32_t seg_len;  /* bytes until the planned end of this segment */
  uint32_t armed_len;/* bytes actually armed (seg_len + slack) */
  uint32_t reported; /* bytes of this segment already applied to the 8237 */
  uint64_t t0;       /* host time the segment started */
  stream_map map;
  int ring;          /* armed as an 8237 auto-init ring (cfg.sb_ring) */
  uint32_t ring_len; /* = the guest's auto-init buffer length */
  /* rule 5 */
  int hold;          /* real channel live on silence: guest's channel masked */
  int hold_ring;     /* ... as an auto-init ring (else a re-armed segment) */
  uint32_t hold_len;
  uint64_t hold_t0;
  int stopping;      /* DAh: last block crossed; finish at stop_at */
  uint64_t stop_at;
} sb_run;

struct isa8888_bridge {
  isa8888_config cfg;
  isa8888_backend be;
  isa8888_host host;
  isa8888_stats stats;

  int dead;
  int dma_ok;
  int armed;
  uint32_t buf_size;
  uint8_t *shadow;  /* copy of what is in the host DMA buffer */
  uint8_t *scratch;
  unsigned warned;  /* bit per one-shot warning */

  /* GUS */
  uint8_t gus_reg;
  uint8_t gus_mixctl;
  const char *skip_why;    /* reason of the last logged skip (repeats are counted, not logged) */
  uint32_t skip_repeats;   /* skips with that reason since it was logged */
  uint8_t gus_tc_latch;   /* TC seen by the bridge, not yet read by the guest */
  uint8_t gus_irq_latch;  /* DMA TC IRQ pending for the guest */
  uint8_t gus_kick_pending;
  uint8_t gus_kick_val;
  uint8_t gus_irq_level;
  uint32_t gus_poll_phase; /* ticks since the last status-port read */
  uint64_t t_last_finish;  /* host us when the last DDMA finish returned (0 = none) */
  uint32_t gus_uploads;    /* GUS uploads armed so far */
  uint16_t gus_r42, gus_r43, gus_r44; /* guest's DMA start / DRAM address regs */
  uint8_t gus_serviced;     /* guest touched the IRQ sources since the last raise */
  uint8_t gus_voice;        /* guest's voice select (2x2), for the IRQ trace */
  uint64_t gus_vtrace_t;     /* real time of the last traced voice control write */
  uint8_t gus_wlo, gus_rlo;  /* irq trace: last data-low byte written / read (16-bit regs) */
  uint8_t gus_lo_pending;    /* the guest wrote 3x4 and not yet 3x5 */
  uint16_t gus_vr[32][14];   /* last value the guest wrote to each voice register 00-0D */
  uint64_t gus_watch_t;      /* voice watch: real time of the last sample */
  uint32_t gus_watch_logged;
  uint64_t gus_vwrite_t;     /* real time of the last voice register execute */
  isa8888_port_op *bq;       /* queued port writes (GUS PIO batching) */
  unsigned bq_n;
  int batching;              /* raw writes go to bq, not straight to the bus */
  uint8_t card41;           /* what the card's reg 41h holds, as far as we know */
  uint8_t *dram_shadow;     /* PIO mode: GUS DRAM bytes the bridge wrote */
  uint8_t *dram_valid;      /* bit per DRAM byte: shadow is current */
  uint8_t *gv;              /* GUS DRAM read check: what the guest put in DRAM */
  uint8_t *gv_valid;        /* bit per DRAM byte: gv is known */
  uint8_t *gv_dma;          /* bit per DRAM byte: gv came from an upload (else a poke) */
  uint32_t gv_logged;       /* sizing lines logged so far */
  uint32_t gv_bad_logged;   /* mismatch lines logged so far */
  uint32_t gv_up_addr, gv_up_n; /* the last upload's DRAM range */

  /* SB */
  uint8_t dsp_cmd;
  uint8_t dsp_args[4];
  uint8_t dsp_need, dsp_have;
  uint8_t dsp_in_cmd;
  uint8_t dsp_highspeed;
  uint8_t dsp_reset_high;
  uint8_t sb_just_started; /* a run began during the current DSP write */
  uint8_t in_card_stop;    /* sb_card_stop running (no recursion from io_time) */
  uint8_t r6_wpend;        /* SB: the last card access was a write (rule 6) */
  uint8_t r6_block;        /* SB: a guard read failed: no more DDMA IOCTLs */
  uint64_t t_reset_hi;     /* host us when the guest's DSP reset 1 reached the card */
  uint32_t sb_tc_rate;   /* bytes/s from time constant (0x40) */
  uint32_t sb16_rate;    /* samples/s from 0x41 */
  uint32_t sb_block;     /* bytes, from 0x48 */
  sb_run run;
};

enum {
  WARN_GUS_READBACK = 1u << 0,
  WARN_DMA16 = 1u << 1,
  WARN_DIR = 1u << 2,
  WARN_SB_RECORD = 1u << 3,
  WARN_SB_16BIT = 1u << 4,
  WARN_NO_DMA = 1u << 5,
  WARN_UNMAPPED = 1u << 6
};

/* ------------------------------------------------------------------ misc */

static void logf_(isa8888_bridge *br, int level, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  if (!br->host.log)
    return;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  br->host.log(br->host.ctx, level, buf);
}

static void warn_once(isa8888_bridge *br, unsigned bit, const char *msg) {
  if (br->warned & bit)
    return;
  br->warned |= bit;
  logf_(br, ISA8888_LOG_WARN, "%s", msg);
}

static int map_port(const isa8888_bridge *br, uint16_t port, uint16_t *hostp) {
  int i;
  for (i = 0; i < br->cfg.n_ranges; ++i) {
    const isa8888_port_range *r = &br->cfg.ranges[i];
    if (port >= r->guest_first && port <= r->guest_last) {
      if (hostp)
        *hostp = (uint16_t)(r->host_first + (port - r->guest_first));
      return 1;
    }
  }
  return 0;
}

static void ddma_finish(isa8888_bridge *br);
static void sb_card_stop(isa8888_bridge *br, const char *why);

static void io_time(isa8888_bridge *br, uint64_t t0) {
  uint64_t dt = br->be.now_us(br->be.ctx) - t0;
  br->stats.io_us_total += dt;
  if (dt > br->stats.io_us_max)
    br->stats.io_us_max = (uint32_t)(dt > 0xFFFFFFFFu ? 0xFFFFFFFFu : dt);
  if (br->cfg.slow_stop_us && dt >= br->cfg.slow_stop_us && !br->dead) {
    logf_(br, ISA8888_LOG_ERROR,
          "a card port access took %u us (limit %u): stopping the bridge before "
          "the IT8888 hangs. No more card access; the guest hears silence. "
          "Close DOSBox-X and reboot before using the card again.",
          (unsigned)dt, (unsigned)br->cfg.slow_stop_us);
    /* Rule 5: one attempt to stop a playing card while its channel is live
       (two timed writes; a slow one ends the attempt), then finish. */
    if (!br->in_card_stop && br->cfg.card == ISA8888_CARD_SB && br->armed &&
        br->run.active && !br->run.silence)
      sb_card_stop(br, "slow-access stop");
    ddma_finish(br);
    br->run.active = 0;
    br->dead = 1;
  }
}

/* Send the queued writes in one backend call, in order. */
static void bq_flush(isa8888_bridge *br) {
  uint64_t t0;
  int rc;
  if (!br->bq_n)
    return;
  t0 = br->be.now_us(br->be.ctx);
  rc = br->be.port_batch(br->be.ctx, br->bq, br->bq_n);
  if (br->cfg.card == ISA8888_CARD_SB)
    br->r6_wpend = 1;
  {
    uint64_t dt = br->be.now_us(br->be.ctx) - t0;
    br->stats.batch_us += dt;
  }
  io_time(br, t0);
  if (rc == 0) {
    br->stats.port_writes += br->bq_n;
    br->stats.batches++;
    br->stats.batch_ops += br->bq_n;
  } else {
    warn_once(br, 0x4000u, "GUS port batch failed: the writes in it may not have reached the card");
  }
  br->bq_n = 0;
}

static void bq_add(isa8888_bridge *br, uint16_t hp, uint8_t width, uint32_t v) {
  isa8888_port_op *o = &br->bq[br->bq_n++];
  o->port = hp;
  o->width = width;
  o->reserved = 0;
  o->value = v;
  if (br->bq_n >= ISA8888_BATCH_MAX)
    bq_flush(br);
}

static void batch_begin(isa8888_bridge *br) {
  br->batching = br->bq != NULL;
}

static void batch_end(isa8888_bridge *br) {
  if (br->batching)
    bq_flush(br);
  br->batching = 0;
}

static uint8_t raw_read(isa8888_bridge *br, uint16_t guest_port) {
  uint16_t hp;
  uint8_t v = 0xFF;
  uint64_t t0;
  int rc;
  if (br->dead || !map_port(br, guest_port, &hp))
    return 0xFF;
  if (br->batching)
    bq_flush(br); /* reads see every write queued before them */
  t0 = br->be.now_us(br->be.ctx);
  rc = br->be.port_read(br->be.ctx, hp, &v);
  if (rc == 0)
    br->r6_wpend = 0;
  io_time(br, t0);
  if (rc != 0)
    return 0xFF;
  br->stats.port_reads++;
  return v;
}

static void raw_write(isa8888_bridge *br, uint16_t guest_port, uint8_t val) {
  uint16_t hp;
  uint64_t t0;
  int rc;
  if (br->dead || !map_port(br, guest_port, &hp))
    return;
  if (br->batching) {
    bq_add(br, hp, 1, val);
    return;
  }
  t0 = br->be.now_us(br->be.ctx);
  rc = br->be.port_write(br->be.ctx, hp, val);
  if (br->cfg.card == ISA8888_CARD_SB)
    br->r6_wpend = 1; /* set even when the call failed: the cycle may have run */
  io_time(br, t0);
  if (rc == 0)
    br->stats.port_writes++;
}

static void irq_raise(isa8888_bridge *br) {
  if (br->cfg.irq < 0 || !br->host.raise_irq)
    return;
  br->stats.irqs_raised++;
  br->host.raise_irq(br->host.ctx, (unsigned)br->cfg.irq);
}

static void irq_lower(isa8888_bridge *br) {
  if (br->cfg.irq < 0 || !br->host.lower_irq)
    return;
  br->host.lower_irq(br->host.ctx, (unsigned)br->cfg.irq);
}

/* Rule 6 (2026-12-12, it8888ctl port-cfg-probe, boots 17:27-18:30): in SB
   mode a config cycle or DDMA-window access must never be the next bus cycle
   after a card write.  Write to 22Ch then config: 3 of 3 wedged the IT8888 and
   the IT8893 (root port non-fatal error; 100 ms of waiting did not clear it);
   write, one card read, then config: 12 of 12 clean.  So before every DDMA
   IOCTL (arm, ring arm, finish: each makes the driver do a config read and
   window writes) and when the bridge lets go of the card, a pending write is
   followed by one timed read of base+0Ch (DSP write-buffer status: no side
   effect in the PicoGUS v4.1.1 firmware; base+0Eh would acknowledge the
   guest's 8-bit IRQ).  A failed or slow guard read (slow stop limit, or 20 ms
   when that is 0) blocks every later DDMA IOCTL: the bridge goes dead with the
   channel as it is, and the log says to reboot.  GUS mode is unchanged.
   Returns 0 when the IOCTL may go ahead. */
static int r6_guard(isa8888_bridge *br, const char *why) {
  uint16_t hp;
  uint8_t v = 0xFF;
  uint64_t t0, dt, lim;
  int rc;
#ifdef ISA8888_NO_RULE6 /* tests only: show the wedge model catches the old bridge */
  return 0;
#endif
  if (br->cfg.card != ISA8888_CARD_SB)
    return 0;
  if (br->r6_block)
    return -1;
  if (br->batching)
    bq_flush(br);
  if (!br->r6_wpend)
    return 0;
  if (!map_port(br, (uint16_t)(br->cfg.base + 0x0C), &hp)) {
    br->r6_block = 1;
    br->stats.sb_guard_blocks++;
    logf_(br, ISA8888_LOG_ERROR, "rule 6: base+0Ch is not mapped, so no guard read is "
          "possible before %s: no more DDMA calls (reboot before using the card again)", why);
    br->dead = 1;
    return -1;
  }
  lim = br->cfg.slow_stop_us ? br->cfg.slow_stop_us : 20000u;
  t0 = br->be.now_us(br->be.ctx);
  rc = br->be.port_read(br->be.ctx, hp, &v);
  dt = br->be.now_us(br->be.ctx) - t0;
  br->stats.sb_guard_reads++;
  br->stats.io_us_total += dt;
  if (dt > br->stats.io_us_max)
    br->stats.io_us_max = (uint32_t)(dt > 0xFFFFFFFFu ? 0xFFFFFFFFu : dt);
  if (rc != 0 || dt >= lim) {
    br->r6_block = 1;
    br->stats.sb_guard_blocks++;
    logf_(br, ISA8888_LOG_ERROR, "rule 6: the guard read of %04X before %s %s (%u us): "
          "no more DDMA calls and no more card access; the channel is left as it is. "
          "Close DOSBox-X and power the PC off before using the card again.",
          hp, why, rc ? "failed" : "was slow", (unsigned)dt);
    br->run.active = 0;
    br->dead = 1;
    return -1;
  }
  br->r6_wpend = 0;
  {
    uint32_t gap = br->cfg.sb_guard_gap_us == ISA8888_SB_GUARD_GAP_NONE ? 0u
                 : br->cfg.sb_guard_gap_us ? br->cfg.sb_guard_gap_us : 10000u;
    uint64_t until = t0 + dt + gap;
    if (gap) {
      if (gap >= 3000u && br->be.sleep_ms)
        br->be.sleep_ms(br->be.ctx, (gap - 1000u) / 1000u);
      if (br->be.spin_us) {
        uint64_t now = br->be.now_us(br->be.ctx);
        if (now < until)
          br->be.spin_us(br->be.ctx, (uint32_t)(until - now));
      } else {
        while (br->be.now_us(br->be.ctx) < until) {
        }
      }
      br->stats.sb_guard_wait_us += gap;
    }
  }
  return 0;
}

/* Rule 2 + 4: tear the channel down, go dead if the bridge vanished. */
static void ddma_finish(isa8888_bridge *br) {
  int gone = 0;
  if (!br->armed)
    return;
  if (r6_guard(br, "ddma-finish") != 0) {
    br->armed = 0; /* not ours any more; the backend watchdog will not touch it either */
    return;
  }
  br->armed = 0;
  br->stats.ddma_finishes++;
  if (br->be.ddma_finish(br->be.ctx, &gone) != 0 || gone) {
    br->dead = 1;
    logf_(br, ISA8888_LOG_ERROR,
          "IT8888 is not responding after ddma-finish. The bridge is now "
          "disabled; do not touch the IT8888 and reboot before any more DDMA.");
  }
}

static int ddma_arm(isa8888_bridge *br, const uint8_t *data, uint32_t n,
                    uint64_t deadline_us) {
  if (br->dead || !br->dma_ok || n == 0 || n > br->buf_size)
    return -1;
  if (br->armed)
    ddma_finish(br);
  if (br->dead)
    return -1;
  if (br->be.dma_write(br->be.ctx, 0, data, n) != 0) {
    logf_(br, ISA8888_LOG_ERROR, "host DMA buffer write of %u bytes failed",
          (unsigned)n);
    return -1;
  }
  memcpy(br->shadow, data, n);
  if (r6_guard(br, "ddma-arm") != 0)
    return -1;
  if (br->be.ddma_arm_start(br->be.ctx, (unsigned)br->cfg.dma, n,
                            deadline_us) != 0) {
    logf_(br, ISA8888_LOG_ERROR, "ddma arm/start failed (ch %d, %u bytes)",
          br->cfg.dma, (unsigned)n);
    return -1;
  }
  br->armed = 1;
  br->stats.ddma_arms++;
  br->stats.dma_bytes += n;
  return 0;
}

/* Is the emulated channel usable for a RAM->ISA transfer? */
static int dma_state_ok(isa8888_bridge *br, const isa8888_dma_state *st) {
  if (st->is16) {
    warn_once(br, WARN_DMA16, "16-bit DMA channels are not supported yet");
    return 0;
  }
  if (st->dir != 2 || st->decrement) {
    warn_once(br, WARN_DIR,
              "guest programmed the 8237 for something other than an "
              "incrementing memory->device transfer; not armed");
    return 0;
  }
  return 1;
}

/* Advance the emulated 8237 the way the real one would have moved. */
static void dma_advance(isa8888_bridge *br, uint32_t bytes) {
  isa8888_dma_state st;
  if (br->cfg.dma < 0 || bytes == 0)
    return;
  if (br->host.dma_get(br->host.ctx, (unsigned)br->cfg.dma, &st) != 0)
    return;
  if (st.masked)
    return;
  while (bytes) {
    uint32_t rem = (uint32_t)st.cur_count + 1u;
    uint32_t step = bytes < rem ? bytes : rem;
    st.cur_addr = (uint16_t)(st.cur_addr + step);
    bytes -= step;
    if (step == rem) {
      st.tc = 1;
      if (st.autoinit) {
        st.cur_addr = st.base_addr;
        st.cur_count = st.base_count;
      } else {
        st.cur_count = 0xFFFF;
        st.masked = 1; /* a real 8237 masks the channel at TC */
        break;
      }
    } else {
      st.cur_count = (uint16_t)(st.cur_count - step);
    }
  }
  br->host.dma_set(br->host.ctx, (unsigned)br->cfg.dma, &st);
}

/* --------------------------------------------------------- stream mapping */

static void map_from_state(stream_map *m, const isa8888_dma_state *st) {
  m->page_base = st->page_base;
  m->start_addr = st->cur_addr;
  m->rem0 = (uint32_t)st->cur_count + 1u;
  m->base_addr = st->base_addr;
  m->base_len = (uint32_t)st->base_count + 1u;
  m->autoinit = st->autoinit;
}

/* Read n bytes of what the 8237 would deliver, starting s bytes from the
   position the map was taken at.  Past the end of a non-auto-init transfer
   the stream is 8-bit silence. */
static void stream_read(isa8888_bridge *br, const stream_map *m, uint32_t s,
                        uint8_t *dst, uint32_t n) {
  while (n) {
    uint32_t addr, chunk;
    if (s < m->rem0) {
      addr = (uint16_t)(m->start_addr + s);
      chunk = m->rem0 - s;
    } else if (m->autoinit) {
      uint32_t t = (s - m->rem0) % m->base_len;
      addr = (uint16_t)(m->base_addr + t);
      chunk = m->base_len - t;
    } else {
      memset(dst, 0x80, n);
      return;
    }
    if (chunk > n)
      chunk = n;
    if (chunk > 0x10000u - addr) /* the 8237 wraps inside its 64 KB page */
      chunk = 0x10000u - addr;
    br->host.mem_read(br->host.ctx, m->page_base + addr, dst, chunk);
    dst += chunk;
    s += chunk;
    n -= chunk;
  }
}

/* -------------------------------------------------------------------- GUS */

#define GUS_MIX 0x000
#define GUS_IRQSTAT 0x006
#define GUS_IRQDMA 0x00B /* IRQ latch if mixctl bit 6, else DMA latch */
#define GUS_REGSEL 0x103
#define GUS_DATALO 0x104
#define GUS_DATAHI 0x105
#define GUS_DRAM 0x107
#define GUS_REG_DMAADDR 0x42
#define GUS_REG_DRAMLO 0x43
#define GUS_REG_DRAMHI 0x44
#define GUS_REG_DMACTRL 0x41
#define GUS_REG_RESET 0x4C

static void gus_update_irq(isa8888_bridge *br, uint8_t status) {
  uint8_t level = (br->gus_mixctl & 0x08) ? status : 0;
  /* The GF1 fires once, then again only after the guest's handler has run
     (2x6, 8Fh, 41h read or 45h write) and something is still or again
     pending.  The bridge only sees the status every poll, so it cannot see
     the status drop to 0 between two events: a guest service is the cue. */
  if ((level & (uint8_t)~br->gus_irq_level) || (level && br->gus_serviced)) {
    br->gus_serviced = 0;
    irq_raise(br);
    if (br->cfg.gus_irq_trace)
      logf_(br, ISA8888_LOG_STATS, "GUS IRQ raise: status %02X (was %02X)", level, br->gus_irq_level);
  } else if (!level && br->gus_irq_level) {
    irq_lower(br);
    if (br->cfg.gus_irq_trace)
      logf_(br, ISA8888_LOG_STATS, "GUS IRQ lower (was %02X)", br->gus_irq_level);
  }
  br->gus_irq_level = level;
}

/*
 * Rule: bit 0 of GF1 reg 41h (start DMA) reaches the card ONLY right after a
 * successful DDMA arm + start (gus_run_transfer).  A kicked GF1 raises DREQ;
 * a DREQ with no armed IT8888 channel is the 2026-12-01 channel-0 freeze
 * family.  Every other path sends the value with bit 0 cleared and hands the
 * guest a terminal count from the latches so it does not wait forever.
 */
/* Write GF1 reg 41h without disturbing the guest's register selection. */
static void gus_write_41(isa8888_bridge *br, uint8_t v) {
  uint16_t sel = (uint16_t)(br->cfg.base + GUS_REGSEL);
  if (br->gus_reg != GUS_REG_DMACTRL)
    raw_write(br, sel, GUS_REG_DMACTRL);
  raw_write(br, (uint16_t)(br->cfg.base + GUS_DATAHI), v);
  br->card41 = v;
  if (br->gus_reg != GUS_REG_DMACTRL)
    raw_write(br, sel, br->gus_reg);
}

static void gus_skip_flush(isa8888_bridge *br) {
  if (br->skip_why && br->skip_repeats)
    logf_(br, ISA8888_LOG_WARN, "GUS DMA not started (%s): %u more times",
          br->skip_why, (unsigned)br->skip_repeats);
  br->skip_repeats = 0;
}

static void gus_skip(isa8888_bridge *br, uint8_t val, const char *why) {
  br->gus_kick_pending = 0;
  gus_write_41(br, (uint8_t)(val & ~0x01));
  br->stats.gus_skips++;
  /* Log a reason once; repeats (thousands after the upload limit) are only
     counted, and the count is logged when the reason changes and at the end. */
  if (why == br->skip_why) {
    br->skip_repeats++;
  } else {
    gus_skip_flush(br);
    br->skip_why = why;
    logf_(br, ISA8888_LOG_WARN,
          "GUS DMA %02X not started (%s): sent %02X, guest gets TC without data "
          "(repeats are counted, not logged)",
          val, why, (unsigned)(val & ~0x01));
  }
  br->gus_tc_latch = 1;
  if (val & 0x20) {
    br->gus_irq_latch = 1;
    gus_update_irq(br, (uint8_t)(br->gus_irq_level | 0x80));
  }
}

/*
 * gus upload = pio: the DMA upload is done by the CPU, one byte at a time,
 * the way gus-known-good-selftest-safe writes DRAM (address per byte: the
 * set-once-and-stream path gave ramp garbage over this bridge).  No DDMA arm,
 * and bit 0 of reg 41h never reaches the card.  The GF1's DMA data transforms
 * are applied here: bit 7 inverts the MSB of every byte, or with bit 6
 * (16-bit data) of every high (odd) byte.
 */
static void dram_invalidate(isa8888_bridge *br, uint32_t a) {
  if (br->dram_valid)
    br->dram_valid[(a & 0xFFFFFu) >> 3] &= (uint8_t)~(1u << (a & 7));
}

/*
 * GUS DRAM read check (2026-12-12).  ROTT stops with "Not enough Ultrasound
 * memory available for GUSWAVE" on the card but not in DOSBox-X's own GUS,
 * after the same 1,040,081 bytes of patch uploads; Duke 3D's music goes wrong
 * part way through on the card.  The GUS SDK's DRAM allocator (gf1mem) uses
 * gf1_peek/gf1_poke, so if a peek through the bridge does not return what was
 * put there, both would follow.  Remember every guest poke and every upload,
 * compare each guest peek (3x7 read) with it, and log what differs.  Only an
 * 8-bit DMA channel is supported, so the 42h address is simply r42 << 4.
 */
#define GV_LOG_MAX 40u      /* 256K-boundary (sizing) lines */
#define GV_BAD_LOG_MAX 200u /* mismatch lines: their own budget (the 06:35 run used
                               all 200 shared lines on sizing and logged none) */
static uint32_t gus_peek_addr(const isa8888_bridge *br) {
  return (((((uint32_t)br->gus_r44 >> 8) & 0x0Fu) << 16) | br->gus_r43) & 0xFFFFFu;
}

static void gv_upload(isa8888_bridge *br, uint8_t kick, uint32_t n, int landed) {
  uint32_t addr = ((uint32_t)br->gus_r42 << 4) & 0xFFFFFu, i;
  if (!br->gv)
    return;
  br->gv_up_addr = addr;
  br->gv_up_n = n;
  for (i = 0; i < n; ++i) {
    uint32_t a = (addr + i) & 0xFFFFFu;
    uint8_t v = br->scratch[i];
    if (kick & 0x80) {
      if (!(kick & 0x40) || (i & 1))
        v ^= 0x80;
    }
    if (landed) {
      br->gv[a] = v;
      br->gv_valid[a >> 3] |= (uint8_t)(1u << (a & 7));
      br->gv_dma[a >> 3] |= (uint8_t)(1u << (a & 7));
    } else {
      br->gv_valid[a >> 3] &= (uint8_t)~(1u << (a & 7));
    }
  }
}

static void gv_poke(isa8888_bridge *br, uint8_t v) {
  uint32_t a = gus_peek_addr(br);
  if (!br->gv)
    return;
  br->gv[a] = v;
  br->gv_valid[a >> 3] |= (uint8_t)(1u << (a & 7));
  br->gv_dma[a >> 3] &= (uint8_t)~(1u << (a & 7));
  br->stats.dram_pokes++;
  if ((a & 0x3FFFFu) == 0 && br->gv_logged < GV_LOG_MAX) {
    br->gv_logged++;
    logf_(br, ISA8888_LOG_STATS, "GUS DRAM poke %05X = %02X (a 256K boundary: memory sizing?)", a, v);
  }
}

static void gv_peek(isa8888_bridge *br, uint8_t v) {
  uint32_t a = gus_peek_addr(br);
  int known;
  if (!br->gv)
    return;
  br->stats.dram_reads++;
  known = (br->gv_valid[a >> 3] >> (a & 7)) & 1;
  if (known)
    br->stats.dram_reads_known++;
  if (known && v != br->gv[a]) {
    br->stats.dram_read_mismatches++;
    if (br->gv_bad_logged < GV_BAD_LOG_MAX) {
      br->gv_bad_logged++;
      logf_(br, ISA8888_LOG_WARN,
            "GUS DRAM read %05X: card gave %02X, guest put %02X there by %s "
            "(%u uploads so far, the last to %05X-%05X)",
            a, v, br->gv[a], ((br->gv_dma[a >> 3] >> (a & 7)) & 1) ? "upload" : "poke",
            (unsigned)br->gus_uploads, (unsigned)br->gv_up_addr,
            (unsigned)((br->gv_up_addr + br->gv_up_n - 1u) & 0xFFFFFu));
    }
  } else if ((a & 0x3FFFFu) == 0 && br->gv_logged < GV_LOG_MAX) {
    br->gv_logged++;
    logf_(br, ISA8888_LOG_STATS, "GUS DRAM peek %05X -> %02X%s", a, v,
          known ? " (as put there)" : " (never written)");
  }
}

static void gus_pio_upload(isa8888_bridge *br, uint8_t kick, uint32_t n,
                           uint32_t guest_phys) {
  uint16_t base = br->cfg.base;
  uint16_t sel = (uint16_t)(base + GUS_REGSEL);
  uint16_t lo = (uint16_t)(base + GUS_DATALO), hi = (uint16_t)(base + GUS_DATAHI);
  uint32_t addr = ((uint32_t)br->gus_r42 << 4) & 0xFFFFFu, i, written = 0;
  uint64_t t0 = br->be.now_us(br->be.ctx), w0 = br->stats.port_writes;
  int cur_bank = -1, sel43 = 0, word = br->cfg.gus_pio_word && br->be.port_write16;
  int dword = br->cfg.gus_pio_dword && br->be.port_write32;
  uint8_t want41 = (uint8_t)(kick & ~0x01);
  uint8_t lo_v = 0xFF, hi_v = 0x00;

  if (n > 4096u) /* a patch load: the emulator stops for a while, say so */
    logf_(br, ISA8888_LOG_INFO,
          "GUS PIO #%u: large upload, %u bytes to DRAM %05X (%s data), writing...",
          (unsigned)br->gus_uploads, (unsigned)n, (unsigned)addr,
          (kick & 0x40) ? "16-bit" : "8-bit");
  batch_begin(br);
  for (i = 0; i < n; ++i) {
    uint8_t v = br->scratch[i];
    uint32_t a = (addr + i) & 0xFFFFFu;
    if (kick & 0x80) {
      if (!(kick & 0x40) || (i & 1))
        v ^= 0x80;
    }
    /* Skip what the card already holds: our own earlier writes, never
       invalidated by a guest poke or a GF1 reset since. */
    if (v < lo_v) lo_v = v;
    if (v > hi_v) hi_v = v;
    if (!br->cfg.gus_pio_noskip && (br->dram_valid[a >> 3] & (1u << (a & 7))) &&
        br->dram_shadow[a] == v)
      continue;
    if ((int)(a >> 16) != cur_bank) {
      raw_write(br, sel, GUS_REG_DRAMHI);
      raw_write(br, lo, 0x00);
      raw_write(br, hi, (uint8_t)(a >> 16));
      cur_bank = (int)(a >> 16);
      sel43 = 0;
    }
    if (!sel43) {
      raw_write(br, sel, GUS_REG_DRAMLO);
      sel43 = 1;
    }
    /* The GF1 (and PicoGUS, which follows DOSBox's GUS) only executes a
       16-bit register write on the high byte (base+105h) or on a word write
       to base+104h; a byte write to 104h alone just latches.  So: one word
       write when the backend has it and `gus pio word` is on, else 104h+105h. */
    if (dword) {
      /* 104h addr lo, 105h addr hi (executes 43h), 106h filler, 107h data */
      uint32_t dv = (a & 0xFFFFu) | ((uint32_t)v << 24);
      uint16_t hp;
      if (br->batching && !br->dead && map_port(br, lo, &hp)) {
        bq_add(br, hp, 4, dv);
      } else if (!br->dead && map_port(br, lo, &hp)) {
        uint64_t tw = br->be.now_us(br->be.ctx);
        int rc = br->be.port_write32(br->be.ctx, hp, dv);
        io_time(br, tw);
        if (rc == 0)
          br->stats.port_writes++;
      }
    } else if (word) {
      uint16_t hp;
      if (br->batching && !br->dead && map_port(br, lo, &hp)) {
        bq_add(br, hp, 2, (uint16_t)(a & 0xFFFFu));
      } else if (!br->dead && map_port(br, lo, &hp)) {
        uint64_t tw = br->be.now_us(br->be.ctx);
        int rc = br->be.port_write16(br->be.ctx, hp, (uint16_t)(a & 0xFFFFu));
        io_time(br, tw);
        if (rc == 0)
          br->stats.port_writes++;
      }
    } else {
      raw_write(br, lo, (uint8_t)a);
      raw_write(br, hi, (uint8_t)(a >> 8));
    }
    if (!dword)
      raw_write(br, (uint16_t)(base + GUS_DRAM), v);
    br->dram_shadow[a] = v;
    br->dram_valid[a >> 3] |= (uint8_t)(1u << (a & 7));
    written++;
    if (br->dead) {
      br->bq_n = 0;
      br->batching = 0;
      return;
    }
  }
  /* gus pio verify: read a few bytes of a small upload back from the card
     (address per byte, as written) and compare with what was sent. */
  if (br->cfg.gus_pio_verify && n && n <= 512u && !br->dead) {
    uint32_t idx[3], k;
    idx[0] = 0; idx[1] = n / 2u; idx[2] = n - 1u;
    for (k = 0; k < 3; ++k) {
      uint32_t a = (addr + idx[k]) & 0xFFFFFu;
      uint8_t want = br->scratch[idx[k]], got;
      if ((kick & 0x80) && (!(kick & 0x40) || (idx[k] & 1)))
        want ^= 0x80;
      raw_write(br, sel, GUS_REG_DRAMHI);
      raw_write(br, lo, 0x00);
      raw_write(br, hi, (uint8_t)(a >> 16));
      raw_write(br, sel, GUS_REG_DRAMLO);
      raw_write(br, lo, (uint8_t)a);
      raw_write(br, hi, (uint8_t)(a >> 8));
      got = raw_read(br, (uint16_t)(base + GUS_DRAM));
      if (got != want) {
        br->stats.pio_verify_bad++;
        logf_(br, ISA8888_LOG_WARN,
              "GUS PIO #%u verify: DRAM %05X holds %02X, expected %02X (%s)",
              (unsigned)br->gus_uploads, (unsigned)a, got, want,
              written ? "after writing" : "skipped as unchanged");
      }
    }
    cur_bank = 0; /* the address regs moved: restore them below */
  }  /* Give the guest back what it had: 43h/44h address (only if we moved it),
     41h minus the start bit (only if the card holds something else), then
     its own register selection. */
  if (cur_bank >= 0) {
    raw_write(br, sel, GUS_REG_DRAMLO);
    raw_write(br, lo, (uint8_t)br->gus_r43);
    raw_write(br, hi, (uint8_t)(br->gus_r43 >> 8));
    raw_write(br, sel, GUS_REG_DRAMHI);
    raw_write(br, lo, (uint8_t)br->gus_r44);
    raw_write(br, hi, (uint8_t)(br->gus_r44 >> 8));
  }
  if (br->card41 != want41) {
    raw_write(br, sel, GUS_REG_DMACTRL);
    raw_write(br, hi, want41);
    br->card41 = want41;
    cur_bank = 0;
  }
  if (cur_bank >= 0)
    raw_write(br, sel, br->gus_reg);
  batch_end(br);

  br->stats.pio_uploads++;
  br->stats.pio_bytes += n;
  br->stats.pio_written += written;
  if (n > 4096u)
    logf_(br, ISA8888_LOG_INFO, "GUS PIO #%u: large upload done, %u of %u bytes written in %u ms",
          (unsigned)br->gus_uploads, (unsigned)written, (unsigned)n,
          (unsigned)((br->be.now_us(br->be.ctx) - t0) / 1000u));
  logf_(br, ISA8888_LOG_STATS,
        "GUS PIO #%u: %u bytes from guest %05X to DRAM %05X, kick %02X: %u changed, "
        "%u port writes, %u us, data %02X-%02X",
        (unsigned)br->gus_uploads, (unsigned)n, (unsigned)guest_phys, (unsigned)addr,
        kick, (unsigned)written, (unsigned)(br->stats.port_writes - w0),
        (unsigned)(br->be.now_us(br->be.ctx) - t0), lo_v, hi_v);
  gv_upload(br, kick, n, 1);
  dma_advance(br, n);
  br->gus_tc_latch = 1;
  if (kick & 0x20) {
    br->gus_irq_latch = 1;
    gus_update_irq(br, (uint8_t)(br->gus_irq_level | 0x80));
  }
}
/*
 * The proven sequence from it8888ctl gus-ddma-wav-stream, run to completion on
 * the emulator thread so nothing else reaches the bridge while the transfer
 * is in flight:
 *   copy guest RAM -> host buffer, arm + start, kick the GF1, stay off the
 *   bus for the expected transfer time, poll GF1 reg 41h bit 6, finish.
 */
/* After one failed DDMA upload the rest of the session uploads by PIO: a
   second try could find the IT8888 in the same state, and it only takes a
   few timed-out accesses to hang the PC. */
static void gus_ddma_give_up(isa8888_bridge *br, const char *why) {
  if (!br->cfg.gus_upload_ddma)
    return;
  br->cfg.gus_upload_ddma = 0;
  br->stats.ddma_fallbacks++;
  logf_(br, ISA8888_LOG_ERROR,
        "GUS DMA uploads stopped (%s): PIO uploads from now on.", why);
}

#define ISA8888_DDMA_COMMIT_UPLOADS 32u

static void gus_run_transfer(isa8888_bridge *br, uint8_t kick) {
  isa8888_dma_state st;
  stream_map map;
  uint32_t n, rate, expect_ms, first_ms, poll, timeout;
  uint64_t now, t_kick, t_tc = 0, t_fin;
  uint16_t data_port = (uint16_t)(br->cfg.base + GUS_DATAHI);
  int tc = 0, polls = 0, slow = 0;
  int up_lvl = ISA8888_LOG_DEBUG;
  uint8_t hw_kick;

  br->gus_kick_pending = 0;
  if (br->host.dma_get(br->host.ctx, (unsigned)br->cfg.dma, &st) != 0) {
    gus_skip(br, kick, "cannot read the emulated 8237");
    return;
  }
  if (!dma_state_ok(br, &st)) {
    gus_skip(br, kick, "8237 not set up for memory->card");
    return;
  }
  if (br->cfg.dma_max_uploads && br->gus_uploads >= br->cfg.dma_max_uploads) {
    gus_skip(br, kick, "upload limit reached (gus dma max uploads)");
    return;
  }
  n = (uint32_t)st.cur_count + 1u;
  if (n > br->buf_size)
    n = br->buf_size;
  map_from_state(&map, &st);
  map.autoinit = 0;
  stream_read(br, &map, 0, br->scratch, n);
  if (!br->cfg.gus_upload_ddma) {
    br->gus_uploads++;
    gus_pio_upload(br, kick, n, st.page_base + st.cur_addr);
    return;
  }

  rate = br->cfg.ddma_rate;
  expect_ms = (uint32_t)(((uint64_t)n * 1000u) / rate);
  /* Give the IT8888 a moment after the previous finish before the next arm. */
  now = br->be.now_us(br->be.ctx);
  if (br->t_last_finish) {
    uint64_t gap = now - br->t_last_finish, min = (uint64_t)br->cfg.dma_min_gap_ms * 1000u;
    if (gap < min) {
      br->be.sleep_ms(br->be.ctx, (uint32_t)((min - gap + 999u) / 1000u));
      now = br->be.now_us(br->be.ctx);
    }
  }
  br->gus_uploads++;
  /* Per-upload lines: the first ISA8888_DDMA_COMMIT_UPLOADS are committed to
     disk one by one (after a lock the trace's last line is the step that
     hung; the old locks came at uploads 2 and 17), later ones only go to the
     trace without the ~3.5 ms commit each, which at Doom's 140 uploads/s
     cost two thirds of the run (2026-12-12: 35% speed). */
  up_lvl = br->gus_uploads <= ISA8888_DDMA_COMMIT_UPLOADS ? ISA8888_LOG_DEBUG : ISA8888_LOG_STATS;
  logf_(br, up_lvl,
        "GUS DMA #%u: arming ch%d for %u bytes from guest %05X, kick %02X, %u us since the last finish",
        (unsigned)br->gus_uploads, br->cfg.dma, (unsigned)n,
        (unsigned)(st.page_base + st.cur_addr), kick,
        br->t_last_finish ? (unsigned)(now - br->t_last_finish) : 0u);
  timeout = br->cfg.dma_timeout_ms;
  poll = br->cfg.dma_poll_ms;
  now = br->be.now_us(br->be.ctx);
  if (ddma_arm(br, br->scratch, n,
               now + ((uint64_t)expect_ms + br->cfg.dma_settle_ms + timeout +
                      1000u) * 1000u) != 0) {
    if (!br->dead) {
      gus_skip(br, kick, "DDMA arm failed");
      gus_ddma_give_up(br, "the DDMA arm failed");
    }
    return;
  }
  logf_(br, up_lvl, "GUS DMA: armed, kicking (card gets %02X)",
        br->cfg.gus_raw_kick ? kick : (unsigned)(kick & ~0x38));
  /* A held kick runs at unmask, and the guest may have selected another GF1
     register since: point the card at 41h for the kick and the polls. */
  if (br->gus_reg != GUS_REG_DMACTRL)
    raw_write(br, (uint16_t)(br->cfg.base + GUS_REGSEL), GUS_REG_DMACTRL);
  /* The proven kick was 01h: fastest DMA rate, no DMA IRQ.  Send the card
     the guest's value with the rate bits (3-4) and IRQ enable (5) cleared:
     the rate only slows the upload (and makes its end harder to predict),
     and the guest's IRQ comes from our latch.  Bit 7 (invert MSB) and the
     data-size bit stay, they change what lands in DRAM. */
  hw_kick = br->cfg.gus_raw_kick ? kick : (uint8_t)(kick & ~0x38);
  raw_write(br, data_port, hw_kick); /* the only place bit 0 goes to the card */
  br->card41 = hw_kick;
  t_kick = br->be.now_us(br->be.ctx);

  /* Two hazards pull against each other (DDMA_PROVEN_2026-12-01.md):
     - CPU ISA cycles during the transfer: polling from t=0 put the IT8888
       into its retry-overflow / FF state, so keep off the bus while it runs;
     - the channel left unmasked after TC: a 30 ms gap froze the machine.
     So, like gus-ddma-wav-stream: stay off the bus until the transfer would
     end at ddma_rate, which defaults to 120 KB/s, the top of what was
     measured at the fastest GF1 rate (110-120 KB/s, which is why the kick
     is sent with the rate bits cleared), so the first look is at or a
     little before the real end; then read reg 41h every dma_poll_ms (1) and finish the
     moment TC shows.  All on the host clock: the backend's sleep is exact.  Reg 41h is selected (above) and the guest does not
     run until we return. */
  first_ms = expect_ms > br->cfg.dma_settle_ms ? expect_ms : br->cfg.dma_settle_ms;
  br->be.sleep_ms(br->be.ctx, first_ms);
  for (;;) {
    uint64_t t_rd = br->be.now_us(br->be.ctx);
    uint8_t c = raw_read(br, data_port);
    polls++;
    /* A GUS read normally takes about 10 us.  One that takes 20 ms means the
       IT8888 is retrying (it hangs after a few such timed-out accesses):
       stop polling now and finish. */
    if (br->be.now_us(br->be.ctx) - t_rd >= 20000u) {
      slow = 1;
      break;
    }
    if (c & 0x40) {
      tc = 1;
      t_tc = br->be.now_us(br->be.ctx);
      break;
    }
    if (br->be.now_us(br->be.ctx) - t_kick >= (uint64_t)timeout * 1000u)
      break;
    br->be.sleep_ms(br->be.ctx, poll);
  }
  ddma_finish(br); /* immediately, no grace: see the chunk-1 freeze note */
  t_fin = br->be.now_us(br->be.ctx);
  br->t_last_finish = t_fin;
  {
    uint32_t retries = 0, cfg54 = 0, cmdstat = 0;
    if (br->be.finish_info)
      br->be.finish_info(br->be.ctx, &retries, &cfg54, &cmdstat);
    logf_(br, up_lvl,
          "GUS DMA: %s %u us after kick (%d polls, first at %u ms), finished "
          "%u us later; driver: cfg04=%08X retries=%u cfg54=%08X%s",
          tc ? "TC" : "no TC", (unsigned)((tc ? t_tc : t_fin) - t_kick), polls,
          (unsigned)first_ms, (unsigned)(tc ? t_fin - t_tc : 0), (unsigned)cmdstat,
          (unsigned)retries, (unsigned)cfg54,
          br->dead ? " - IT8888 NOT RESPONDING" : "");
    if (retries || (cfg54 & 0x00004040u))
      logf_(br, ISA8888_LOG_WARN,
            "IT8888 was slow to answer after a GUS upload (config retries %u, "
            "retry/discard overflow bits %s)",
            (unsigned)retries, (cfg54 & 0x00004040u) ? "set" : "clear");
  }
  if (br->dead)
    return;
  if (!tc) {
    raw_write(br, data_port, (uint8_t)(hw_kick & ~0x01)); /* drop DREQ too */
    br->card41 = (uint8_t)(hw_kick & ~0x01);
  }
  if (br->gus_reg != GUS_REG_DMACTRL) /* give the guest its selection back */
    raw_write(br, (uint16_t)(br->cfg.base + GUS_REGSEL), br->gus_reg);

  if (!tc) {
    br->stats.ddma_timeouts++;
    logf_(br, ISA8888_LOG_WARN,
          "GUS DMA upload of %u bytes: no terminal count after %u ms%s; GF1 "
          "DMA stopped, guest gets TC",
          (unsigned)n, (unsigned)((t_fin - t_kick) / 1000u),
          slow ? " (a 41h poll took over 20 ms)" : "");
    gv_upload(br, kick, n, 0);
    gus_ddma_give_up(br, slow ? "a TC poll was slow" : "no terminal count");
  } else {
    logf_(br, up_lvl, "GUS DMA upload: %u bytes, ctrl 0x%02x",
          (unsigned)n, kick);
    gv_upload(br, kick, n, 1);
    dma_advance(br, n);
  }
  /* Our poll consumed the card's TC flag (and its IRQ); hand both to the
     guest from latches. */
  br->gus_tc_latch = 1;
  if (kick & 0x20) {
    br->gus_irq_latch = 1;
    gus_update_irq(br, (uint8_t)(br->gus_irq_level | 0x80));
  }
}

static void gus_dma_control(isa8888_bridge *br, uint8_t val) {
  uint16_t data_port = (uint16_t)(br->cfg.base + GUS_DATAHI);
  isa8888_dma_state st;

  br->gus_kick_pending = 0; /* any new 41h write replaces a waiting kick */
  if (!(val & 0x01)) {
    raw_write(br, data_port, val);
    br->card41 = val;
    return;
  }
  if (br->cfg.dma < 0 || !br->dma_ok) {
    warn_once(br, WARN_NO_DMA,
              "GUS DMA requested but DMA is not available in the bridge");
    gus_skip(br, val, "no DMA in the bridge");
    return;
  }
  if (val & 0x02) {
    warn_once(br, WARN_GUS_READBACK,
              "GUS DRAM readback over DMA (ISA->RAM) is not supported yet");
    gus_skip(br, val, "DRAM readback");
    return;
  }
  if (val & 0x04) {
    warn_once(br, WARN_DMA16, "16-bit DMA channels are not supported yet");
    gus_skip(br, val, "16-bit channel");
    return;
  }
  if (br->host.dma_get(br->host.ctx, (unsigned)br->cfg.dma, &st) == 0 &&
      st.masked) {
    /* Kick before unmask: keep the kick here and send the card the rest of
       the value.  Arm and kick together when the guest unmasks. */
    logf_(br, ISA8888_LOG_DEBUG,
          "GUS DMA: kick %02X while ch%d is masked, held until unmask",
          val, br->cfg.dma);
    raw_write(br, data_port, (uint8_t)(val & ~0x01));
    br->card41 = (uint8_t)(val & ~0x01);
    br->gus_kick_pending = 1;
    br->gus_kick_val = val;
    return;
  }
  gus_run_transfer(br, val);
}
static void gus_write(isa8888_bridge *br, uint16_t port, uint8_t val) {
  uint16_t off = (uint16_t)(port - br->cfg.base);
  if (br->gus_vwrite_t && off >= 0x102 && off <= GUS_DATAHI) {
    /* keep voice register writes apart in real time (gus reg write gap) */
    uint64_t now = br->be.now_us(br->be.ctx), due = br->gus_vwrite_t - 1u + br->cfg.gus_reg_gap_us;
    br->gus_vwrite_t = 0;
    if (now < due) {
      uint32_t w = (uint32_t)(due - now);
      if (br->be.spin_us)
        br->be.spin_us(br->be.ctx, w);
      else
        br->be.sleep_ms(br->be.ctx, (w + 999u) / 1000u);
      br->stats.gap_waits++;
      br->stats.gap_us += w;
    }
  }
  switch (off) {
  case GUS_MIX:
    br->gus_mixctl = val;
    break;
  case GUS_REGSEL:
    br->gus_reg = val;
    break;
  case GUS_IRQDMA:
    /* IRQ / DMA latches.  The proven it8888ctl tests never wrote them: the
       PicoGUS keeps the IRQ/DMA it was configured with.  The card's IRQ
       cannot reach the host on the ISA8888 anyway (SERIRQ only has a
       pull-up; INTA#-D# are not connected), and the bridge polls instead.
       So by default the write stays in the bridge. */
    if (!br->cfg.gus_pass_latches) {
      logf_(br, ISA8888_LOG_DEBUG, "GUS %s latch %02X from the guest, not sent to the card",
            (br->gus_mixctl & 0x40) ? "IRQ" : "DMA", val);
      return;
    }
    logf_(br, ISA8888_LOG_DEBUG, "GUS %s latch %02X",
          (br->gus_mixctl & 0x40) ? "IRQ" : "DMA", val);
    break;  case GUS_DATALO:
  case GUS_DATAHI: {
    uint16_t *r = br->gus_reg == GUS_REG_DMAADDR ? &br->gus_r42
                : br->gus_reg == GUS_REG_DRAMLO  ? &br->gus_r43
                : br->gus_reg == GUS_REG_DRAMHI  ? &br->gus_r44 : NULL;
    if (r)
      *r = off == GUS_DATALO ? (uint16_t)((*r & 0xFF00u) | val)
                             : (uint16_t)((*r & 0x00FFu) | ((uint16_t)val << 8));
    if (br->cfg.gus_irq_trace && (br->gus_reg == 0x45 || br->gus_reg == 0x46 ||
                                  br->gus_reg == 0x47 || br->gus_reg == GUS_REG_RESET))
      logf_(br, ISA8888_LOG_STATS, "GUS reg %02X %s= %02X%s", br->gus_reg,
            off == GUS_DATALO ? "lo " : "", val,
            br->gus_reg == 0x45 ? " (timer control)" : br->gus_reg == 0x46 ? " (timer 1 count)"
            : br->gus_reg == 0x47 ? " (timer 2 count)" : " (reset)");
    if (off == GUS_DATAHI && br->gus_reg == 0x45)
      br->gus_serviced = 1; /* timer IRQ acknowledged */
    if (off == GUS_DATALO)
      break;
  }
    if (br->gus_reg == GUS_REG_DMACTRL) {
      gus_dma_control(br, val);
      return;
    }
    if (br->gus_reg == GUS_REG_RESET && !(val & 0x01)) {
      if (br->dram_valid) /* the card's DRAM state is the guest's again */
        memset(br->dram_valid, 0, 0x100000u / 8u);
      br->gus_tc_latch = 0;
      br->gus_irq_latch = 0;
      br->gus_kick_pending = 0;
    }
    break;
  case 0x008:
  case 0x009:
    if (br->cfg.gus_irq_trace)
      logf_(br, ISA8888_LOG_STATS, "GUS %s = %02X", off == 8 ? "2x8 (timer command)" : "2x9 (timer data)", val);
    break;
  case GUS_DRAM: /* the guest pokes DRAM itself: forget what we know there */
    dram_invalidate(br, ((uint32_t)(br->gus_r44 >> 8) << 16) | br->gus_r43);
    gv_poke(br, val);
    break;
  case 0x102:
    br->gus_voice = val;
    break;
  default:
    break;
  }
  raw_write(br, port, val);
  if (off == GUS_DATAHI && br->gus_reg <= 0x0D && br->cfg.gus_reg_gap_us)
    br->gus_vwrite_t = br->be.now_us(br->be.ctx) + 1u; /* 0 = none */
  if (off == GUS_DATALO) {
    br->gus_wlo = val;
    br->gus_lo_pending = 1;
  } else if (off == GUS_DATAHI || off == GUS_REGSEL || off == 0x102) {
    br->gus_lo_pending = 0;
  }
  if (off == GUS_DATAHI && br->gus_reg <= 0x0D) {
    int wide = br->gus_reg == 0x01 || (br->gus_reg >= 0x02 && br->gus_reg <= 0x05) ||
               br->gus_reg == 0x09 || br->gus_reg == 0x0A || br->gus_reg == 0x0B;
    br->gus_vr[br->gus_voice & 0x1Fu][br->gus_reg] =
        wide ? (uint16_t)(((uint16_t)val << 8) | br->gus_wlo) : val;
  }
  /* irq trace: every voice register write.  8-bit registers (00 control,
     06-08 ramp, 0C pan, 0D volume control) are written on the data-high
     port; 16-bit ones (01 freq, 02-05 start/end, 09 volume, 0A-0B position)
     are executed by the high byte, with the low byte written just before. */
  if (br->cfg.gus_irq_trace && off == GUS_DATAHI && br->gus_reg <= 0x0D &&
      br->gus_reg != 0x00 && br->gus_reg != 0x0D) {
    int wide = br->gus_reg == 0x01 || (br->gus_reg >= 0x02 && br->gus_reg <= 0x05) ||
               br->gus_reg == 0x09 || br->gus_reg == 0x0A || br->gus_reg == 0x0B;
    if (wide)
      logf_(br, ISA8888_LOG_STATS, "GUS voice %2u reg %02X = %02X%02X", br->gus_voice & 0x1Fu,
            br->gus_reg, val, br->gus_wlo);
    else
      logf_(br, ISA8888_LOG_STATS, "GUS voice %2u reg %02X = %02X", br->gus_voice & 0x1Fu,
            br->gus_reg, val);
  }
  if (br->cfg.gus_irq_trace && off == GUS_DATAHI &&
      (br->gus_reg == 0x00 || br->gus_reg == 0x0D)) {
    uint64_t now = br->be.now_us(br->be.ctx);
    char rb[24] = "";
    if ((val & 0x03) == 0x03) {
      /* a stop: read the voice's control back (reg 80h/8Dh) to see whether
         the card took it, then reselect the guest's register */
      uint16_t sel = (uint16_t)(br->cfg.base + GUS_REGSEL);
      raw_write(br, sel, (uint8_t)(br->gus_reg | 0x80));
      snprintf(rb, sizeof(rb), ", card reads %02X", raw_read(br, port));
      raw_write(br, sel, br->gus_reg);
    }
    logf_(br, ISA8888_LOG_STATS, "GUS voice %2u reg %02X = %02X (%u us after the last)%s",
          br->gus_voice & 0x1Fu, br->gus_reg, val,
          (unsigned)(now - br->gus_vtrace_t), rb);
    br->gus_vtrace_t = now;
  }
}

static uint8_t gus_read(isa8888_bridge *br, uint16_t port) {
  uint16_t off = (uint16_t)(port - br->cfg.base);
  uint8_t v = raw_read(br, port);
  if (off == GUS_IRQSTAT) {
    br->gus_serviced = 1;
    if (br->gus_irq_latch)
      v |= 0x80;
  } else if ((off == GUS_DATAHI || off == GUS_DATALO) && br->gus_reg == 0x8F) {
    if (br->cfg.gus_irq_trace)
      logf_(br, ISA8888_LOG_STATS, "GUS reg 8F read: %02X (voice %u%s%s)", v, v & 0x1Fu,
            (v & 0x40) ? "" : ", ramp", (v & 0x80) ? "" : ", wave");
    br->gus_serviced = 1; /* voice IRQ acknowledged */
  } else if (off == GUS_DATAHI && br->gus_reg == GUS_REG_DMACTRL) {
    /* Reading 41h reports TC in bit 6 and clears it and the DMA IRQ. */
    if (br->gus_tc_latch)
      v |= 0x40;
    br->gus_tc_latch = 0;
    if (br->gus_irq_latch) {
      br->gus_irq_latch = 0;
      gus_update_irq(br, (uint8_t)(br->gus_irq_level & 0x7F));
    }
    br->gus_serviced = 1;
  } else if (off == GUS_DRAM) {
    gv_peek(br, v);
  }
  if (br->cfg.gus_irq_trace && br->gus_reg >= 0x80 && br->gus_reg <= 0x8D) {
    /* voice register reads (position 8A/8B: low byte read first) */
    if (off == GUS_DATALO)
      br->gus_rlo = v;
    else if (off == GUS_DATAHI)
      logf_(br, ISA8888_LOG_STATS, "GUS voice %2u reg %02X read: %02X (low byte %02X)",
            br->gus_voice & 0x1Fu, br->gus_reg, v, br->gus_rlo);
  }
  return v;
}

/* GF1 voice address registers: high word bits 12-0 = address 19-7, low
   word bits 15-9 = address 6-0. */
static uint32_t gf1_addr(uint16_t hi, uint16_t lo) {
  return ((uint32_t)(hi & 0x1FFFu) << 7) | ((uint32_t)(lo >> 9) & 0x7Fu);
}

static uint16_t gus_read16(isa8888_bridge *br, uint8_t reg) {
  uint8_t lo, hi;
  raw_write(br, (uint16_t)(br->cfg.base + GUS_REGSEL), reg);
  lo = raw_read(br, (uint16_t)(br->cfg.base + GUS_DATALO));
  hi = raw_read(br, (uint16_t)(br->cfg.base + GUS_DATAHI));
  return (uint16_t)(((uint16_t)hi << 8) | lo);
}

/*
 * gus voice watch ms: every this many ms of real time, read the position of
 * each voice the guest left running with rollover on and loop off (Duke 3D's
 * streaming voices) and log it next to the start and end the guest set.  A
 * voice far past its end is playing on through card memory (the "every
 * instrument" run-through).  Reads only: the guest's voice and register
 * selection are put back, and nothing is sampled while the guest is half
 * way through a 16-bit register write.
 */
static void gus_voice_watch(isa8888_bridge *br) {
  uint64_t now;
  unsigned v;
  if (!br->cfg.gus_watch_ms || br->gus_lo_pending || br->dead)
    return;
  now = br->be.now_us(br->be.ctx);
  if (br->gus_watch_t && now - br->gus_watch_t < (uint64_t)br->cfg.gus_watch_ms * 1000u)
    return;
  br->gus_watch_t = now;
  for (v = 0; v < 32; v++) {
    const uint16_t *r = br->gus_vr[v];
    uint32_t pos, start, end, past;
    uint8_t ctrl;
    if ((r[0x00] & 0x0B) != 0 || !(r[0x0D] & 0x04) || (r[0x00] & 0x40))
      continue; /* not running, looping, rollover off, or backwards */
    raw_write(br, (uint16_t)(br->cfg.base + 0x102), (uint8_t)v);
    raw_write(br, (uint16_t)(br->cfg.base + GUS_REGSEL), 0x80);
    ctrl = raw_read(br, (uint16_t)(br->cfg.base + GUS_DATAHI));
    {
      uint16_t hi = gus_read16(br, 0x8A), lo = gus_read16(br, 0x8B);
      pos = gf1_addr(hi, lo);
    }
    start = gf1_addr(r[0x02], r[0x03]);
    end = gf1_addr(r[0x04], r[0x05]);
    past = (pos - end) & 0xFFFFFu; /* forward distance past the end */
    br->stats.watch_samples++;
    if (past < 0x80000u && past > 1024u && !(ctrl & 0x03)) {
      br->stats.watch_escapes++;
      if (br->gus_watch_logged < 400u) {
        br->gus_watch_logged++;
        logf_(br, ISA8888_LOG_STATS,
              "GUS voice watch: voice %u at %05X, %u bytes past its end %05X (start %05X, card ctrl %02X): "
              "running on through card memory",
              v, pos, past, end, start, ctrl);
      }
    } else if (br->cfg.gus_irq_trace) {
      logf_(br, ISA8888_LOG_STATS, "GUS voice watch: voice %u at %05X, start %05X, end %05X, card ctrl %02X",
            v, pos, start, end, ctrl);
    }
  }
  raw_write(br, (uint16_t)(br->cfg.base + 0x102), br->gus_voice);
  raw_write(br, (uint16_t)(br->cfg.base + GUS_REGSEL), br->gus_reg);
}

static void gus_poll_status(isa8888_bridge *br) {
  uint8_t s;
  /* 2x6 only: reading it changes nothing on the GF1 (8Fh, which acknowledges
     a wave IRQ, is only ever read by the guest), and it leaves the guest's
     voice and register selection alone. */
  s = raw_read(br, (uint16_t)(br->cfg.base + GUS_IRQSTAT));
  if (br->dead)
    return;
  if (br->gus_irq_latch)
    s |= 0x80;
  gus_update_irq(br, s);
  gus_voice_watch(br);
}

static void gus_tick(isa8888_bridge *br) {
  if (br->cfg.irq < 0)
    return;
  if (br->gus_poll_phase++ % br->cfg.status_poll_ticks != 0)
    return;
  gus_poll_status(br); /* status poll, then the voice watch if it is on */
}

/* --------------------------------------------------------------------- SB */

#define SB_RESET 0x6
#define SB_WRITE 0xC
#define SB_RSTAT 0xE

static uint8_t dsp_arg_count(uint8_t cmd) {
  if (cmd >= 0xB0 && cmd <= 0xCF)
    return 3;
  switch (cmd) {
  case 0x10: case 0x38: case 0x40: case 0xE0: case 0xE2: case 0xE4:
  case 0x0F: case 0xF9:
    return 1;
  case 0x14: case 0x16: case 0x17: case 0x24: case 0x41: case 0x42:
  case 0x48: case 0x74: case 0x75: case 0x76: case 0x77: case 0x80:
  case 0x05: case 0x0E:
    return 2;
  default:
    return 0;
  }
}

static uint32_t usec_for(uint32_t bytes, uint32_t rate) {
  return (uint32_t)(((uint64_t)bytes * 1000000u) / rate);
}

/* Rule 5 timings.  The card holds at most one request after D0h or a DSP
   reset; a live channel serves it within microseconds (one DDMA cycle). */
#define SB_DRQ_SETTLE_US 2000u
/* DAh: finish this long after the estimated end of the last block, so the
   card is past its last byte even if its clock runs a little slow. */
#define SB_STOP_GUARD_US 50000u
#define SB_HOLD_RING 4096u

static void sb_wait_until(isa8888_bridge *br, uint64_t t) {
  uint64_t now = br->be.now_us(br->be.ctx);
  if (now >= t)
    return;
  if (br->be.spin_us)
    br->be.spin_us(br->be.ctx, (uint32_t)(t - now));
  else if (br->be.sleep_ms)
    br->be.sleep_ms(br->be.ctx, (uint32_t)((t - now + 999u) / 1000u));
}

/* Rule 5 stop by the bridge itself (emulator exit, slow-access stop): a DSP
   reset while the channel is live, then SB_DRQ_SETTLE_US for the live
   channel to serve the card's last request.  The caller finishes. */
static void sb_card_stop(isa8888_bridge *br, const char *why) {
  uint16_t rp = (uint16_t)(br->cfg.base + SB_RESET);
  if (br->in_card_stop || br->dead || !br->armed)
    return;
  br->in_card_stop = 1;
  logf_(br, ISA8888_LOG_INFO,
        "SB %s: DSP reset while the DMA channel is still live, then %u us for "
        "the card's last request, then finish", why, SB_DRQ_SETTLE_US);
  raw_write(br, rp, 0x01);
  sb_wait_until(br, br->be.now_us(br->be.ctx) + 10u);
  raw_write(br, rp, 0x00);
  sb_wait_until(br, br->be.now_us(br->be.ctx) + SB_DRQ_SETTLE_US);
  br->stats.sb_card_stops++;
  br->in_card_stop = 0;
}

static void sb_arm_segment(isa8888_bridge *br);

/* Rule 5: the guest masked its channel (or has not unmasked it yet) while
   the card may ask for bytes.  A real 8237 would just leave DREQ waiting;
   here the real channel stays live and the card hears silence until the
   guest unmasks, stops or resets the card.  A ring stays armed (its data
   becomes silence); otherwise a silence buffer is armed (finish + arm, the
   short gap of a segment boundary): an auto-init ring with sb ring, else a
   segment that sb_service re-arms before it runs out. */
static void sb_hold(isa8888_bridge *br) {
  sb_run *r = &br->run;
  uint32_t n;
  int ring;
  if (r->hold || br->dead || !br->dma_ok)
    return;
  if (r->ring && br->armed) {
    n = r->ring_len;
    memset(br->scratch, 0x80, n);
    if (br->be.dma_write(br->be.ctx, 0, br->scratch, n) == 0)
      memcpy(br->shadow, br->scratch, n);
    ring = 1;
  } else {
    ring = br->cfg.sb_ring && br->be.ddma_arm_ring != NULL;
    n = ring ? SB_HOLD_RING : br->buf_size;
    if (n > br->buf_size)
      n = br->buf_size;
    memset(br->scratch, 0x80, n);
    if (ring) {
      if (br->armed)
        ddma_finish(br);
      if (br->dead)
        return;
      if (br->be.dma_write(br->be.ctx, 0, br->scratch, n) != 0 ||
          r6_guard(br, "ddma ring arm (hold)") != 0 ||
          br->be.ddma_arm_ring(br->be.ctx, (unsigned)br->cfg.dma, n) != 0) {
        logf_(br, ISA8888_LOG_ERROR, "SB: could not keep the DMA channel live on "
              "silence; the card's DREQ may stay pending (reboot before the next run)");
        return;
      }
      memcpy(br->shadow, br->scratch, n);
      br->armed = 1;
      br->stats.ddma_arms++;
    } else if (ddma_arm(br, br->scratch, n, 0) != 0) {
      logf_(br, ISA8888_LOG_ERROR, "SB: could not keep the DMA channel live on "
            "silence; the card's DREQ may stay pending (reboot before the next run)");
      return;
    }
    r->ring = 0;
  }
  r->hold = 1;
  r->hold_ring = ring;
  r->hold_len = n;
  r->hold_t0 = br->be.now_us(br->be.ctx);
  br->stats.sb_holds++;
}

static void sb_arm_segment(isa8888_bridge *br) {
  sb_run *r = &br->run;
  isa8888_dma_state st;
  uint32_t total, slack;
  uint64_t now, deadline;

  r->wait_unmask = 0;
  if (br->host.dma_get(br->host.ctx, (unsigned)br->cfg.dma, &st) != 0 ||
      st.masked || !dma_state_ok(br, &st)) {
    /* Nothing to play from (yet): the card still asks once its command
       lands, so keep the channel live on silence (rule 5) until the guest
       unmasks a usable channel, stops or resets the card. */
    r->wait_unmask = 1;
    sb_hold(br);
    return;
  }
  r->hold = 0;
  r->hold_ring = 0;
  map_from_state(&r->map, &st);

  if (r->into_block >= r->block)
    r->into_block %= r->block;
  r->ring = 0;
  /* Ring: only from the top of the guest's auto-init buffer, so the IT8888's
     reload address is the guest's base address (a real 8237 reloads there). */
  if (r->autoinit && br->cfg.sb_ring && br->be.ddma_arm_ring && st.autoinit &&
      st.cur_addr == st.base_addr && st.cur_count == st.base_count &&
      r->map.base_len <= br->buf_size && r->map.base_len >= 64u) {
    r->ring_len = r->map.base_len;
    stream_read(br, &r->map, 0, br->scratch, r->ring_len);
    if (br->dead || !br->dma_ok)
      goto fail;
    if (br->armed)
      ddma_finish(br);
    if (br->dead)
      goto fail;
    if (br->be.dma_write(br->be.ctx, 0, br->scratch, r->ring_len) != 0) {
      logf_(br, ISA8888_LOG_ERROR, "host DMA buffer write of %u bytes failed",
            (unsigned)r->ring_len);
      goto fail;
    }
    memcpy(br->shadow, br->scratch, r->ring_len);
    if (r6_guard(br, "ddma ring arm") != 0)
      goto fail;
    if (br->be.ddma_arm_ring(br->be.ctx, (unsigned)br->cfg.dma, r->ring_len) != 0) {
      logf_(br, ISA8888_LOG_ERROR, "ddma auto-init ring arm failed (ch %d, %u bytes)",
            br->cfg.dma, (unsigned)r->ring_len);
      goto fail;
    }
    br->armed = 1;
    br->stats.ddma_arms++;
    br->stats.sb_ring_arms++;
    r->ring = 1;
    r->seg_len = r->armed_len = r->ring_len;
    r->reported = 0;
    r->t0 = br->be.now_us(br->be.ctx);
    br->sb_just_started = 1;
    return;
  fail:
    r->active = 0;
    return;
  }
  if (r->autoinit) {
    /* Whole blocks up to sb_run_max, so the segment ends on an IRQ. */
    uint32_t k = br->cfg.sb_run_max / r->block;
    total = (k ? k : 1) * r->block;
    slack = br->cfg.sb_slack;
  } else {
    total = r->block;
    slack = 0; /* exact count: the real TC coincides with the card stopping */
  }
  r->seg_len = total - r->into_block;
  if (r->seg_len > br->buf_size)
    r->seg_len = br->buf_size;
  r->armed_len = r->seg_len + slack;
  if (r->armed_len > br->buf_size)
    r->armed_len = br->buf_size;
  r->reported = 0;

  stream_read(br, &r->map, 0, br->scratch, r->armed_len);
  now = br->be.now_us(br->be.ctx);
  if (r->autoinit)
    deadline = now + usec_for(r->seg_len + (r->armed_len - r->seg_len) * 3 / 4,
                              r->rate);
  else
    deadline = now + usec_for(r->seg_len, r->rate) + 250000u;
  if (ddma_arm(br, br->scratch, r->armed_len, deadline) != 0) {
    r->active = 0;
    return;
  }
  r->t0 = br->be.now_us(br->be.ctx);
  br->sb_just_started = 1;
}

static void sb_stop(isa8888_bridge *br) {
  ddma_finish(br);
  br->run.active = 0;
}

/* Bytes the card has consumed from the current segment by now. */
static uint32_t sb_estimate(isa8888_bridge *br, uint64_t now, uint64_t *el) {
  sb_run *r = &br->run;
  uint64_t elapsed = now > r->t0 ? now - r->t0 : 0;
  uint64_t est = (elapsed * r->rate) / 1000000u;
  uint32_t cap = r->silence ? r->block : r->armed_len;
  if (el)
    *el = elapsed;
  if (r->ring) /* never ends by itself; 2^32 bytes is days of audio */
    return est > 0xFFFFFFF0u ? 0xFFFFFFF0u : (uint32_t)est;
  return est > cap ? cap : (uint32_t)est;
}

/* Apply progress up to `est` to the emulated 8237 and the block counter.
   Returns the number of block boundaries crossed. */
static unsigned sb_account(isa8888_bridge *br, uint32_t est) {
  sb_run *r = &br->run;
  unsigned crossed = 0;
  uint32_t delta;
  if (est <= r->reported)
    return 0;
  delta = est - r->reported;
  r->reported = est;
  dma_advance(br, delta);
  r->into_block += delta;
  while (r->into_block >= r->block) {
    r->into_block -= r->block;
    crossed++;
  }
  return crossed;
}

/* Re-copy the part of the stream the card is about to play: games refill
   their buffer after every IRQ and the IT8888 reads the host copy. */
static void sb_refresh(isa8888_bridge *br, uint32_t est) {
  sb_run *r = &br->run;
  uint32_t n, first, last;
  if (est >= r->armed_len)
    return;
  n = r->armed_len - est;
  if (n > 16384u)
    n = 16384u;
  stream_read(br, &r->map, est, br->scratch, n);
  if (memcmp(br->scratch, br->shadow + est, n) == 0)
    return;
  first = 0;
  while (br->scratch[first] == br->shadow[est + first])
    first++;
  last = n - 1;
  while (br->scratch[last] == br->shadow[est + last])
    last--;
  if (br->be.dma_write(br->be.ctx, est + first, br->scratch + first,
                       last - first + 1) == 0)
    memcpy(br->shadow + est + first, br->scratch + first, last - first + 1);
}

/* Ring: the IT8888 reads the host buffer as a real 8237 would read guest
   memory, live.  Mirror every guest change into it (one span per call). */
static void sb_ring_refresh(isa8888_bridge *br) {
  sb_run *r = &br->run;
  uint32_t first, last, n = r->ring_len;
  stream_read(br, &r->map, 0, br->scratch, n);
  if (memcmp(br->scratch, br->shadow, n) == 0)
    return;
  first = 0;
  while (br->scratch[first] == br->shadow[first])
    first++;
  last = n - 1;
  while (br->scratch[last] == br->shadow[last])
    last--;
  if (br->be.dma_write(br->be.ctx, first, br->scratch + first,
                       last - first + 1) == 0) {
    memcpy(br->shadow + first, br->scratch + first, last - first + 1);
    br->stats.sb_ring_writes++;
  }
}

static void sb_service(isa8888_bridge *br) {
  sb_run *r = &br->run;
  uint64_t now, elapsed;
  uint32_t est;

  if (!r->active)
    return;
  now = br->be.now_us(br->be.ctx);
  if (r->stopping) {
    /* DAh: the card is past its last byte; finish (rule 5). */
    if (now >= r->stop_at) {
      ddma_finish(br);
      r->active = 0;
      r->stopping = 0;
    }
    return;
  }
  if (r->hold) {
    /* Silence segment: re-arm before the card reaches its end. */
    if (!r->hold_ring && br->armed &&
        now - r->hold_t0 >= (uint64_t)usec_for(r->hold_len / 4u * 3u, r->rate ? r->rate : 11025u)) {
      memset(br->scratch, 0x80, r->hold_len);
      if (ddma_arm(br, br->scratch, r->hold_len, 0) == 0)
        r->hold_t0 = br->be.now_us(br->be.ctx);
    }
    return;
  }
  if (r->paused || r->wait_unmask)
    return;
  est = sb_estimate(br, now, &elapsed);

  if (r->silence) {
    if (est >= r->block) {
      r->active = 0;
      irq_raise(br);
    }
    return;
  }

  if (!r->autoinit) {
    /* Single cycle.  The count is exact, so the card stops by itself; wait
       a little past the predicted end so we never cut it short, then finish
       (rule 2) and deliver the IRQ. */
    if (elapsed >= (uint64_t)usec_for(r->seg_len, r->rate) +
                       br->cfg.sb_single_guard_us) {
      ddma_finish(br);
      sb_account(br, r->seg_len);
      r->active = 0;
      if (!br->dead)
        irq_raise(br);
      return;
    }
    if (est > r->seg_len)
      est = r->seg_len;
    if (est == r->seg_len && est > 0)
      est--; /* hold the last byte (and TC) back until the finish above */
    sb_account(br, est);
    sb_refresh(br, est);
    return;
  }

  if (r->ring) {
    unsigned crossed = sb_account(br, est);
    if (crossed && r->exit_auto) {
      /* Rule 5: the card's last block ends within one block of here (its
         block phase can differ from ours after a silence hold); finish
         after that.  The ring keeps feeding it meanwhile. */
      r->stopping = 1;
      r->stop_at = now + usec_for(r->block, r->rate) + SB_STOP_GUARD_US;
      irq_raise(br);
      return;
    }
    sb_ring_refresh(br);
    if (crossed)
      irq_raise(br);
    return;
  }

  /* Auto-init. */
  {
    unsigned crossed = sb_account(br, est);
    if (crossed && r->exit_auto) {
      /* Rule 5: as for the ring, finish one block + guard from here.  The
         segment must still hold a block or more for the card's last bytes:
         if not, re-arm from the 8237 shadow first (segment boundary). */
      if (r->armed_len < est + r->block + 1024u) {
        ddma_finish(br);
        if (br->dead) {
          r->active = 0;
          return;
        }
        sb_arm_segment(br);
        if (!r->active)
          return;
      }
      r->stopping = 1;
      r->stop_at = br->be.now_us(br->be.ctx) + usec_for(r->block, r->rate) + SB_STOP_GUARD_US;
      irq_raise(br);
      return;
    }
    if (est >= r->seg_len) {
      /* End of this segment: the card is already eating into the slack.
         Mask, then re-arm from exactly where the 8237 shadow now stands. */
      ddma_finish(br);
      if (br->dead) {
        r->active = 0;
        return;
      }
      sb_arm_segment(br);
    } else {
      sb_refresh(br, est);
    }
    if (crossed)
      irq_raise(br);
  }
}

static void sb_start(isa8888_bridge *br, int autoinit, uint32_t bytes,
                     uint32_t rate, int silence) {
  sb_run *r = &br->run;
  if (r->active)
    sb_stop(br);
  if (br->dead || bytes == 0)
    return;
  if (rate == 0)
    rate = 11025; /* DSP default when the game never set a time constant */
  memset(r, 0, sizeof(*r));
  r->active = 1;
  r->autoinit = autoinit;
  r->silence = silence;
  r->block = bytes;
  r->rate = rate;
  if (silence) {
    r->t0 = br->be.now_us(br->be.ctx);
    br->sb_just_started = 1;
    return;
  }
  if (br->cfg.dma < 0 || !br->dma_ok) {
    warn_once(br, WARN_NO_DMA,
              "SB DMA playback requested but DMA is not available in the bridge");
    r->active = 0;
    return;
  }
  sb_arm_segment(br);
}

/* D0h.  The card stops after one more byte, which the still-live channel
   serves (rule 5): no finish here, ring or segment.  The clock stops. */
static void sb_pause(isa8888_bridge *br) {
  sb_run *r = &br->run;
  if (!r->active || r->paused || r->silence || r->stopping)
    return;
  if (!r->wait_unmask && !r->hold && br->armed) {
    uint32_t est = sb_estimate(br, br->be.now_us(br->be.ctx), NULL);
    if (!r->ring && est > r->seg_len)
      est = r->seg_len;
    sb_account(br, est);
  }
  r->paused = 1;
}

static void sb_continue(isa8888_bridge *br) {
  sb_run *r = &br->run;
  if (!r->active || !r->paused)
    return;
  r->paused = 0;
  /* The card asks again once D4h lands.  sb_arm_segment looks at the guest's
     channel: still masked -> silence hold (rule 5), else re-arm from the
     8237 shadow (the old segment's finish is safe: the card was idle). */
  if (r->ring && br->armed && !r->hold && !r->wait_unmask) {
    /* Resume the clock where the pause left the 8237 shadow. */
    r->t0 = br->be.now_us(br->be.ctx) -
            ((uint64_t)r->reported * 1000000u) / r->rate;
    return;
  }
  sb_arm_segment(br);
}

static uint32_t sb_tc_to_rate(uint8_t tc) { return 1000000u / (256u - tc); }

/* Called with a complete DSP command, before its last byte reaches the card,
   so the DDMA channel is armed before the card raises DREQ. */
static void sb_exec(isa8888_bridge *br) {
  const uint8_t *a = br->dsp_args;
  uint8_t c = br->dsp_cmd;
  uint32_t len16 = ((uint32_t)a[0] | ((uint32_t)a[1] << 8)) + 1u;
  uint32_t rate = br->sb_tc_rate;

  if (c >= 0xB0 && c <= 0xBF) {
    warn_once(br, WARN_SB_16BIT,
              "16-bit SB16 DMA (DSP Bxh) is not supported yet");
    return;
  }
  if (c >= 0xC0 && c <= 0xCF) {
    uint32_t n = ((uint32_t)a[1] | ((uint32_t)a[2] << 8)) + 1u;
    if (c & 0x08) {
      warn_once(br, WARN_SB_RECORD, "SB recording is not supported yet");
      return;
    }
    if (br->sb16_rate)
      rate = br->sb16_rate * ((a[0] & 0x20) ? 2u : 1u);
    sb_start(br, (c & 0x04) != 0, n, rate, 0);
    return;
  }
  switch (c) {
  case 0x40:
    br->sb_tc_rate = sb_tc_to_rate(a[0]);
    break;
  case 0x41: case 0x42:
    br->sb16_rate = ((uint32_t)a[0] << 8) | a[1];
    break;
  case 0x48:
    br->sb_block = len16;
    break;
  case 0x14:
    sb_start(br, 0, len16, rate, 0);
    break;
  case 0x74: case 0x75: /* 4-bit ADPCM: two samples per DMA byte */
    sb_start(br, 0, len16, rate / 2, 0);
    break;
  case 0x76: case 0x77: /* 2.6-bit ADPCM */
    sb_start(br, 0, len16, rate / 3, 0);
    break;
  case 0x16: case 0x17: /* 2-bit ADPCM */
    sb_start(br, 0, len16, rate / 4, 0);
    break;
  case 0x91:
    br->dsp_highspeed = 1;
    sb_start(br, 0, br->sb_block, rate, 0);
    break;
  case 0x1C:
    sb_start(br, 1, br->sb_block, rate, 0);
    break;
  case 0x90:
    br->dsp_highspeed = 1;
    sb_start(br, 1, br->sb_block, rate, 0);
    break;
  case 0x7D:
    sb_start(br, 1, br->sb_block, rate / 2, 0);
    break;
  case 0x7F:
    sb_start(br, 1, br->sb_block, rate / 3, 0);
    break;
  case 0x1F:
    sb_start(br, 1, br->sb_block, rate / 4, 0);
    break;
  case 0x80:
    sb_start(br, 0, len16, rate, 1);
    break;
  case 0x24: case 0x2C: case 0x98: case 0x99:
    warn_once(br, WARN_SB_RECORD, "SB recording is not supported yet");
    break;
  case 0xD0:
    sb_pause(br);
    break;
  case 0xD4:
    sb_continue(br);
    break;
  case 0xDA:
    if (br->run.active && br->run.autoinit)
      br->run.exit_auto = 1;
    break;
  case 0xF2:
    irq_raise(br);
    break;
  default:
    break;
  }
}

static void sb_dsp_reset(isa8888_bridge *br) {
  /* The guest's reset 1 reached the card while the channel was live: give
     that channel time to serve the card's last request (rule 5). */
  if (br->run.active && br->armed && br->t_reset_hi)
    sb_wait_until(br, br->t_reset_hi + SB_DRQ_SETTLE_US);
  sb_stop(br);
  br->dsp_in_cmd = 0;
  br->dsp_highspeed = 0;
  br->sb_tc_rate = 0;
  br->sb16_rate = 0;
  br->sb_block = 0;
  irq_lower(br);
}

static void sb_write(isa8888_bridge *br, uint16_t port, uint8_t val) {
  uint16_t off = (uint16_t)(port - br->cfg.base);
  br->sb_just_started = 0;
  if (off == SB_RESET) {
    if (val & 1) {
      br->dsp_reset_high = 1;
    } else if (br->dsp_reset_high) {
      br->dsp_reset_high = 0;
      sb_dsp_reset(br);
    }
  } else if (off == SB_WRITE && !br->dsp_highspeed) {
    if (!br->dsp_in_cmd) {
      br->dsp_cmd = val;
      br->dsp_need = dsp_arg_count(val);
      br->dsp_have = 0;
      memset(br->dsp_args, 0, sizeof(br->dsp_args));
      if (br->dsp_need)
        br->dsp_in_cmd = 1;
      else
        sb_exec(br);
    } else {
      br->dsp_args[br->dsp_have++] = val;
      if (br->dsp_have >= br->dsp_need) {
        br->dsp_in_cmd = 0;
        sb_exec(br);
      }
    }
  }
  raw_write(br, port, val);
  if (off == SB_RESET && (val & 1))
    br->t_reset_hi = br->be.now_us(br->be.ctx);
  /* The card starts clocking when the last command byte lands. */
  if (br->sb_just_started && br->run.active)
    br->run.t0 = br->be.now_us(br->be.ctx);
  br->sb_just_started = 0;
}

static uint8_t sb_read(isa8888_bridge *br, uint16_t port) {
  uint16_t off = (uint16_t)(port - br->cfg.base);
  uint8_t v = raw_read(br, port);
  if (off == SB_RSTAT)
    irq_lower(br); /* reading 2xEh acknowledges the 8-bit IRQ */
  return v;
}

/* ----------------------------------------------------------------- public */

void isa8888_config_defaults(isa8888_config *cfg, int card) {
  memset(cfg, 0, sizeof(*cfg));
  cfg->card = card;
  cfg->irq = -1;
  cfg->dma = -1;
  if (card == ISA8888_CARD_GUS) {
    cfg->base = 0x240;
    cfg->irq = 5;
    cfg->dma = 1;
    cfg->gus_pio_word = 1; /* proven 2026-12-11: 96% speed, clean sound */
    cfg->gus_pio_dword = 1; /* io-timing 2026-12-11: 32-bit upload write verified */
  } else if (card == ISA8888_CARD_SB) {
    cfg->base = 0x220;
    cfg->irq = 5;
    cfg->dma = 1;
    cfg->slow_stop_us = 20000; /* sb-step-test's 20 ms stop */
  }
}

int isa8888_config_add_range(isa8888_config *cfg, uint16_t first, uint16_t last,
                             uint16_t host_first) {
  isa8888_port_range *r;
  if (cfg->n_ranges >= ISA8888_MAX_RANGES || last < first)
    return -1;
  r = &cfg->ranges[cfg->n_ranges++];
  r->guest_first = first;
  r->guest_last = last;
  r->host_first = host_first;
  return 0;
}

int isa8888_config_parse_ports(isa8888_config *cfg, const char *spec,
                               uint16_t alias) {
  const char *p = spec;
  while (p && *p) {
    char *end;
    unsigned long first, last, host;
    while (*p == ' ' || *p == ',' || *p == ';')
      p++;
    if (!*p)
      break;
    first = strtoul(p, &end, 16);
    if (end == p)
      return -1;
    last = first;
    p = end;
    if (*p == '-') {
      p++;
      last = strtoul(p, &end, 16);
      if (end == p)
        return -1;
      p = end;
    }
    host = first + alias;
    if (*p == ':') { /* explicit real port for the first guest port */
      p++;
      host = strtoul(p, &end, 16);
      if (end == p)
        return -1;
      p = end;
    }
    if (*p && *p != ' ' && *p != ',' && *p != ';')
      return -1;
    if (first > 0xFFFF || last > 0xFFFF || last < first ||
        host + (last - first) > 0xFFFF)
      return -1;
    if (isa8888_config_add_range(cfg, (uint16_t)first, (uint16_t)last,
                                 (uint16_t)host) != 0)
      return -1;
  }
  return 0;
}

isa8888_bridge *isa8888_create(const isa8888_config *cfg,
                               const isa8888_backend *be,
                               const isa8888_host *host) {
  isa8888_bridge *br;
  if (!cfg || !be || !host || !be->port_read || !be->port_write ||
      !be->now_us || !be->sleep_ms)
    return NULL;
  br = (isa8888_bridge *)calloc(1, sizeof(*br));
  if (!br)
    return NULL;
  br->cfg = *cfg;
  br->be = *be;
  br->host = *host;
  br->gus_mixctl = 0x0B; /* GF1 power-on: line out on, IRQ latches enabled */

  /* The driver's init puts the IT8888's own DDMA slave registers at real
     ports 8380-83FF (cfg40-4C, channel 0 at 8380).  A passthrough range that
     lands there would turn guest writes (OPL at 388h + 8000h, for example)
     into DDMA register writes, so refuse to start rather than risk it. */
  {
    int i;
    for (i = 0; i < br->cfg.n_ranges; i++) {
      const isa8888_port_range *r = &br->cfg.ranges[i];
      uint32_t lo = r->host_first;
      uint32_t hi = lo + (uint32_t)(r->guest_last - r->guest_first);
      if (lo <= ISA8888_DDMA_REG_LAST && hi >= ISA8888_DDMA_REG_FIRST) {
        logf_(br, ISA8888_LOG_ERROR,
              "ports %03X-%03X map to real %04X-%04X, inside the IT8888 DDMA "
              "registers %04X-%04X. Use e.g. %03X-%03X:%04X. Bridge not "
              "started.",
              r->guest_first, r->guest_last, (unsigned)lo, (unsigned)hi,
              ISA8888_DDMA_REG_FIRST, ISA8888_DDMA_REG_LAST,
              r->guest_first, r->guest_last, r->guest_first + 0x8400u);
        free(br);
        return NULL;
      }
    }
  }

  if (!br->cfg.ddma_rate) br->cfg.ddma_rate = 120000;
  if (!br->cfg.dma_settle_ms) br->cfg.dma_settle_ms = 1;
  if (!br->cfg.dma_poll_ms) br->cfg.dma_poll_ms = 1;
  if (!br->cfg.dma_min_gap_ms) br->cfg.dma_min_gap_ms = 2;
  if (!br->cfg.status_poll_ticks) br->cfg.status_poll_ticks = 2;
  if (!br->cfg.dma_timeout_ms) br->cfg.dma_timeout_ms = 3000;
  if (!br->cfg.sb_run_max) br->cfg.sb_run_max = 32768;
  if (!br->cfg.sb_slack) br->cfg.sb_slack = 2048;
  if (!br->cfg.sb_single_guard_us) br->cfg.sb_single_guard_us = 3000;

  if (br->cfg.card == ISA8888_CARD_GENERIC)
    br->cfg.dma = -1;
  if (br->cfg.card == ISA8888_CARD_GUS && br->cfg.gus_upload_ddma && br->cfg.dma >= 0 &&
      !be->ddma_arm_start) {
    logf_(br, ISA8888_LOG_WARN,
          "gus upload = ddma refused: this it8888vdma does not report DDMA "
          "config settle (GET_FEATURES bit 2). Using PIO uploads.");
    br->cfg.gus_upload_ddma = 0;
  }
  if (br->cfg.dma >= 0) {
    /* Rule 3: never unmask a channel nothing drives (the channel-0 freeze). */
    if (br->cfg.dma != 1 && br->cfg.dma != 3) {
      logf_(br, ISA8888_LOG_ERROR,
            "DMA channel %d refused: only 8-bit channels 1 and 3 are "
            "supported. DMA disabled.", br->cfg.dma);
      br->cfg.dma = -1;
    } else if (br->cfg.card == ISA8888_CARD_GUS && !br->cfg.gus_upload_ddma) {
      /* PIO uploads: no host DMA buffer, no DDMA, nothing allocated in the
         driver.  Only the emulated 8237 and guest memory are needed. */
      if (!host->dma_get || !host->dma_set || !host->mem_read)
        br->cfg.dma = -1;
      else {
        br->buf_size = ISA8888_DMA_MAX;
        br->dram_shadow = (uint8_t *)malloc(0x100000u);
        br->dram_valid = (uint8_t *)calloc(1, 0x100000u / 8u);
        if (br->be.port_batch && !br->cfg.gus_batch_off)
          br->bq = (isa8888_port_op *)malloc(ISA8888_BATCH_MAX * sizeof(isa8888_port_op));
        logf_(br, ISA8888_LOG_INFO, "GUS uploads: %s",
              br->bq ? "batched port writes (it8888vdma PORT_BATCH)"
                     : br->cfg.gus_batch_off ? "one driver call per port write (gus batch = off)"
                     : "one driver call per port write (this it8888vdma has no PORT_BATCH)");
        logf_(br, ISA8888_LOG_INFO, "GUS uploads: %s",
              br->cfg.gus_pio_dword && br->be.port_write32
                  ? "one 32-bit write per changed byte (gus pio dword)"
                  : br->cfg.gus_pio_word && br->be.port_write16
                        ? "16-bit address write + data write per changed byte"
                        : "address and data byte writes per changed byte");
        if (!br->dram_shadow || !br->dram_valid) {
          isa8888_destroy(br);
          return NULL;
        }
      }
    } else if (!be->dma_buf_size || !be->dma_write || !be->ddma_arm_start ||
               !be->ddma_finish || !host->dma_get || !host->dma_set ||
               !host->mem_read) {
      br->cfg.dma = -1;
    } else {
      br->buf_size = be->dma_buf_size(be->ctx);
      if (br->buf_size > ISA8888_DMA_MAX)
        br->buf_size = ISA8888_DMA_MAX;
      if (br->cfg.card == ISA8888_CARD_GUS) {
        /* For the fall-back to PIO uploads after a failed DDMA upload. */
        br->dram_shadow = (uint8_t *)malloc(0x100000u);
        br->dram_valid = (uint8_t *)calloc(1, 0x100000u / 8u);
        if (!br->dram_shadow || !br->dram_valid) {
          isa8888_destroy(br);
          return NULL;
        }
      }
      if (br->buf_size < 4096) {
        logf_(br, ISA8888_LOG_ERROR,
              "no usable host DMA buffer below 16 MB. DMA disabled.");
        br->cfg.dma = -1;
      }
    }
  }
  if (br->cfg.card == ISA8888_CARD_GUS) {
    br->gv = (uint8_t *)malloc(0x100000u);
    br->gv_valid = (uint8_t *)calloc(1, 0x100000u / 8u);
    br->gv_dma = (uint8_t *)calloc(1, 0x100000u / 8u);
    if (!br->gv || !br->gv_valid || !br->gv_dma) {
      isa8888_destroy(br);
      return NULL;
    }
  }
  if (br->cfg.dma >= 0) {
    br->shadow = (uint8_t *)calloc(1, br->buf_size);
    br->scratch = (uint8_t *)calloc(1, br->buf_size);
    if (!br->shadow || !br->scratch) {
      isa8888_destroy(br);
      return NULL;
    }
    if (br->cfg.sb_run_max + br->cfg.sb_slack > br->buf_size)
      br->cfg.sb_run_max = br->buf_size - br->cfg.sb_slack;
    br->dma_ok = 1;
  }

  if (br->cfg.card == ISA8888_CARD_GUS &&
      (!map_port(br, (uint16_t)(br->cfg.base + GUS_IRQSTAT), NULL) ||
       !map_port(br, (uint16_t)(br->cfg.base + GUS_DATAHI), NULL)))
    warn_once(br, WARN_UNMAPPED,
              "GUS profile: base+006h and base+105h must both be in the "
              "passthrough port list");
  if (br->cfg.card == ISA8888_CARD_SB &&
      !map_port(br, (uint16_t)(br->cfg.base + SB_WRITE), NULL))
    warn_once(br, WARN_UNMAPPED,
              "SB profile: base+0Ch must be in the passthrough port list");
  return br;
}

/* Leave the card quiet when the emulator lets go of it (exit, reset): a
   running GF1 keeps looping whatever voice was active.  Same writes as
   it8888ctl gus-voice-stop (voice select base+102h, reg 00h = 03h stop,
   reg 0Dh = 03h volume ramp stop) for all 32 voices, then the master reset
   (reg 4Ch = 00h) that gus_enable_dac_sequence starts with; the card stays
   in reset, DAC off, until the next program initialises it.  Only ports in
   base+102h..105h (real 8342-8345). */
static void gus_silence(isa8888_bridge *br) {
  uint16_t base = br->cfg.base;
  uint16_t sel = (uint16_t)(base + GUS_REGSEL), hi = (uint16_t)(base + GUS_DATAHI);
  unsigned v;
  if (br->dead || !map_port(br, (uint16_t)(base + 0x102), NULL) || !map_port(br, hi, NULL))
    return;
  logf_(br, ISA8888_LOG_DEBUG, "GUS: stopping all voices and putting the GF1 in reset");
  for (v = 0; v < 32; ++v) {
    raw_write(br, (uint16_t)(base + 0x102), (uint8_t)v);
    raw_write(br, sel, 0x00);
    raw_write(br, hi, 0x03);
    raw_write(br, sel, 0x0D);
    raw_write(br, hi, 0x03);
  }
  raw_write(br, sel, GUS_REG_RESET);
  raw_write(br, hi, 0x00);
  br->be.sleep_ms(br->be.ctx, 1);
  if (br->dram_valid)
    memset(br->dram_valid, 0, 0x100000u / 8u);
}
void isa8888_destroy(isa8888_bridge *br) {
  if (!br)
    return;
  gus_skip_flush(br);
  isa8888_quiesce(br);
  if (br->cfg.card == ISA8888_CARD_GUS)
    gus_silence(br);
  free(br->shadow);
  free(br->scratch);
  free(br->bq);
  free(br->dram_shadow);
  free(br->dram_valid);
  free(br->gv);
  free(br->gv_valid);
  free(br->gv_dma);
  free(br);
}

int isa8888_owns_port(const isa8888_bridge *br, uint16_t port) {
  return map_port(br, port, NULL);
}

uint8_t isa8888_io_read(isa8888_bridge *br, uint16_t port) {
  if (br->dead)
    return 0xFF;
  if (br->cfg.card == ISA8888_CARD_GUS)
    return gus_read(br, port);
  if (br->cfg.card == ISA8888_CARD_SB)
    return sb_read(br, port);
  return raw_read(br, port);
}

void isa8888_io_write(isa8888_bridge *br, uint16_t port, uint8_t val) {
  if (br->dead)
    return;
  if (br->cfg.card == ISA8888_CARD_GUS)
    gus_write(br, port, val);
  else if (br->cfg.card == ISA8888_CARD_SB)
    sb_write(br, port, val);
  else
    raw_write(br, port, val);
}

void isa8888_dma_mask_event(isa8888_bridge *br, unsigned ch, int masked) {
  if (br->dead || br->cfg.dma < 0 || ch != (unsigned)br->cfg.dma)
    return;
  if (br->cfg.card == ISA8888_CARD_GUS) {
    if (!masked && br->gus_kick_pending)
      gus_run_transfer(br, br->gus_kick_val);
  } else if (br->cfg.card == ISA8888_CARD_SB) {
    sb_run *r = &br->run;
    if (!r->active || r->silence)
      return;
    if (masked) {
      /* The guest stopped the channel under a running transfer.  Rule 5:
         no finish while the card may ask; it hears silence instead.  A
         paused card is idle, a stopping one finishes its last block. */
      r->wait_unmask = 1;
      if (!r->paused && !r->stopping)
        sb_hold(br);
    } else if (r->wait_unmask && !r->paused && !r->stopping) {
      sb_arm_segment(br);
    } else if (r->stopping) {
      r->wait_unmask = 0;
    }
  }
}

/* An extra status poll between ticks (gus irq poll us): a wave IRQ reaches
   the guest sooner.  Duke 3D streams through rollover voices, which play on
   past their end until the guest's handler moves them (2026-12-12 trace:
   10 ms buffers, IRQ seen up to 2 emulated ms late by the 2 ms tick poll). */
void isa8888_poll_irq(isa8888_bridge *br) {
  if (!br || br->dead || br->cfg.card != ISA8888_CARD_GUS || br->cfg.irq < 0)
    return;
  br->stats.irq_polls++;
  gus_poll_status(br);
}

void isa8888_tick(isa8888_bridge *br) {
  if (br->dead)
    return;
  if (br->cfg.card == ISA8888_CARD_GUS)
    gus_tick(br);
  else if (br->cfg.card == ISA8888_CARD_SB)
    sb_service(br);
}

void isa8888_quiesce(isa8888_bridge *br) {
  /* Rule 5: a playing (or held) card is stopped while its channel is live. */
  if (br->cfg.card == ISA8888_CARD_SB && br->run.active && !br->run.silence)
    sb_card_stop(br, "emulator letting go of the card");
  ddma_finish(br);
  /* Rule 6: never leave a card write as the last cycle (the next process's
     first config read would follow it: the 16:28 freeze). */
  if (!br->dead)
    r6_guard(br, "letting go of the card");
  br->run.active = 0;
  br->gus_kick_pending = 0;
}

int isa8888_is_dead(const isa8888_bridge *br) { return br->dead; }

int isa8888_gus_uploads_ddma(const isa8888_bridge *br) {
  return br && br->cfg.card == ISA8888_CARD_GUS && br->dma_ok && br->cfg.gus_upload_ddma;
}

void isa8888_get_stats(const isa8888_bridge *br, isa8888_stats *out) {
  *out = br->stats;
}

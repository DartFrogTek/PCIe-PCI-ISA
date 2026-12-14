/*
 * Host-side tests for the bridge core.  No hardware: a simulated clock, a
 * simulated IT8888 DDMA channel, a simulated GF1 and a simulated SB DSP stand
 * in for the driver, and a fake 8237 + guest RAM stand in for the emulator.
 *
 * The simulation also polices the bring-up rules: any bridge access between
 * "terminal count observed" and "finish", and any byte the card would have
 * pulled past the armed count, is recorded as a violation.
 *
 *   cc -std=c99 -I../core test_bridge.c ../core/isa8888_bridge.c -o test_bridge
 */
#include "isa8888_bridge.h"

/* 2026-12-13: which card accesses are the guest's.  Every guest access in
   these tests goes through isa8888_io_read/write; the bridge's stop at exit
   runs inside isa8888_quiesce/destroy.  A card write outside both while the
   simulated SB is in a DMA transfer is a bridge-originated write during DMA
   (the 23:33 irqtime wedge): the invariant below fails the test on any. */
static int g_gio, g_exiting;
static unsigned g_bw_dma, g_gw_dma, g_mix_polls_seen; /* totals over every test */
static uint8_t t_io_read(isa8888_bridge *br, uint16_t port) {
  uint8_t v;
  g_gio = 1;
  v = isa8888_io_read(br, port);
  g_gio = 0;
  return v;
}
static void t_io_write(isa8888_bridge *br, uint16_t port, uint8_t val) {
  g_gio = 1;
  isa8888_io_write(br, port, val);
  g_gio = 0;
}
static void t_quiesce(isa8888_bridge *br) { g_exiting = 1; isa8888_quiesce(br); g_exiting = 0; }
static void t_destroy(isa8888_bridge *br) { g_exiting = 1; isa8888_destroy(br); g_exiting = 0; }
#define isa8888_io_read t_io_read
#define isa8888_io_write t_io_write
#define isa8888_quiesce t_quiesce
#define isa8888_destroy t_destroy

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALIAS 0x8000
#define DDMA_SIM_RATE 110000u /* bytes/s, as measured on 2026-12-01 */

static int failures;
#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      failures++;                                                              \
      printf("  FAIL %s:%d: ", __FILE__, __LINE__);                            \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

/* ------------------------------------------------------------ simulation */

typedef struct sim {
  uint64_t now;
  int card; /* isa8888_card */

  /* host DMA buffer + DDMA channel */
  uint8_t hbuf[65536];
  int armed;
  uint32_t count, pos;
  unsigned arm_ch;
  int finish_gone; /* make the next finish report a dead bridge */
  unsigned arms, finishes;
  int ring_mode;      /* armed with 8237 auto-init: wraps to 0 at the count */
  uint32_t io_stall_us; /* the next port read takes this long */
  unsigned ring_arms;

  /* rule police */
  int tc_seen_unfinished; /* bridge saw TC and has not finished yet */
  unsigned v_io_after_tc;
  unsigned v_overrun;      /* card wanted a byte past the armed count */
  unsigned v_early_finish; /* finish cut a single-cycle block short (and no re-arm followed) */
  int early_pending;       /* such a finish, waiting to see whether an arm follows at once */
  uint64_t early_at;
  unsigned v_bad_port;
  uint16_t last_port; /* last real port the bridge touched */
  uint8_t last_wval;  /* last value written */
  unsigned v_kick_unarmed; /* GF1 41h bit 0 written with no channel armed */
  unsigned g_kicks;        /* GF1 41h writes with bit 0 set */
  int arm_fail;            /* make the next arm fail */
  uint32_t poll_stall_us;  /* the next GF1 41h read takes this long (IT8888 retrying) */
  /* GF1 DRAM as addressed by the card (DDMA lands at reg 42h << 4, PIO
     pokes at 44h:43h) */
  uint8_t gdram[0x100000];
  uint16_t g_r42, g_r43, g_r44;
  unsigned g_resets;  /* reg 4Ch written with 00h */
  unsigned word_writes;
  unsigned g_stops;   /* voice reg 00h written with 03h */
  uint64_t g_tc_at;   /* when the GF1 reached TC (0 = not yet) */
  uint64_t max_tc_gap; /* longest TC -> finish time, us */
  uint64_t last_finish_at, min_finish_to_arm; /* us */

  /* GF1 */
  uint8_t g_reg, g_ctrl, g_tc, g_irqstat;
  uint8_t g_vsel, g_vctrl[32];
  uint32_t g_vpos[32];  /* voice position (20-bit DRAM address) for 8A/8B reads */
  int g_dma_active;
  uint64_t g_last;
  uint8_t dram[65536];
  uint32_t dram_n;

  /* SB DSP */
  uint8_t s_cmd, s_args[3], s_need, s_have, s_in;
  int s_w16;              /* SB16 Bxh transfer: block-end IRQ in 82h bit 1, acknowledged by 2xFh */
  unsigned s_ack16, s_rstat_w16; /* 2xFh reads; 2xEh reads during a 16-bit transfer */
  uint32_t s_sr;          /* SB16 41h sample rate */
  uint64_t s_irq_at;      /* g_sim_irq_late_us: the block-end IRQ shows at this time */
  uint32_t s_rate, s_block, s_left;
  int s_playing, s_auto, s_irq;
  unsigned s_blocks;       /* block ends the simulated card reached */
  uint64_t s_last;
  uint64_t s_frac;
  uint8_t *played;
  uint32_t played_n, played_cap;
  uint64_t s_stall_us;
  /* card DREQ (PicoGUS v4.1.1 sbdsp.cpp): a byte request outstanding.  D0h
     and a DSP reset stop playing but keep it until one more byte is served;
     only a block end with auto-init off (single cycle, DAh) drops it. */
  int s_req;
  uint64_t strand_since;   /* request pending with no live channel since */
  int strand_flag;
  unsigned v_strand;       /* request left pending > 20 ms under no live channel */
  unsigned s_resets;       /* DSP reset writes (2x6h = 1) the card saw */
  unsigned s_resets_live;  /* ... of them while the channel was live */
  /* rule 6 (2026-12-12, port-cfg-probe 12/12 vs 3/3): in SB mode a DDMA call
     (the driver's config read and window writes) as the next bus cycle after
     a card write wedges the IT8888/IT8893. */
  int r6_lastw;            /* the last card access was a write */
  unsigned v_wedge;        /* DDMA calls (or a next process) right after a card write */
  unsigned g_noread;       /* GUS: DDMA arms right after a card write (the driver's rule 6 "no read"; not a wedge) */
  uint32_t r6_stall_us;    /* the next read that follows a card write takes this long */
  /* session ring (2026-12-13) */
  int s_ppm;               /* card clock against the host (21:16 measured -932) */
  uint8_t mix_idx;         /* mixer index (base+4) */
  int mix_dead;            /* mixer 82h reads FFh */
  unsigned mix_writes;
  unsigned dsp_writes;     /* writes to 2xCh the card saw */
  unsigned ddma_after_dsp; /* DDMA calls (arm, ring arm, finish) after the first DSP write */
  unsigned arm_after_40;   /* ... of them arms right after a complete 40h xx */
  unsigned fin_after_w;    /* finishes whose previous card access was a write */
  int arm_s_in;            /* the last arm came between a DSP command's bytes */
  int stopped;             /* backend stop_all called: every later call is a violation */
  unsigned v_after_stop;   /* backend calls after stop_all */
  unsigned log_trace;      /* "trace ..." log lines */
  unsigned log_ring_path;  /* "SB ring: armed" lines that carry the backend's arm path (2026-12-14) */
  unsigned io_total;       /* port reads + writes the card saw */
  unsigned bw_dma;         /* card writes by the bridge on its own while the SB was in DMA (must be 0) */
  unsigned gw_dma;         /* the guest's card writes while the SB was in DMA */
  unsigned mix_idx_w;      /* writes to 2x4 */
  /* oracle (2026-12-13): what a real SB + 8237 plays is guest RAM at
     o_base + (k mod o_len) at the moment it takes byte k of the transfer */
  int o_on;
  uint32_t o_base, o_len, o_lag; /* o_lag: the virtual card runs this far behind */
  uint64_t o_k, o_cmp, o_mis;
  unsigned o_runs;
  int o_in;
  uint64_t dmaw_bytes;     /* host-buffer bytes written */
  unsigned dmaw_calls;

  /* emulator side */
  uint8_t ram[1 << 20];
  isa8888_dma_state dma;
  unsigned irq_raised;
  int irq_line;
  unsigned log_errors;
} sim;

static void sim_gus_advance(sim *s) {
  uint64_t dt = s->now - s->g_last;
  s->g_last = s->now;
  if (!s->g_dma_active || !s->armed)
    return;
  {
    uint32_t n = (uint32_t)((dt * DDMA_SIM_RATE) / 1000000u);
    uint32_t rem = s->count - s->pos;
    if (n >= rem && !s->g_tc_at) /* exact moment the last byte went over */
      s->g_tc_at = s->now - dt + ((uint64_t)rem * 1000000u + DDMA_SIM_RATE - 1) / DDMA_SIM_RATE;
    while (n-- && s->pos < s->count) {
      uint8_t v = s->hbuf[s->pos];
      if ((s->g_ctrl & 0x80) && (!(s->g_ctrl & 0x40) || (s->pos & 1)))
        v ^= 0x80; /* GF1 DMA data transform */
      s->gdram[(((uint32_t)s->g_r42 << 4) + s->pos) & 0xFFFFFu] = v;
      s->dram[s->dram_n++] = s->hbuf[s->pos++];
    }
    if (s->pos >= s->count) {
      s->g_dma_active = 0;
      s->g_tc = 1;
      if (s->g_ctrl & 0x20)
        s->g_irqstat |= 0x80;
    }
  }
}

static int sim_sb_live(const sim *s) {
  return s->armed && (s->ring_mode || s->pos < s->count);
}

static int g_sim_no91;            /* the simulated card ignores 91h (no transfer, no IRQ) */
static uint64_t g_sim_irq_late_us; /* the simulated card's block-end IRQ shows this late */
static void sim_sb_strand(sim *s) {
  if (s->s_req && !sim_sb_live(s)) {
    if (!s->strand_since)
      s->strand_since = s->now ? s->now : 1;
    else if (s->now - s->strand_since > 20000u && !s->strand_flag) {
      s->v_strand++;
      s->strand_flag = 1;
    }
  } else {
    s->strand_since = 0;
    s->strand_flag = 0;
  }
}

static void sim_sb_advance(sim *s) {
  uint64_t dt = s->now - s->s_last;
  uint64_t bytes;
  s->s_last = s->now;
  if (!s->s_playing) {
    if (s->s_req && sim_sb_live(s)) { /* the live channel serves the last request */
      if (s->pos >= s->count)
        s->pos = 0;
      s->pos++;
      s->s_req = 0;
    }
    sim_sb_strand(s);
    return;
  }
  s->s_frac += dt * s->s_rate * (uint64_t)(1000000 + s->s_ppm);
  bytes = s->s_frac / 1000000000000ull;
  s->s_frac %= 1000000000000ull;
  while (bytes--) {
    if (!s->armed) { /* DREQ pending, nobody serves it: the card just waits */
      s->s_stall_us += 1000000u / s->s_rate;
      continue;
    }
    if (s->pos >= s->count && s->ring_mode)
      s->pos = 0; /* 8237 auto-init: reload at terminal count */
    if (s->pos >= s->count) { /* real hardware would wrap past the buffer */
      s->v_overrun++;
      continue;
    }
    if (s->played_n < s->played_cap)
      s->played[s->played_n++] = s->hbuf[s->pos];
    if (s->o_on && s->o_len) {
      uint8_t ideal = s->o_k < s->o_lag ? 0x80 : s->ram[s->o_base + (uint32_t)((s->o_k - s->o_lag) % s->o_len)];
      s->o_cmp++;
      if (ideal != s->hbuf[s->pos]) {
        s->o_mis++;
        if (!s->o_in)
          s->o_runs++;
        s->o_in = 1;
      } else {
        s->o_in = 0;
      }
    }
    s->o_k++;
    s->pos++;
    if (--s->s_left == 0) {
      if (g_sim_irq_late_us) s->s_irq_at = s->now + g_sim_irq_late_us; else
      s->s_irq = 1;
      s->s_blocks++;
      if (s->s_auto)
        s->s_left = s->s_block;
      else {
        s->s_playing = 0;
        s->s_req = 0;
        break;
      }
    }
  }
  sim_sb_strand(s);
}

static void sim_advance(sim *s) {
  if (s->early_pending && s->now > s->early_at) {
    s->v_early_finish++;
    s->early_pending = 0;
  }
  if (s->card == ISA8888_CARD_GUS)
    sim_gus_advance(s);
  else if (s->card == ISA8888_CARD_SB)
    sim_sb_advance(s);
}

static void sim_step(sim *s, uint64_t us) {
  s->now += us;
  sim_advance(s);
  if (s->s_irq_at && s->now >= s->s_irq_at) {
    s->s_irq = 1;
    s->s_irq_at = 0;
  }
}

static void police_io(sim *s, uint16_t port) {
  s->io_total++;
  if (s->stopped)
    s->v_after_stop++;
  s->last_port = port;
  if (port < ALIAS || port > ALIAS + 0xFFF)
    s->v_bad_port++;
  if (port >= ISA8888_DDMA_REG_FIRST && port <= ISA8888_DDMA_REG_LAST)
    s->v_bad_port++; /* the IT8888's own DDMA registers */
  if (s->tc_seen_unfinished && s->armed)
    s->v_io_after_tc++;
}

static void r6_police(sim *s);

/* backend */
static uint32_t g_rwlog[1u << 16];   /* every card access in order: bit 31 = read */
static unsigned g_rwlog_n;
static int g_rwlog_on;
static int b_port_read(void *c, uint16_t port, uint8_t *val) {
  sim *s = (sim *)c;
  uint16_t p = (uint16_t)(port - ALIAS);
  if (g_rwlog_on && g_rwlog_n < (1u << 16))
    g_rwlog[g_rwlog_n++] = 0x80000000u | ((uint32_t)port << 8);
  police_io(s, port);
  sim_advance(s);
  *val = 0xFF;
  if (s->r6_lastw && s->r6_stall_us) {
    s->now += s->r6_stall_us;
    s->r6_stall_us = 0;
  }
  s->r6_lastw = 0;
  if (s->io_stall_us) { /* the IT8888 retrying this cycle */
    s->now += s->io_stall_us;
    s->io_stall_us = 0;
  }
  if (s->card == ISA8888_CARD_GUS) {
    if (p == 0x246) {
      *val = s->g_irqstat;
    } else if (p == 0x345 && s->g_reg == 0x41) {
      if (s->poll_stall_us) {
        s->now += s->poll_stall_us;
        s->poll_stall_us = 0;
      }
      *val = (uint8_t)((s->g_ctrl & 0xBF) | (s->g_tc ? 0x40 : 0));
      if (s->g_tc && s->armed)
        s->tc_seen_unfinished = 1;
      s->g_tc = 0;
      s->g_irqstat &= 0x7F;
    } else if ((p == 0x344 || p == 0x345) && (s->g_reg == 0x8A || s->g_reg == 0x8B)) {
      uint32_t a = s->g_vpos[s->g_vsel & 31];
      uint16_t w = s->g_reg == 0x8A ? (uint16_t)((a >> 7) & 0x1FFFu) : (uint16_t)((a & 0x7Fu) << 9);
      *val = p == 0x344 ? (uint8_t)w : (uint8_t)(w >> 8);
    } else if (p == 0x345 && s->g_reg == 0x80) {
      *val = s->g_vctrl[s->g_vsel & 31];
    } else if (p == 0x347) {
      *val = s->gdram[(((uint32_t)(s->g_r44 >> 8) << 16) | s->g_r43) & 0xFFFFFu];
    } else {
      *val = 0;
    }
  } else if (s->card == ISA8888_CARD_SB) {
    if (p == 0x22E) {
      *val = 0x7F;
      if (!s->s_w16) s->s_irq = 0;
      else s->s_rstat_w16++;
    } else if (p == 0x22F) {
      *val = 0xFF;
      if (s->s_w16) s->s_irq = 0;
      s->s_ack16++;
    } else if (p == 0x225) {
      *val = s->mix_dead ? 0xFF : s->mix_idx == 0x82 ? (uint8_t)(s->s_irq ? (s->s_w16 ? 2 : 1) : 0) : 0x00;
    } else {
      *val = 0;
    }
  } else {
    *val = (uint8_t)(port ^ 0x5A); /* generic: echo of the real port */
  }
  return 0;
}

static void sim_sb_cmd(sim *s) {
  uint32_t len = ((uint32_t)s->s_args[0] | ((uint32_t)s->s_args[1] << 8)) + 1;
  switch (s->s_cmd) {
  case 0x40: s->s_rate = 1000000u / (256u - s->s_args[0]); s->s_sr = 0; break;
  case 0x41: case 0x42: s->s_sr = ((uint32_t)s->s_args[0] << 8) | s->s_args[1]; break;
  case 0xD9: s->s_auto = 0; break;
  case 0xD5: s->s_playing = 0; break;
  case 0xD6: s->s_playing = 1; s->s_req = 1; break;
  case 0x48: s->s_block = len; break;
  case 0x14: s->s_left = len; s->s_auto = 0; s->s_playing = 1; s->s_req = 1; break;
  case 0x1C: s->s_left = s->s_block; s->s_auto = 1; s->s_playing = 1; s->s_req = 1; s->o_k = 0; break;
  /* PicoGUS v4.1.1: 91h/90h start like 14h (with the 48h length) and 1Ch; the
     firmware does not lock out commands (sbdsp.cpp).  SB Pro stereo keeps the
     byte rate (two bytes a frame at twice the interval), so the sim needs nothing more. */
  case 0x91: if (g_sim_no91) break; s->s_left = s->s_block; s->s_auto = 0; s->s_playing = 1; s->s_req = 1; break;
  case 0x90: s->s_left = s->s_block; s->s_auto = 1; s->s_playing = 1; s->s_req = 1; s->o_k = 0; break;
  case 0xD0: s->s_playing = 0; break;
  case 0xD4: s->s_playing = 1; s->s_req = 1; break;
  case 0xDA: s->s_auto = 0; break;
  default:
    /* PicoGUS v4.1.1 SB16 Bxh/Cxh: mode, length-1 low/high (samples, both
       channels counted); the byte rate is 41h x bytes a frame */
    if (s->s_cmd >= 0xB0 && s->s_cmd <= 0xCF && !(s->s_cmd & 0x08)) {
      int w16 = s->s_cmd < 0xC0, st = (s->s_args[0] & 0x20) != 0;
      uint32_t n = (((uint32_t)s->s_args[1] | ((uint32_t)s->s_args[2] << 8)) + 1u) * (w16 ? 2u : 1u);
      s->s_w16 = w16;
      if (s->s_sr) s->s_rate = s->s_sr * (w16 ? 2u : 1u) * (st ? 2u : 1u);
      s->s_block = n; s->s_left = n; s->s_auto = (s->s_cmd & 0x04) != 0; s->s_playing = 1; s->s_req = 1; s->o_k = 0;
    }
    break;
  }
  if (s->s_cmd < 0xB0 || s->s_cmd > 0xCF) {
    if (s->s_cmd == 0x14 || s->s_cmd == 0x1C || s->s_cmd == 0x90 || s->s_cmd == 0x91) s->s_w16 = 0;
  }
  if (s->s_playing) {
    s->s_last = s->now;
    if (s->s_cmd != 0xD4)
      s->s_frac = 0;
  }
}

/* Every port write the card sees, in order (for batch == per-port checks). */
static uint32_t g_oplog[1u << 20];
static unsigned g_oplog_n;
static int g_oplog_on;
static unsigned g_batches, g_batch_max;

static int b_port_write(void *c, uint16_t port, uint8_t val) {
  sim *s = (sim *)c;
  if (g_oplog_on && g_oplog_n < (1u << 20))
    g_oplog[g_oplog_n++] = ((uint32_t)port << 8) | val;
  if (g_rwlog_on && g_rwlog_n < (1u << 16))
    g_rwlog[g_rwlog_n++] = ((uint32_t)port << 8) | val;
  uint16_t p = (uint16_t)(port - ALIAS);
  police_io(s, port);
  if (s->card == ISA8888_CARD_SB && s->s_playing && !g_exiting) {
    if (g_gio) {
      s->gw_dma++;
      g_gw_dma++;
    } else {
      s->bw_dma++;
      g_bw_dma++;
      if (g_bw_dma <= 5)
        printf("  bridge card write during SB DMA: port %03X = %02X\n", (unsigned)(port - ALIAS), val);
    }
  }
  if (s->card == ISA8888_CARD_SB && (uint16_t)(port - ALIAS) == 0x224)
    s->mix_idx_w++;
  s->last_wval = val;
  s->r6_lastw = 1;
  sim_advance(s);
  if (s->card == ISA8888_CARD_GUS) {
    if (p == 0x344 || p == 0x345) {
      uint16_t *r = s->g_reg == 0x42 ? &s->g_r42 : s->g_reg == 0x43 ? &s->g_r43
                  : s->g_reg == 0x44 ? &s->g_r44 : NULL;
      if (r)
        *r = p == 0x344 ? (uint16_t)((*r & 0xFF00u) | val)
                        : (uint16_t)((*r & 0x00FFu) | ((uint16_t)val << 8));
    }
    if (p == 0x345 && s->g_reg == 0x4C && val == 0x00)
      s->g_resets++;
    if (p == 0x345 && s->g_reg == 0x00 && val == 0x03)
      s->g_stops++;
    if (p == 0x347)
      s->gdram[(((uint32_t)(s->g_r44 >> 8) << 16) | s->g_r43) & 0xFFFFFu] = val;
    if (p == 0x342)
      s->g_vsel = val;
    if (p == 0x345 && s->g_reg == 0x00)
      s->g_vctrl[s->g_vsel & 31] = val;
    if (p == 0x343)
      s->g_reg = val;
    else if (p == 0x345 && s->g_reg == 0x41) {
      if (val & 1) {
        s->g_kicks++;
        if (!s->armed)
          s->v_kick_unarmed++;
      }
      s->g_ctrl = val;
      if (val & 1) {
        s->g_dma_active = 1;
        s->g_last = s->now;
      }
    }
  } else if (s->card == ISA8888_CARD_SB && p == 0x226) {
    if (val & 1) { /* DSP reset: stops playing; the request stays (rule 5) */
      s->s_resets++;
      if (sim_sb_live(s))
        s->s_resets_live++;
      s->s_playing = 0;
      s->s_auto = 0;
      s->s_in = 0;
    }
  } else if (s->card == ISA8888_CARD_SB && p == 0x224) {
    s->mix_idx = val;
    s->mix_writes++;
  } else if (s->card == ISA8888_CARD_SB && p == 0x22C) {
    s->dsp_writes++;
    if (!s->s_in) {
      s->s_cmd = val;
      s->s_have = 0;
      s->s_need = (val == 0x40) ? 1 : (val == 0x48 || val == 0x14 || val == 0x41 || val == 0x42) ? 2 :
                  (val >= 0xB0 && val <= 0xCF) ? 3 : 0;
      if (s->s_need)
        s->s_in = 1;
      else
        sim_sb_cmd(s);
    } else {
      s->s_args[s->s_have++] = val;
      if (s->s_have == s->s_need) {
        s->s_in = 0;
        sim_sb_cmd(s);
      }
    }
  }
  return 0;
}

/* A 16-bit I/O write to the 8-bit card: the bridge splits it, low first. */
static int b_port_write16(void *c, uint16_t port, uint16_t val) {
  ((sim *)c)->word_writes++;
  if (g_oplog_on && g_oplog_n < (1u << 20))
    g_oplog[g_oplog_n++] = 0x80000000u | port;
  b_port_write(c, port, (uint8_t)val);
  return b_port_write(c, (uint16_t)(port + 1), (uint8_t)(val >> 8));
}

/* A 32-bit I/O write to the 8-bit card: four byte cycles, low first. */
static unsigned g_dword_writes;
static int b_port_write32(void *c, uint16_t port, uint32_t val) {
  unsigned k;
  g_dword_writes++;
  if (g_oplog_on && g_oplog_n < (1u << 20))
    g_oplog[g_oplog_n++] = 0x40000000u | port;
  for (k = 0; k < 4; ++k)
    if (b_port_write(c, (uint16_t)(port + k), (uint8_t)(val >> (8 * k))) != 0)
      return -1;
  return 0;
}

/* The driver batch: the same writes, in order, through the same paths. */
static int b_port_batch(void *c, const isa8888_port_op *ops, unsigned n) {
  unsigned i;
  if (n > ISA8888_BATCH_MAX)
    return -1;
  g_batches++;
  if (n > g_batch_max)
    g_batch_max = n;
  for (i = 0; i < n; ++i) {
    if (ops[i].width == 4)
      b_port_write32(c, ops[i].port, ops[i].value);
    else if (ops[i].width == 2)
      b_port_write16(c, ops[i].port, (uint16_t)ops[i].value);
    else if (ops[i].width == 1)
      b_port_write(c, ops[i].port, (uint8_t)ops[i].value);
    else
      return -1;
  }
  return 0;
}

static uint32_t b_dma_buf_size(void *c) { (void)c; return 65536; }
static void b_stop_all(void *c) { ((sim *)c)->stopped = 1; }

static int b_dma_write(void *c, uint32_t off, const uint8_t *d, uint32_t n) {
  sim *s = (sim *)c;
  if (off + n > sizeof(s->hbuf))
    return -1;
  if (s->stopped) { /* the real backend refuses it */
    s->v_after_stop++;
    return -1;
  }
  memcpy(s->hbuf + off, d, n);
  s->dmaw_bytes += n;
  s->dmaw_calls++;
  return 0;
}

static int b_arm(void *c, unsigned ch, uint32_t count, uint64_t deadline) {
  sim *s = (sim *)c;
  (void)deadline;
  if (s->stopped)
    s->v_after_stop++;
  r6_police(s);
  sim_advance(s);
  if (s->dsp_writes) {
    s->ddma_after_dsp++;
    if (s->s_cmd == 0x40 && !s->s_in)
      s->arm_after_40++;
  }
  s->arm_s_in = s->s_in;
  if (s->arm_fail) {
    s->arm_fail = 0;
    return -1;
  }
  if (s->early_pending && s->now == s->early_at)
    s->early_pending = 0; /* finish + immediate re-arm: the card just waits */
  if (s->last_finish_at && (!s->min_finish_to_arm ||
                            s->now - s->last_finish_at < s->min_finish_to_arm))
    s->min_finish_to_arm = s->now - s->last_finish_at;
  s->armed = 1;
  s->arm_ch = ch;
  s->count = count;
  s->pos = 0;
  s->arms++;
  s->ring_mode = 0;
  s->g_last = s->now;
  return 0;
}

static int b_arm_ring(void *c, unsigned ch, uint32_t count) {
  sim *s = (sim *)c;
  int rc = b_arm(c, ch, count, 0);
  if (rc == 0) {
    s->ring_mode = 1;
    s->ring_arms++;
  }
  return rc;
}

static const char *b_ring_path(void *c) {
  (void)c;
  return "arm path: test backend";
}

static int b_finish(void *c, int *gone) {
  sim *s = (sim *)c;
  /* Rule 2 before rule 6 (2026-12-12 19:51): a finish is never preceded by a
     guard read; the Windows backend's finish gate (one timed raw config read)
     stands in for it.  A finish answers config cycles, so nothing is pending. */
  if (s->stopped)
    s->v_after_stop++;
  if (s->dsp_writes)
    s->ddma_after_dsp++;
  if (s->r6_lastw)
    s->fin_after_w++;
  s->r6_lastw = 0;
  sim_advance(s);
  if (s->armed && s->card == ISA8888_CARD_SB && !s->s_auto && s->s_playing) {
    s->early_pending = 1;
    s->early_at = s->now;
  }
  if (s->armed && s->g_tc_at && s->now - s->g_tc_at > s->max_tc_gap)
    s->max_tc_gap = s->now - s->g_tc_at;
  s->g_tc_at = 0;
  if (s->armed)
    s->last_finish_at = s->now;
  s->armed = 0;
  s->ring_mode = 0;
  s->tc_seen_unfinished = 0;
  s->finishes++;
  *gone = s->finish_gone;
  return 0;
}

static uint64_t b_now(void *c) { return ((sim *)c)->now; }
static void b_sleep(void *c, uint32_t ms) { sim_step((sim *)c, (uint64_t)ms * 1000u); }
static void b_spin(void *c, uint32_t us) { sim_step((sim *)c, us); }

/* host */
static void h_raise(void *c, unsigned irq) { sim *s = (sim *)c; (void)irq; s->irq_raised++; s->irq_line = 1; }
static void h_lower(void *c, unsigned irq) { (void)irq; ((sim *)c)->irq_line = 0; }
static int h_dma_get(void *c, unsigned ch, isa8888_dma_state *st) { (void)ch; *st = ((sim *)c)->dma; return 0; }
static void h_dma_set(void *c, unsigned ch, const isa8888_dma_state *st) {
  sim *s = (sim *)c;
  (void)ch;
  s->dma.cur_addr = st->cur_addr;
  s->dma.cur_count = st->cur_count;
  s->dma.tc = st->tc;
  s->dma.masked = st->masked;
}
static void h_mem_read(void *c, uint32_t phys, uint8_t *dst, uint32_t n) { memcpy(dst, ((sim *)c)->ram + phys, n); }
static void h_log(void *c, int level, const char *msg) {
  if (level == ISA8888_LOG_ERROR)
    ((sim *)c)->log_errors++;
  if (!strncmp(msg, "trace", 5))
    ((sim *)c)->log_trace++;
  if (!strncmp(msg, "SB ring: armed", 14) && strstr(msg, "; arm path: test backend"))
    ((sim *)c)->log_ring_path++;
  if (getenv("ISA8888_TEST_VERBOSE"))
    printf("    [log %d] %s\n", level, msg);
}

static uint32_t g_lag_us;         /* cfg.sb_lag_us for make() */
static uint32_t make_max_uploads; /* set before make() for one test */
static int make_pio;              /* 1: gus upload = pio (the default) */
static int make_pio_word = -1;    /* 0/1: gus pio word; -1: the default */
static int make_pio_dword = -1;   /* 0/1: gus pio dword; -1: the default */
static uint32_t make_mixfm, make_mixvoice; /* sb mixer fm / voice (value + 1; 0 leave) */
static int make_raw = -1;         /* 0/1: sb read after write (OPL and DMA); -1: the default */
static int make_noskip, make_verify;
static int make_tap;              /* 1: cfg.sb_tap (the simulator's 8237 tap) */
static int make_batch;            /* backend has port_batch */
static int make_batch_off;        /* gus batch = off */
static uint32_t make_gap;
static uint32_t make_watch;
static int make_ring;             /* sb ring = true, backend has ddma_arm_ring */
static int make_gus_r6;           /* gus read after write */
static int make_mixrestore;       /* sb mixer restore */
static int make_0e;               /* sb mixer 0e restore */
static int make_steer = -1;       /* sb clock steer: 0/1, -1: g_steer_all */
static int g_steer_all;           /* `test_bridge steer`: every test with sb clock steer on */

static isa8888_bridge *make(sim *s, int card, const char *ports) {
  isa8888_config cfg;
  isa8888_backend be;
  isa8888_host host;
  memset(s, 0, sizeof(*s));
  s->card = card;
  s->now = 1000000;
  isa8888_config_defaults(&cfg, card);
  if (isa8888_config_parse_ports(&cfg, ports, ALIAS) != 0)
    return NULL;
  cfg.dma_max_uploads = make_max_uploads;
  cfg.gus_upload_ddma = !make_pio;
  if (make_pio_word >= 0)
    cfg.gus_pio_word = make_pio_word;
  if (make_pio_dword >= 0)
    cfg.gus_pio_dword = make_pio_dword;
  cfg.sb_mixer_fm = make_mixfm;
  cfg.sb_mixer_voice = make_mixvoice;
  if (make_raw >= 0)
    cfg.sb_opl_read_after_write = cfg.sb_read_after_write_dma = (uint32_t)make_raw;
  cfg.gus_pio_noskip = make_noskip;
  cfg.gus_batch_off = make_batch_off;
  cfg.gus_reg_gap_us = make_gap;
  cfg.gus_watch_ms = make_watch;
  cfg.gus_pio_verify = make_verify;
  cfg.sb_ring = make_ring;
  cfg.gus_rule6_read = make_gus_r6;
  cfg.sb_mixer_restore = make_mixrestore;
  cfg.sb_clock_steer = make_steer >= 0 ? make_steer : g_steer_all;
  cfg.sb_mixer_0e_restore = make_0e;
  cfg.sb_lag_us = g_lag_us;
  cfg.sb_tap = (uint32_t)make_tap;
  memset(&be, 0, sizeof(be));
  be.ctx = s;
  be.port_read = b_port_read;
  be.port_write = b_port_write;
  be.port_write16 = b_port_write16;
  be.port_write32 = b_port_write32;
  if (make_batch)
    be.port_batch = b_port_batch;
  be.dma_buf_size = b_dma_buf_size;
  be.dma_write = b_dma_write;
  be.ddma_arm_start = b_arm;
  be.ddma_finish = b_finish;
  be.stop_all = b_stop_all;
  if (make_ring) {
    be.ddma_arm_ring = b_arm_ring;
    be.ddma_ring_path = b_ring_path;
  }
  be.now_us = b_now;
  be.sleep_ms = b_sleep;
  be.spin_us = b_spin;
  memset(&host, 0, sizeof(host));
  host.ctx = s;
  host.raise_irq = h_raise;
  host.lower_irq = h_lower;
  host.dma_get = h_dma_get;
  host.dma_set = h_dma_set;
  host.mem_read = h_mem_read;
  host.log = h_log;
  return isa8888_create(&cfg, &be, &host);
}

static void program_8237(sim *s, uint32_t phys, uint32_t bytes, int autoinit) {
  memset(&s->dma, 0, sizeof(s->dma));
  s->dma.page_base = phys & 0xFF0000u;
  s->dma.base_addr = s->dma.cur_addr = (uint16_t)(phys & 0xFFFF);
  s->dma.base_count = s->dma.cur_count = (uint16_t)(bytes - 1);
  s->dma.autoinit = (uint8_t)autoinit;
  s->dma.dir = 2;
  s->dma.masked = 0;
}

static unsigned violations(const sim *s) {
  return s->v_io_after_tc + s->v_overrun + s->v_early_finish + s->v_bad_port +
         s->v_kick_unarmed + s->v_strand + (unsigned)s->early_pending + s->v_wedge;
}

/* rule 6 model: a DDMA call right after an SB card write */
static void r6_police(sim *s) {
  if (s->card == ISA8888_CARD_SB && s->r6_lastw)
    s->v_wedge++;
  if (s->card == ISA8888_CARD_GUS && s->r6_lastw)
    s->g_noread++;
  s->r6_lastw = 0;
}

/* Let 30 ms pass with the bridge ticking, so a request left pending under no
   live channel shows up as v_strand. */
static void settle(sim *s, isa8888_bridge *br) {
  int k;
  for (k = 0; k < 30; ++k) {
    sim_step(s, 1000);
    if (br)
      isa8888_tick(br);
  }
}

/* ------------------------------------------------------------------ tests */

static void test_ports(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_GENERIC, "388-38b:8788, 1d0-1d2,330");
  isa8888_stats st;
  printf("port passthrough\n");
  CHECK(br != NULL, "create");
  CHECK(isa8888_owns_port(br, 0x388) && isa8888_owns_port(br, 0x38B), "owns opl");
  CHECK(isa8888_owns_port(br, 0x330) && !isa8888_owns_port(br, 0x331), "single port");
  CHECK(!isa8888_owns_port(br, 0x220), "does not own sb");
  CHECK(isa8888_io_read(br, 0x389) == (0x89 ^ 0x5A) &&
            s->last_port == 0x8789,
        "read maps to the explicit real port");
  CHECK(isa8888_io_read(br, 0x1D1) == (0xD1 ^ 0x5A) &&
            s->last_port == 0x81D1,
        "read maps to alias");
  CHECK(isa8888_io_read(br, 0x220) == 0xFF, "unmapped reads FF");
  isa8888_io_write(br, 0x388, 0x20);
  isa8888_io_write(br, 0x220, 0x20);
  isa8888_get_stats(br, &st);
  CHECK(st.port_reads == 2 && st.port_writes == 1, "only mapped ports reach hw");
  CHECK(s->last_port == 0x8788, "write maps to the explicit real port");
  CHECK(s->v_bad_port == 0, "host ports stay in the alias window");
  isa8888_destroy(br);
  free(s);
}

static void test_port_syntax(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_config cfg;
  isa8888_bridge *br;
  printf("port syntax and DDMA register guard\n");

  isa8888_config_defaults(&cfg, ISA8888_CARD_GENERIC);
  CHECK(isa8888_config_parse_ports(&cfg, "388-38b:8788,1d0", ALIAS) == 0 &&
            cfg.n_ranges == 2 && cfg.ranges[0].guest_first == 0x388 &&
            cfg.ranges[0].guest_last == 0x38B &&
            cfg.ranges[0].host_first == 0x8788 &&
            cfg.ranges[1].host_first == 0x81D0,
        "explicit real port and alias parse");
  isa8888_config_defaults(&cfg, ISA8888_CARD_GENERIC);
  CHECK(isa8888_config_parse_ports(&cfg, "300-30f:fff8", ALIAS) != 0,
        "real span past FFFF rejected");
  isa8888_config_defaults(&cfg, ISA8888_CARD_GENERIC);
  CHECK(isa8888_config_parse_ports(&cfg, "388-38b:", ALIAS) != 0 &&
            isa8888_config_parse_ports(&cfg, "388x", ALIAS) != 0,
        "malformed specs rejected");

  /* 388h + 8000h is DDMA channel 0's register block: must refuse. */
  br = make(s, ISA8888_CARD_GENERIC, "388-38b");
  CHECK(br == NULL && s->log_errors == 1, "388-38b at alias 8000 is refused");
  CHECK(s->last_port == 0 && s->v_bad_port == 0, "nothing touched hardware");
  br = make(s, ISA8888_CARD_SB, "220-22f,3f0-3ff:8380");
  CHECK(br == NULL && s->log_errors == 1, "explicit port in 8380-83FF refused");
  br = make(s, ISA8888_CARD_GENERIC, "37c-383");
  CHECK(br == NULL, "range ending inside 8380-83FF refused");
  br = make(s, ISA8888_CARD_GENERIC, "37f:837f,400:8400");
  CHECK(br != NULL && s->log_errors == 0, "ports either side of the block allowed");
  isa8888_destroy(br);
  free(s);
}

static void gus_kick(isa8888_bridge *br, uint8_t ctrl) {
  isa8888_io_write(br, 0x343, 0x41);
  isa8888_io_write(br, 0x345, ctrl);
}

static void test_gus(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  uint32_t i, n = 8192, phys = 0x3C000;
  uint8_t v;
  printf("GUS DMA upload\n");
  CHECK(br != NULL, "create");
  for (i = 0; i < n; ++i)
    s->ram[phys + i] = (uint8_t)(i * 31 + 7);

  /* 1. IRQ-driven upload */
  program_8237(s, phys, n, 0);
  gus_kick(br, 0x21);
  CHECK(s->arms == 1 && s->finishes == 1, "one arm, one finish (%u/%u)", s->arms, s->finishes);
  CHECK(s->arm_ch == 1 && s->count == n, "armed ch1 for %u bytes", (unsigned)s->count);
  CHECK(s->dram_n == n && memcmp(s->dram, s->ram + phys, n) == 0, "DRAM got the guest bytes");
  CHECK(s->dma.tc && s->dma.cur_count == 0xFFFF && s->dma.masked, "8237 shadow shows TC");
  CHECK(s->irq_raised == 1, "DMA TC IRQ delivered (%u)", s->irq_raised);
  /* 2026-12-01: 30 ms between TC and finish froze the machine.  The proven
     tool polled every 10 ms; never leave the channel armed longer. */
  CHECK(s->max_tc_gap <= 1000u, "finish within one 1 ms poll of TC (%u us)",
        (unsigned)s->max_tc_gap);
  CHECK(isa8888_io_read(br, 0x246) & 0x80, "IRQ status shows DMA TC");
  isa8888_io_write(br, 0x343, 0x41);
  v = isa8888_io_read(br, 0x345);
  CHECK(v & 0x40, "reg 41h shows TC to the guest");
  CHECK(!(isa8888_io_read(br, 0x345) & 0x40), "TC cleared by the read");
  CHECK(!(isa8888_io_read(br, 0x246) & 0x80) && !s->irq_line, "IRQ cleared by the read");

  /* 2. polled upload, kick before unmask, second half of a wrapped page */
  s->dram_n = 0;
  program_8237(s, 0x3FF00, 512, 0); /* wraps to 0x30000 inside the page */
  for (i = 0; i < 512; ++i)
    s->ram[0x30000 + ((0xFF00 + i) & 0xFFFF)] = (uint8_t)(200 - i);
  s->dma.masked = 1;
  gus_kick(br, 0x01);
  CHECK(s->arms == 1, "nothing armed while the channel is masked");
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  CHECK(s->arms == 2 && s->finishes == 2, "armed at unmask");
  CHECK(s->dram_n == 512 && s->dram[0] == 200 && s->dram[256] == (uint8_t)(200 - 256) &&
        s->dram[511] == (uint8_t)(200 - 511), "wrapped page copied in order");
  CHECK(s->irq_raised == 1, "no IRQ when the game did not ask for one");
  isa8888_io_write(br, 0x343, 0x41);
  CHECK(isa8888_io_read(br, 0x345) & 0x40, "polled TC visible");

  /* IRQ/DMA latches stay in the bridge: the card keeps its own setup */
  isa8888_io_write(br, 0x240, 0x4B); /* mixctl: select IRQ latch */
  isa8888_io_write(br, 0x24B, 0x45);
  CHECK(s->last_port == 0x8240, "IRQ latch not sent to the card (%04X)", s->last_port);
  isa8888_io_write(br, 0x240, 0x0B); /* mixctl: select DMA latch */
  isa8888_io_write(br, 0x24B, 0x01);
  CHECK(s->last_port == 0x8240, "DMA latch not sent to the card (%04X)", s->last_port);

  /* 3. status-port IRQs (voices, timers) come from the tick */
  s->g_irqstat = 0x04;
  isa8888_tick(br);
  CHECK(s->irq_raised == 2 && s->irq_line, "timer IRQ raised from status poll");
  isa8888_tick(br);
  CHECK(s->irq_raised == 2, "not raised twice for the same status");
  s->g_irqstat = 0;
  isa8888_tick(br);
  CHECK(!s->irq_line, "line dropped when status clears");
  /* a voice IRQ still pending after the guest read 8Fh is raised again */
  s->g_irqstat = 0x20;
  isa8888_tick(br);
  isa8888_tick(br);
  CHECK(s->irq_raised == 3, "wave IRQ raised (%u)", s->irq_raised);
  isa8888_io_write(br, 0x343, 0x8F);
  (void)isa8888_io_read(br, 0x345); /* ISR acknowledges one voice */
  isa8888_tick(br);
  isa8888_tick(br);
  CHECK(s->irq_raised == 4, "next pending voice IRQ is a new edge (%u)", s->irq_raised);
  /* a ramp IRQ pending across polls: one IRQ until the guest services it,
     then one more per service while the card still reports it (the GF1
     fires again once the handler has run and something is pending) */
  s->g_irqstat = 0x40;
  {
    unsigned r0 = s->irq_raised;
    isa8888_tick(br); isa8888_tick(br); isa8888_tick(br); isa8888_tick(br);
    CHECK(s->irq_raised == r0 + 1, "ramp IRQ: one raise without service (%u)", s->irq_raised - r0);
    (void)isa8888_io_read(br, 0x246);   /* handler: status */
    isa8888_io_write(br, 0x343, 0x8F);
    (void)isa8888_io_read(br, 0x345);   /* handler: voice source */
    isa8888_tick(br); isa8888_tick(br);
    CHECK(s->irq_raised == r0 + 2, "ramp IRQ: raised again after service (%u)", s->irq_raised - r0);
    isa8888_tick(br); isa8888_tick(br); isa8888_tick(br); isa8888_tick(br);
    CHECK(s->irq_raised == r0 + 2, "ramp IRQ: no storm without service (%u)", s->irq_raised - r0);
    s->g_irqstat = 0;
    isa8888_tick(br); isa8888_tick(br);
    CHECK(!s->irq_line, "line drops when the card is clear");
  }
  /* timer IRQ re-armed by the guest's write to 45h */
  s->g_irqstat = 0x24;
  isa8888_tick(br);
  isa8888_tick(br);
  isa8888_io_write(br, 0x343, 0x45);
  isa8888_io_write(br, 0x345, 0x0C);
  isa8888_tick(br);
  isa8888_tick(br);
  CHECK(s->irq_raised == 8, "timer IRQ still pending after ack is a new edge (%u)", s->irq_raised);
  s->g_irqstat = 0;
  isa8888_tick(br);
  isa8888_tick(br);
  {
    isa8888_stats a, b;
    int k;
    isa8888_get_stats(br, &a);
    for (k = 0; k < 10; ++k)
      isa8888_tick(br);
    isa8888_get_stats(br, &b);
    CHECK(b.port_reads - a.port_reads == 5,
          "status port read every 2nd tick by default (%u reads in 10 ticks)",
          (unsigned)(b.port_reads - a.port_reads));
  }

  /* 4. unsupported directions are forwarded but never armed */
  program_8237(s, phys, n, 0);
  gus_kick(br, 0x03);
  CHECK(s->arms == 2, "DRAM readback is not armed");
  s->g_dma_active = 0;

  /* 5. bridge that stays FF after finish: go dead, touch nothing */
  s->finish_gone = 1;
  program_8237(s, phys, 256, 0);
  gus_kick(br, 0x01);
  CHECK(isa8888_is_dead(br), "dead after finish reports no response");
  {
    isa8888_stats a, b;
    isa8888_get_stats(br, &a);
    isa8888_io_write(br, 0x343, 0x41);
    CHECK(isa8888_io_read(br, 0x246) == 0xFF, "reads return FF when dead");
    isa8888_tick(br);
    isa8888_get_stats(br, &b);
    CHECK(a.port_reads == b.port_reads && a.port_writes == b.port_writes, "no hardware access when dead");
  }
  CHECK(violations(s) == 0, "rule violations: io_after_tc=%u overrun=%u", s->v_io_after_tc, s->v_overrun);
  isa8888_destroy(br);
  free(s);
}

static void dsp(isa8888_bridge *br, uint8_t b) { isa8888_io_write(br, 0x22C, b); }

/* Byte i of an endless test tone the "game" streams. */
static uint8_t tone(uint32_t i) { return (uint8_t)((i * 13u) ^ (i >> 7)); }

/* Bit 0 of GF1 reg 41h may reach the card only while a DDMA channel is armed;
   a kicked GF1 with nothing armed drives DREQ into an idle IT8888. */
static int guest_sees_tc(isa8888_bridge *br) {
  isa8888_io_write(br, 0x343, 0x41);
  return (isa8888_io_read(br, 0x345) & 0x40) != 0;
}

static void test_gus_kick_order(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  uint32_t phys = 0x20000;
  unsigned arms, kicks, i;
  printf("GUS kick only after arm\n");
  CHECK(br != NULL, "create");

  /* masked, then the guest selects another register, then unmasks */
  program_8237(s, phys, 1024, 0);
  s->dma.masked = 1;
  gus_kick(br, 0x21);
  CHECK(s->g_kicks == 0 && s->last_wval == 0x20, "held kick sent as 20 (%02X)", s->last_wval);
  isa8888_io_write(br, 0x343, 0x44);
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  CHECK(s->arms == 1 && s->g_kicks == 1 && s->dram_n == 1024, "armed and kicked at unmask");
  CHECK(s->last_port == 0x8343 && s->last_wval == 0x44, "guest register selection restored");
  CHECK(guest_sees_tc(br), "TC after the held transfer");

  /* a 41h write without bit 0 cancels a held kick; so does a GF1 reset */
  s->dma.masked = 1;
  gus_kick(br, 0x01);
  gus_kick(br, 0x00);
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  CHECK(s->arms == 1, "cancelled kick is not armed");
  s->dma.masked = 1;
  gus_kick(br, 0x01);
  isa8888_io_write(br, 0x343, 0x4C);
  isa8888_io_write(br, 0x345, 0x00);
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  CHECK(s->arms == 1, "reset cancels a held kick");

  /* failures: never kicked, guest still gets TC */
  arms = s->arms;
  program_8237(s, phys, 1024, 0);
  s->dma.dir = 1; /* card -> memory */
  gus_kick(br, 0x21);
  CHECK(s->arms == arms && s->g_kicks == 1 && s->last_wval == 0x20, "bad 8237 state: not kicked");
  CHECK(guest_sees_tc(br), "bad 8237 state: guest gets TC");


  gus_kick(br, 0x03);
  CHECK(s->g_kicks == 1 && s->last_wval == 0x02, "readback: sent without bit 0 (%02X)", s->last_wval);
  CHECK(guest_sees_tc(br), "readback: guest gets TC");
  gus_kick(br, 0x05);
  CHECK(s->g_kicks == 1 && s->last_wval == 0x04, "16-bit: sent without bit 0 (%02X)", s->last_wval);

  CHECK(s->v_kick_unarmed == 0, "card never kicked without an armed channel (%u)", s->v_kick_unarmed);
  /* back-to-back uploads, as Doom does (512 bytes every few ms) */
  arms = s->arms;
  for (i = 0; i < 3; ++i) {
    program_8237(s, phys, 512, 0);
    gus_kick(br, 0x01);
  }
  CHECK(s->arms == arms + 3 && s->v_kick_unarmed == 0, "three back-to-back uploads");
  CHECK(s->min_finish_to_arm >= 2000u, "at least 2 ms from a finish to the next arm (%u us)",
        (unsigned)s->min_finish_to_arm);
  /* a TC poll that takes 50 ms (the IT8888 retrying): one poll, finish at
     once, guest gets TC, and from then on uploads go by PIO */
  {
    sim *s2 = s;
    isa8888_bridge *br2 = br;
    unsigned fin = s2->finishes;
    s2->poll_stall_us = 50000u;
    arms = s2->arms;
    program_8237(s2, phys, 512, 0);
    gus_kick(br2, 0x01);
    CHECK(s2->arms == arms + 1 && s2->finishes == fin + 1 && !s2->armed,
          "slow poll: armed once, finished once");
    CHECK(guest_sees_tc(br2), "slow poll: guest gets TC");
    arms = s2->arms;
    program_8237(s2, phys, 512, 0);
    gus_kick(br2, 0x01);
    CHECK(s2->arms == arms, "after a slow poll: PIO upload, no arm");
  }
  isa8888_destroy(br);
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  CHECK(br != NULL, "create again");
  /* an arm failure: not kicked, guest gets TC, and from then on uploads
     go by PIO (no more arms) */
  kicks = s->g_kicks;
  program_8237(s, phys, 1024, 0);
  s->arm_fail = 1;
  gus_kick(br, 0x01);
  CHECK(s->g_kicks == kicks && !s->armed, "arm failure: not kicked");
  CHECK(guest_sees_tc(br), "arm failure: guest gets TC");
  arms = s->arms;
  program_8237(s, phys, 512, 0);
  gus_kick(br, 0x01);
  CHECK(s->arms == arms, "after a failed DDMA arm: PIO upload, no arm");
  CHECK(guest_sees_tc(br), "after a failed DDMA arm: guest gets TC");
  isa8888_destroy(br);

  /* bounded test: after N uploads the bridge stops arming */
  make_max_uploads = 2;
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  make_max_uploads = 0;
  for (i = 0; i < 3; ++i) {
    program_8237(s, phys, 256, 0);
    gus_kick(br, 0x01);
  }
  CHECK(s->arms == 2 && s->g_kicks == 2, "upload limit: 2 armed, third skipped (%u)", s->arms);
  CHECK(guest_sees_tc(br), "upload limit: guest gets TC");
  CHECK(violations(s) == 0, "rule violations");
  isa8888_destroy(br);
  free(s);
}
/* gus upload = pio: same DRAM as a DDMA upload, and nothing DMA-ish on the
   hardware. */
static void guest_w16(isa8888_bridge *br, uint8_t reg, uint16_t v) {
  isa8888_io_write(br, 0x343, reg);
  isa8888_io_write(br, 0x344, (uint8_t)v);
  isa8888_io_write(br, 0x345, (uint8_t)(v >> 8));
}

static uint8_t *upload_once(sim *s, int pio, uint8_t kick, uint32_t phys,
                            uint32_t n, uint32_t dram, unsigned *writes) {
  isa8888_bridge *br;
  isa8888_stats a, b;
  uint32_t i;
  uint8_t *copy = (uint8_t *)malloc(0x100000);
  make_pio = pio;
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  make_pio = 0;
  for (i = 0; i < 0x40000; ++i)
    s->ram[0x30000 + (i & 0xFFFF)] = (uint8_t)(i * 7 + 3);
  guest_w16(br, 0x43, 0x1234); /* the guest's own DRAM address */
  guest_w16(br, 0x44, 0x0500);
  guest_w16(br, 0x42, (uint16_t)(dram >> 4));
  program_8237(s, phys, n, 0);
  s->dma.masked = 1;
  isa8888_get_stats(br, &a);
  gus_kick(br, kick);
  isa8888_io_write(br, 0x343, 0x4B); /* guest moves on, then unmasks */
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  isa8888_get_stats(br, &b);
  *writes = (unsigned)(b.port_writes - a.port_writes);
  if (pio) {
    CHECK(s->arms == 0 && s->finishes == 0 && s->g_kicks == 0,
          "pio %02X: no arm/finish/kick bit (%u/%u/%u)", kick, s->arms, s->finishes, s->g_kicks);
    CHECK(s->g_r43 == 0x1234 && s->g_r44 == 0x0500 && s->g_reg == 0x4B,
          "pio %02X: guest DRAM address and register selection restored", kick);
    CHECK((s->g_ctrl & 0x01) == 0 && s->g_ctrl == (uint8_t)(kick & ~1),
          "pio %02X: card's 41h is the guest value minus bit 0 (%02X)", kick, s->g_ctrl);
  }
  CHECK(guest_sees_tc(br), "%s %02X: guest gets TC", pio ? "pio" : "ddma", kick);
  CHECK(s->dma.tc && s->dma.cur_count == 0xFFFF, "%s %02X: 8237 at TC", pio ? "pio" : "ddma", kick);
  memcpy(copy, s->gdram, 0x100000);
  isa8888_destroy(br);
  return copy;
}

static void test_gus_pio(void) {
  static const uint8_t kicks[] = { 0x01, 0x21, 0xA9, 0x41, 0xC1 };
  sim *s = (sim *)malloc(sizeof(sim));
  unsigned k, wd, wp;
  printf("GUS PIO upload\n");
  for (k = 0; k < sizeof(kicks); ++k) {
    /* 512 bytes, as Doom does; then a wrap inside the 64 KB page crossing
       a DRAM bank */
    uint8_t *d = upload_once(s, 0, kicks[k], 0x3C000, 512, 0x10100, &wd);
    uint8_t *p = upload_once(s, 1, kicks[k], 0x3C000, 512, 0x10100, &wp);
    CHECK(memcmp(d, p, 0x100000) == 0, "kick %02X: pio DRAM == ddma DRAM", kicks[k]);
    if (kicks[k] == 0xA9)
      printf("  512-byte upload: %u port writes by pio, %u around ddma\n", wp, wd);
    free(d);
    free(p);
    d = upload_once(s, 0, kicks[k], 0x3FF00, 512, 0x1FF00, &wd);
    p = upload_once(s, 1, kicks[k], 0x3FF00, 512, 0x1FF00, &wp);
    CHECK(memcmp(d, p, 0x100000) == 0, "kick %02X: page wrap + bank cross match", kicks[k]);
    CHECK(p[0x1FF00] == (uint8_t)(s->ram[0x3FF00] ^ ((kicks[k] & 0x80) && !(kicks[k] & 0x40) ? 0x80 : 0)) &&
          p[0x20000] == (uint8_t)(s->ram[0x30000] ^ ((kicks[k] & 0x80) && !(kicks[k] & 0x40) ? 0x80 : 0)),
          "kick %02X: wrapped bytes in place", kicks[k]);
    free(d);
    free(p);
  }
  CHECK(violations(s) == 0, "rule violations");
  free(s);
}
/* PIO speedups: skip unchanged DRAM bytes, invalidate on guest pokes and
   reset, 3 (or 2 with word writes) port writes per changed byte; quiet card
   on destroy. */
static unsigned pio_upload(isa8888_bridge *br, sim *s, uint32_t phys, uint32_t n,
                           uint8_t kick, unsigned *written) {
  isa8888_stats a, b;
  isa8888_get_stats(br, &a);
  program_8237(s, phys, n, 0);
  gus_kick(br, kick);
  isa8888_get_stats(br, &b);
  *written = (unsigned)(b.pio_written - a.pio_written);
  return (unsigned)(b.port_writes - a.port_writes);
}

static int dram_matches(const sim *s, uint32_t phys, uint32_t n, uint32_t dram, uint8_t kick) {
  uint32_t i;
  for (i = 0; i < n; ++i) {
    uint8_t v = s->ram[phys + i];
    if ((kick & 0x80) && (!(kick & 0x40) || (i & 1)))
      v ^= 0x80;
    if (s->gdram[dram + i] != v)
      return 0;
  }
  return 1;
}

static void test_gus_pio_fast(void) {
  isa8888_config dc;
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  unsigned w, written, word;
  uint32_t i, phys = 0x50000, dram = 0x00420;
  printf("GUS PIO skip/invalidate\n");
  isa8888_config_defaults(&dc, ISA8888_CARD_GUS);
  CHECK(dc.gus_pio_word == 1, "gus pio word is on by default");
  CHECK(dc.gus_pio_dword == 1, "gus pio dword is on by default");
  isa8888_config_defaults(&dc, ISA8888_CARD_SB);
  CHECK(dc.gus_pio_word == 0 && dc.gus_pio_dword == 0, "and off for other cards");
  for (word = 0; word < 3; ++word) { /* 2 = gus pio dword */
    make_pio = 1;
    make_pio_word = word ? 1 : 0;
    make_pio_dword = word == 2;
    br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
    make_pio = 0;
    make_pio_word = make_pio_dword = -1;
    g_dword_writes = 0;
    for (i = 0; i < 512; ++i)
      s->ram[phys + i] = (uint8_t)(i * 13 + 1);
    guest_w16(br, 0x42, (uint16_t)(dram >> 4));
    w = pio_upload(br, s, phys, 512, 0xA9, &written);
    CHECK(written == 512 && w <= 512u * (word == 2 ? 1u : word ? 2u : 3u) + 16u &&
              (word != 2 || g_dword_writes == 512u),
          "word=%u: fresh 512 bytes: %u written, %u port writes", word, written, w);
    printf("  word=%u: fresh 512-byte upload %u port writes (%u word, %u dword writes)", word, w,
           s->word_writes, g_dword_writes);
    w = pio_upload(br, s, phys, 512, 0xA9, &written);
    printf(", same data again %u\n", w);
    CHECK(written == 0 && w <= 4, "word=%u: unchanged upload: %u written, %u port writes", word, written, w);
    for (i = 0; i < 512; i += 4)
      s->ram[phys + i] ^= 0x55; /* a quarter changes */
    w = pio_upload(br, s, phys, 512, 0xA9, &written);
    CHECK(written == 128 && dram_matches(s, phys, 512, dram, 0xA9),
          "word=%u: partial change: %u written, DRAM correct", word, written);
    /* the guest pokes one byte itself: that byte is written again */
    guest_w16(br, 0x43, (uint16_t)(dram + 10));
    guest_w16(br, 0x44, 0x0000);
    isa8888_io_write(br, 0x347, 0x00);
    guest_w16(br, 0x42, (uint16_t)(dram >> 4));
    w = pio_upload(br, s, phys, 512, 0xA9, &written);
    CHECK(written == 1 && dram_matches(s, phys, 512, dram, 0xA9),
          "word=%u: guest poke invalidates that byte (%u written)", word, written);
    /* GF1 reset: everything is the guest's again */
    isa8888_io_write(br, 0x343, 0x4C);
    isa8888_io_write(br, 0x345, 0x00);
    isa8888_io_write(br, 0x345, 0x07);
    w = pio_upload(br, s, phys, 512, 0xA9, &written);
    CHECK(written == 512, "word=%u: reset invalidates all (%u written)", word, written);
    CHECK(s->arms == 0 && s->g_kicks == 0, "word=%u: still no DMA on the card", word);
    s->g_resets = 0;
    s->g_stops = 0;
    isa8888_destroy(br);
    CHECK(s->g_stops == 32 && s->g_resets == 1 && s->g_reg == 0x4C,
          "word=%u: destroy stops 32 voices and resets the GF1 (%u/%u)", word, s->g_stops, s->g_resets);
  }
  CHECK(violations(s) == 0, "rule violations");
  free(s);
}
/* Patch loads: any size up to 64 KB, any DRAM address, banks and the 1 MB
   wrap, 8- and 16-bit data: PIO lands exactly where DDMA would. */
static void test_gus_pio_sizes(void) {
  static const uint32_t sizes[] = { 1, 2, 3, 511, 4097, 32768, 65536 };
  static const uint32_t drams[] = { 0x00000, 0x3FFF0, 0x7FF00, 0xFFF80 };
  static const uint8_t kicks[] = { 0x21, 0xC1 };
  sim *s = (sim *)malloc(sizeof(sim));
  unsigned si, di, ki, wd, wp, bad = 0, runs = 0;
  printf("GUS PIO sizes and DRAM banks\n");
  for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); ++si)
    for (di = 0; di < sizeof(drams) / sizeof(drams[0]); ++di)
      for (ki = 0; ki < sizeof(kicks); ++ki) {
        uint32_t phys = sizes[si] == 65536 ? 0x30000 : 0x3F000;
        uint8_t *d = upload_once(s, 0, kicks[ki], phys, sizes[si], drams[di], &wd);
        uint8_t *p = upload_once(s, 1, kicks[ki], phys, sizes[si], drams[di], &wp);
        runs++;
        if (memcmp(d, p, 0x100000) != 0) {
          bad++;
          printf("  mismatch: %u bytes to %05X kick %02X\n", (unsigned)sizes[si],
                 (unsigned)drams[di], kicks[ki]);
        }
        if (sizes[si] == 65536 && di == 1 && ki == 0)
          printf("  64 KB upload: %u port writes\n", wp);
        free(d);
        free(p);
      }
  CHECK(bad == 0, "%u of %u size/address/kick cases differ from ddma", bad, runs);
  CHECK(violations(s) == 0, "rule violations");
  free(s);
}
/* Music + SFX: high-bank patch loads, guest pokes/peeks with their own
   43h/44h, and ring uploads interleaved; the ring in card DRAM must always be
   what the game uploaded.  Plus verify and no-skip modes. */
static void ring_upload(isa8888_bridge *br, sim *s, uint32_t slot, uint8_t seed) {
  uint32_t i, dram = slot * 0x200u, phys = 0x50000;
  unsigned w;
  for (i = 0; i < 512; ++i)
    s->ram[phys + i] = (uint8_t)(seed + (i & 7) * 3);
  guest_w16(br, 0x42, (uint16_t)(dram >> 4));
  (void)pio_upload(br, s, phys, 512, 0xA9, &w);
  CHECK(dram_matches(s, phys, 512, dram, 0xA9), "ring slot %u seed %02X in DRAM", (unsigned)slot, seed);
}

static void test_gus_music_mix(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  unsigned mode, step, w;
  uint32_t i;
  printf("GUS PIO ring vs patch loads, pokes, verify\n");
  for (mode = 0; mode < 3; ++mode) { /* 0 skip, 1 no skip, 2 verify */
    isa8888_stats st;
    make_pio = 1;
    make_noskip = mode == 1;
    make_verify = mode == 2;
    br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
    make_pio = 0;
    make_noskip = make_verify = 0;
    for (step = 0; step < 48; ++step) {
      uint32_t slot = step % 16u;
      ring_upload(br, s, slot, (uint8_t)(step / 3u)); /* data repeats now and then */
      if (step % 5 == 1) { /* a patch chunk in a high bank, 16-bit data */
        uint32_t dram = 0x20000u + step * 0x3000u;
        for (i = 0; i < 3000; ++i)
          s->ram[0x60000 + i] = (uint8_t)(i * 5 + step);
        guest_w16(br, 0x42, (uint16_t)(dram >> 4));
        (void)pio_upload(br, s, 0x60000, 3000, 0xC1, &w);
        CHECK(dram_matches(s, 0x60000, 3000, dram, 0xC1), "patch at %05X", (unsigned)dram);
      }
      if (step % 7 == 3) { /* the guest pokes and peeks a ring byte itself */
        uint32_t a = slot * 0x200u + 17u;
        guest_w16(br, 0x43, (uint16_t)a);
        guest_w16(br, 0x44, 0x0000);
        isa8888_io_write(br, 0x347, 0x5A);
        CHECK(isa8888_io_read(br, 0x347) == 0x5A, "guest peek sees its poke");
        guest_w16(br, 0x43, 0x0000);
        guest_w16(br, 0x44, 0x0F00); /* and leaves 44h in bank 15 */
      }
    }
    isa8888_get_stats(br, &st);
    CHECK(st.pio_verify_bad == 0, "mode %u: no verify mismatches (%u)", mode, st.pio_verify_bad);
    if (mode == 2) { /* corrupt the card behind the bridge: verify must see it */
      for (i = 0; i < 512; ++i)
        s->gdram[0x200u * 3u + i] ^= 0xFF;
      for (i = 0; i < 512; ++i) /* slot 3 last got step 35's data: skipped */
        s->ram[0x50000 + i] = (uint8_t)(35 / 3 + (i & 7) * 3);
      guest_w16(br, 0x42, (uint16_t)((0x200u * 3u) >> 4));
      (void)pio_upload(br, s, 0x50000, 512, 0xA9, &w);
      isa8888_get_stats(br, &st);
      CHECK(st.pio_verify_bad == 3, "verify catches a stale ring (%u)", st.pio_verify_bad);
    }
    if (mode == 1) {
      ring_upload(br, s, 3, (uint8_t)(47 / 3));
      isa8888_get_stats(br, &st);
      CHECK(st.pio_written == st.pio_bytes, "no skip: every byte written (%u of %u)",
            (unsigned)st.pio_written, (unsigned)st.pio_bytes);
    }
    isa8888_destroy(br);
  }
  CHECK(violations(s) == 0, "rule violations");
  free(s);
}
/* Voice register writes are kept apart in real time; nothing else waits. */
static void test_gus_dram_check(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  uint8_t v;
  printf("GUS DRAM read check\n");
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  isa8888_io_write(br, 0x343, 0x44);  /* DRAM address bits 16-19 */
  isa8888_io_write(br, 0x345, 0x04);
  isa8888_io_write(br, 0x343, 0x43);  /* bits 0-15 */
  isa8888_io_write(br, 0x344, 0x10);
  isa8888_io_write(br, 0x345, 0x00);
  isa8888_io_write(br, 0x347, 0x55);  /* poke 40010 */
  v = isa8888_io_read(br, 0x347);
  isa8888_get_stats(br, &st);
  CHECK(v == 0x55 && st.dram_pokes == 1 && st.dram_reads == 1 && st.dram_reads_known == 1 &&
        st.dram_read_mismatches == 0, "a peek of a poked byte matches");
  s->gdram[0x40010] = 0xAA;           /* the card loses it */
  v = isa8888_io_read(br, 0x347);
  isa8888_get_stats(br, &st);
  CHECK(v == 0xAA && st.dram_read_mismatches == 1, "a changed byte is counted (%u)",
        st.dram_read_mismatches);
  isa8888_io_write(br, 0x344, 0x11);  /* 40011: never written */
  (void)isa8888_io_read(br, 0x347);
  isa8888_get_stats(br, &st);
  CHECK(st.dram_reads == 3 && st.dram_reads_known == 2 && st.dram_read_mismatches == 1,
        "an unknown byte is not compared");
  isa8888_destroy(br);
  free(s);
}

static void test_gus_irq_poll(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  printf("GUS extra IRQ status poll\n");
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  isa8888_io_write(br, 0x240, 0x08);  /* mixctl: IRQs on */
  isa8888_io_write(br, 0x342, 3);     /* the guest's voice and register selection */
  isa8888_io_write(br, 0x343, 0x0D);
  s->g_irqstat = 0x20;                /* a wave IRQ pending on the card */
  isa8888_poll_irq(br);
  isa8888_get_stats(br, &st);
  CHECK(s->irq_raised == 1 && s->irq_line && st.irq_polls == 1,
        "a wave IRQ is raised by the extra poll (%u raised)", s->irq_raised);
  CHECK(s->last_port == 0x8246 && s->g_reg == 0x0D, "the poll reads only 2x6 and leaves reg select alone (%04X, %02X)", s->last_port, s->g_reg);
  isa8888_poll_irq(br);
  CHECK(s->irq_raised == 1, "not raised twice for one status");
  isa8888_destroy(br);
  free(s);
}

/* gus voice write: 16-bit value to voice v, register reg */
static void gw16(isa8888_bridge *br, unsigned v, uint8_t reg, uint16_t val) {
  isa8888_io_write(br, 0x342, (uint8_t)v);
  isa8888_io_write(br, 0x343, reg);
  isa8888_io_write(br, 0x344, (uint8_t)val);
  isa8888_io_write(br, 0x345, (uint8_t)(val >> 8));
}

static void test_gus_voice_watch(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  printf("GUS streaming voice watch\n");
  make_watch = 5;
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  make_watch = 0;
  /* voice 0 streams D1920-D1A1F with rollover, like Duke 3D */
  gw16(br, 0, 0x02, 0x1A32); gw16(br, 0, 0x03, 0x3E00);
  gw16(br, 0, 0x04, 0x1A34); gw16(br, 0, 0x05, 0x3E00);
  isa8888_io_write(br, 0x343, 0x0D); isa8888_io_write(br, 0x345, 0x44);
  isa8888_io_write(br, 0x343, 0x00); isa8888_io_write(br, 0x345, 0x20);
  isa8888_io_write(br, 0x342, 5);     /* the guest goes on with voice 5, reg 0D */
  isa8888_io_write(br, 0x343, 0x0D);
  s->g_vpos[0] = 0xD1980;             /* inside its buffer */
  isa8888_poll_irq(br);
  isa8888_get_stats(br, &st);
  CHECK(st.watch_samples == 1 && st.watch_escapes == 0, "a voice inside its buffer is fine (%u, %u)",
        st.watch_samples, st.watch_escapes);
  CHECK(s->g_vsel == 5 && s->g_reg == 0x0D, "the guest's voice and register selection put back (%u, %02X)",
        s->g_vsel, s->g_reg);
  s->g_vpos[0] = 0x00400;             /* ran on, wrapped, into the patches */
  s->now += 6000;
  isa8888_poll_irq(br);
  isa8888_get_stats(br, &st);
  CHECK(st.watch_samples == 2 && st.watch_escapes == 1, "a voice far past its end is found (%u, %u)",
        st.watch_samples, st.watch_escapes);
  s->now += 1000;                     /* sooner than 5 ms: no sample */
  isa8888_poll_irq(br);
  isa8888_get_stats(br, &st);
  CHECK(st.watch_samples == 2, "sampled every 5 ms only");
  isa8888_io_write(br, 0x343, 0x00);  /* the guest loops the voice: not watched */
  isa8888_io_write(br, 0x342, 0);
  isa8888_io_write(br, 0x345, 0x28);
  s->now += 6000;
  isa8888_poll_irq(br);
  isa8888_get_stats(br, &st);
  CHECK(st.watch_samples == 2, "a looping voice is not watched");
  isa8888_io_write(br, 0x344, 0x12);  /* half a 16-bit write: no sample now */
  isa8888_io_write(br, 0x343, 0x00); isa8888_io_write(br, 0x345, 0x20);
  isa8888_io_write(br, 0x344, 0x12);
  s->now += 6000;
  isa8888_poll_irq(br);
  isa8888_get_stats(br, &st);
  CHECK(st.watch_samples == 2, "no sample in the middle of a 16-bit write");
  isa8888_io_write(br, 0x345, 0x00);  /* the write completes */
  s->now += 6000;
  isa8888_tick(br);                   /* the normal tick runs the watch too */
  isa8888_tick(br);
  isa8888_get_stats(br, &st);
  CHECK(st.watch_samples == 3, "the tick samples as well (%u)", st.watch_samples);
  isa8888_destroy(br);
  free(s);
}

static void test_gus_reg_gap(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  uint64_t t0;
  printf("GUS voice register write gap\n");
  make_gap = 100;
  br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
  make_gap = 0;
  isa8888_io_write(br, 0x342, 7);    /* voice 7 */
  isa8888_io_write(br, 0x343, 0x00); /* voice control */
  t0 = s->now;
  isa8888_io_write(br, 0x345, 0x03); /* stop */
  isa8888_io_write(br, 0x345, 0x03); /* the double write: must wait */
  isa8888_get_stats(br, &st);
  CHECK(st.gap_waits == 1 && s->now - t0 >= 100, "second stop waited (%u waits, %u us)",
        st.gap_waits, (unsigned)(s->now - t0));
  sim_step(s, 500);
  isa8888_io_write(br, 0x343, 0x0D);  /* long after: no wait */
  isa8888_get_stats(br, &st);
  CHECK(st.gap_waits == 1, "no wait when the gap already passed");
  isa8888_io_write(br, 0x345, 0x40);  /* ramp control: voice reg */
  isa8888_io_write(br, 0x342, 8);     /* voice select right after: waits */
  isa8888_get_stats(br, &st);
  CHECK(st.gap_waits == 2, "voice select after a voice write waits (%u)", st.gap_waits);
  isa8888_io_write(br, 0x343, 0x44);  /* global regs: no gap after them */
  isa8888_io_write(br, 0x345, 0x00);
  isa8888_io_write(br, 0x343, 0x43);
  isa8888_io_write(br, 0x344, 0x00);
  isa8888_io_write(br, 0x246, 0x00);  /* other ports never wait */
  isa8888_get_stats(br, &st);
  CHECK(st.gap_waits == 2, "global register writes do not wait (%u)", st.gap_waits);
  isa8888_destroy(br);
  free(s);
}
/* GUS PIO through port batches: the card must see exactly the per-port
   sequence; no batch over the driver cap; fallback without port_batch. */
static void batch_script(isa8888_bridge *br, sim *s) {
  uint32_t i;
  unsigned w;
  for (i = 0; i < 9000; ++i)
    s->ram[0x40000 + i] = (uint8_t)(i * 7 + 3);
  guest_w16(br, 0x42, 0x0040);                     /* 512 at 00400 */
  (void)pio_upload(br, s, 0x40000, 512, 0xA9, &w);
  (void)pio_upload(br, s, 0x40000, 512, 0xA9, &w); /* unchanged: skipped */
  guest_w16(br, 0x42, (uint16_t)(0xFF000u >> 4));  /* 8-bit, crosses into bank F.. wrap */
  (void)pio_upload(br, s, 0x40000, 9000, 0x21, &w);
  guest_w16(br, 0x43, 0x1234);                      /* a guest poke between */
  guest_w16(br, 0x44, 0x0300);
  isa8888_io_write(br, 0x347, 0x77);
  guest_w16(br, 0x42, (uint16_t)(0x3FF00u >> 4));  /* 16-bit data across a bank */
  (void)pio_upload(br, s, 0x40100, 3000, 0xC1, &w);
}

static void test_gus_batch(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  static uint32_t ref[1u << 20];
  static uint8_t refdram[0x100000];
  static uint8_t worddram[0x100000];
  unsigned ref_n = 0, word, mode;
  isa8888_bridge *br;
  isa8888_stats st;
  printf("GUS PIO port batches\n");
  for (word = 0; word < 3; ++word) { /* 2 = gus pio dword */
    for (mode = 0; mode < 4; ++mode) { /* 0 per-port, 1 batch, 2 no port_batch, 3 batch off */
      make_pio = 1;
      make_pio_word = word ? 1 : 0;
      make_pio_dword = word == 2;
      make_batch = mode == 1 || mode == 3;
      make_batch_off = mode == 3;
      br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
      make_pio = 0; make_pio_word = make_pio_dword = -1; make_batch = make_batch_off = 0;
      g_oplog_n = 0; g_oplog_on = 1; g_batches = g_batch_max = 0;
      batch_script(br, s);
      g_oplog_on = 0;
      isa8888_get_stats(br, &st);
      if (mode == 0) {
        memcpy(ref, g_oplog, g_oplog_n * sizeof(uint32_t));
        ref_n = g_oplog_n;
        memcpy(refdram, s->gdram, sizeof(refdram));
        CHECK(st.batches == 0, "per-port: no batches");
        if (word == 1)
          memcpy(worddram, s->gdram, sizeof(worddram));
        else if (word == 2)
          CHECK(!memcmp(worddram, s->gdram, sizeof(worddram)),
                "dword: same DRAM as the 16-bit path (%u ops vs more)", ref_n);
      } else {
        CHECK(g_oplog_n == ref_n && !memcmp(g_oplog, ref, ref_n * sizeof(uint32_t)),
              "word %u mode %u: same port sequence as per-port (%u vs %u ops)", word, mode,
              g_oplog_n, ref_n);
        CHECK(!memcmp(s->gdram, refdram, sizeof(refdram)), "word %u mode %u: same DRAM", word, mode);
        if (mode == 1) {
          CHECK(st.batches == g_batches && st.batches >= 4, "batches sent (%u)", st.batches);
          CHECK(g_batch_max <= ISA8888_BATCH_MAX, "no batch over the cap (%u)", g_batch_max);
          CHECK(g_batch_max == ISA8888_BATCH_MAX, "the 9000-byte upload filled a batch (%u)", g_batch_max);
          printf("  word=%u: %u ops in %u batches (largest %u)\n", word, (unsigned)st.batch_ops,
                 st.batches, g_batch_max);
        } else {
          CHECK(st.batches == 0 && g_batches == 0, "mode %u: per-port fallback", mode);
        }
      }
      isa8888_destroy(br);
    }
  }
  CHECK(violations(s) == 0, "rule violations");
  free(s);
}
static void test_sb_single(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  uint32_t i, n = 3000, phys = 0x52000, blk;
  printf("SB single-cycle playback\n");
  CHECK(br != NULL, "create");
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  for (i = 0; i < 2 * n; ++i)
    s->ram[phys + i] = tone(i);

  dsp(br, 0x40); dsp(br, 256 - 45); /* 22222 Hz */
  for (blk = 0; blk < 2; ++blk) {
    unsigned irqs = s->irq_raised;
    program_8237(s, phys + blk * n, n, 0);
    dsp(br, 0x14); dsp(br, (uint8_t)((n - 1) & 0xFF));
    CHECK(s->arms == blk, "not armed before the last command byte");
    dsp(br, (uint8_t)((n - 1) >> 8));
    CHECK(s->arms == blk + 1 && s->count == n, "armed with the exact block length");
    for (i = 0; i < 400 && s->irq_raised == irqs; ++i) {
      sim_step(s, 1000);
      isa8888_tick(br);
      if (s->irq_raised == irqs)
        CHECK(!s->dma.tc, "no TC shown to the guest before the IRQ");
    }
    CHECK(s->irq_raised == irqs + 1, "IRQ after block %u", (unsigned)blk);
    CHECK(i >= 135 && i <= 141, "IRQ after about 135 ms (%u)", (unsigned)i);
    CHECK(s->dma.tc && s->dma.masked, "8237 shadow at TC");
    (void)isa8888_io_read(br, 0x22E);
    CHECK(!s->irq_line, "IRQ acknowledged through 2xEh");
  }
  CHECK(s->played_n == 2 * n, "card played %u bytes", (unsigned)s->played_n);
  for (i = 0; i < s->played_n && s->played[i] == tone(i); ++i) {}
  CHECK(i == s->played_n, "played data matches guest RAM (first diff at %u)", (unsigned)i);
  CHECK(s->arms == 2 && s->finishes == 2, "arm/finish balanced");

  /* DSP reset in the middle of a block tears the channel down */
  program_8237(s, phys, n, 0);
  dsp(br, 0x14); dsp(br, 0xFF); dsp(br, 0x0F);
  sim_step(s, 5000);
  isa8888_tick(br);
  s->s_playing = 0; /* the reset stops the card */
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  CHECK(s->arms == 3 && s->finishes == 3 && !s->armed, "reset finishes the channel");

  /* F2h: IRQ on demand (used by IRQ auto-detection) */
  {
    unsigned irqs = s->irq_raised;
    dsp(br, 0xF2);
    CHECK(s->irq_raised == irqs + 1, "F2h raises the IRQ");
  }
  CHECK(violations(s) == 0, "rule violations: io_after_tc=%u overrun=%u early=%u",
        s->v_io_after_tc, s->v_overrun, s->v_early_finish);
  isa8888_destroy(br);
  free(s->played);
  free(s);
}

/* 2026-12-14: DMX sent FAh (8051 RAM write: address, value) on an SB Pro.
   Its two argument bytes must not be parsed as commands: here the address is
   14h, which as a command would start a single-cycle transfer. */
static void test_sb_fa_args(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  isa8888_stats st;
  unsigned arms0;
  printf("SB FAh (8051 RAM write) takes two argument bytes\n");
  CHECK(br != NULL, "create");
  dsp(br, 0x40); dsp(br, 256 - 45);
  program_8237(s, 0x52000, 4096, 0);
  arms0 = s->arms;
  dsp(br, 0xFA); dsp(br, 0x14); dsp(br, 0x34);
  sim_step(s, 2000);
  isa8888_tick(br);
  CHECK(s->arms == arms0 && !s->armed, "FAh 14h 34h starts no transfer (arms %u -> %u)", arms0, (unsigned)s->arms);
  memset(&st, 0, sizeof(st));
  isa8888_get_stats(br, &st);
  CHECK(st.sb_dsp_cmd_n[0xFA] == 1 && st.sb_dsp_cmd_n[0x14] == 0 && st.sb_dsp_cmd_n[0x34] == 0,
        "counted as one FAh, its arguments not as commands (FA %u, 14 %u, 34 %u)",
        (unsigned)st.sb_dsp_cmd_n[0xFA], (unsigned)st.sb_dsp_cmd_n[0x14], (unsigned)st.sb_dsp_cmd_n[0x34]);
  /* the next byte is a command again: F2h raises the IRQ */
  {
    unsigned irqs = s->irq_raised;
    dsp(br, 0xF2);
    CHECK(s->irq_raised == irqs + 1, "the byte after FAh's arguments is parsed as a command (F2h IRQ)");
  }
  CHECK(violations(s) == 0, "rule violations");
  isa8888_destroy(br);
  free(s);
}

static void test_sb_autoinit(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  const uint32_t ring = 4096, blk = 2048, phys = 0x6A000;
  uint32_t i, ms, filled, e, glitches = 0, irqs_seen = 0;
  printf("SB auto-init streaming\n");
  CHECK(br != NULL, "create");
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);

  for (i = 0; i < ring; ++i)
    s->ram[phys + i] = tone(i);
  filled = ring;
  program_8237(s, phys, ring, 1);
  dsp(br, 0x40); dsp(br, 256 - 45);
  dsp(br, 0x48); dsp(br, (uint8_t)((blk - 1) & 0xFF)); dsp(br, (uint8_t)((blk - 1) >> 8));
  dsp(br, 0x1C);
  CHECK(s->arms == 1, "armed on 1Ch");

  for (ms = 0; ms < 8000; ++ms) {
    unsigned before = s->irq_raised;
    sim_step(s, 1000);
    isa8888_tick(br);
    if (s->irq_raised != before) {
      /* the game's ISR: ack, then refill the half that just finished */
      uint32_t half = irqs_seen & 1;
      (void)isa8888_io_read(br, 0x22E);
      for (i = 0; i < blk; ++i)
        s->ram[phys + half * blk + i] = tone(filled + i);
      filled += blk;
      irqs_seen++;
    }
    /* the 8237 count a game might poll must stay inside the ring */
    CHECK(s->dma.cur_count < ring, "8237 count in range");
    if (failures > 20) break;
  }
  /* stop the way games do: pause, then reset.  Rule 5: D0h leaves the
     channel live (the card's last request is served), the reset finishes. */
  dsp(br, 0xD0);
  CHECK(s->armed, "pause keeps the channel live");

  {
    uint32_t expect_bytes = (uint32_t)(8000ull * 22222ull / 1000ull);
    uint32_t expect_irqs = expect_bytes / blk;
    CHECK(s->played_n + 64 >= expect_bytes && s->played_n <= expect_bytes + 64,
          "played %u of ~%u bytes", (unsigned)s->played_n, (unsigned)expect_bytes);
    CHECK(irqs_seen + 1 >= expect_irqs && irqs_seen <= expect_irqs + 1,
          "IRQs %u of ~%u", (unsigned)irqs_seen, (unsigned)expect_irqs);
  }
  /* The played stream must be the tone, in order.  A re-arm may repeat or
     drop a byte or two; count those. */
  e = 0;
  for (i = 0; i < s->played_n; ++i) {
    if (s->played[i] == tone(e)) {
      e++;
      continue;
    }
    {
      int d, found = 0;
      for (d = -8; d <= 8 && !found; ++d) {
        if ((int)e + d >= 0 && s->played[i] == tone(e + d) &&
            i + 1 < s->played_n && s->played[i + 1] == tone(e + d + 1)) {
          e = e + d + 1;
          found = 1;
        }
      }
      glitches++;
      if (!found)
        e++;
    }
  }
  printf("  segments=%u glitch bytes=%u card stall=%llu us\n", s->arms,
         (unsigned)glitches, (unsigned long long)s->s_stall_us);
  CHECK(glitches <= s->arms, "stream continuity (%u glitches over %u segments)",
        (unsigned)glitches, s->arms);
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  CHECK(!s->armed && s->s_resets_live == 1, "reset reached the card on a live channel, then finished");
  settle(s, br);
  CHECK(s->arms >= 5 && s->arms == s->finishes, "re-armed in segments (%u/%u)", s->arms, s->finishes);
  CHECK(s->s_stall_us < 2000, "card never starved for long");
  CHECK(s->v_strand == 0, "card DREQ never left pending under a masked channel");
  CHECK(violations(s) == 0, "rule violations: io_after_tc=%u overrun=%u early=%u",
        s->v_io_after_tc, s->v_overrun, s->v_early_finish);
  isa8888_destroy(br);
  free(s->played);
  free(s);
}

/* ---------------------------------------------------- SB session ring (a)

   sb ring (2026-12-13): the channel is armed once, right after the guest's
   40h xx, as an auto-init ring over a fixed 32 KB host buffer, and only the
   exit finishes it.  The sim card runs at -932 ppm against the host (boot
   21:11 irqtime) and shows its block IRQ in mixer 82h bit 0. */

/* The invariant: after the first DSP write, the only DDMA calls are the
   session arm (right after a complete 40h xx, or the late arm) and the exit
   finish, and the finish follows a card read. */
static void ses_invariant(const sim *s, const char *what, int late) {
  CHECK(s->ddma_after_dsp == 2 && s->arms == 1 && s->ring_arms == 1 && s->finishes == 1,
        "%s: DDMA calls after the first DSP write %u (arms %u, rings %u, finishes %u): only the session arm and the exit finish are allowed",
        what, s->ddma_after_dsp, s->arms, s->ring_arms, s->finishes);
  CHECK(late || s->arm_after_40 == 1, "%s: the arm came right after the guest's 40h xx (%u)", what, s->arm_after_40);
  CHECK(s->fin_after_w == 0, "%s: the exit finish followed a card write", what);
  CHECK(s->v_strand == 0 && !s->armed, "%s: DREQ left pending (%u) or channel left armed", what, s->v_strand);
  CHECK(violations(s) == 0, "%s: rule violations: io_after_tc=%u overrun=%u early=%u strand=%u wedge=%u bad_port=%u",
        what, s->v_io_after_tc, s->v_overrun, s->v_early_finish, s->v_strand, s->v_wedge, s->v_bad_port);
}

/* Played bytes against gen(e), allowing a repeated or dropped byte or two:
   returns the number of bytes that did not follow. */
static uint32_t stream_glitches(const sim *s, uint32_t from, uint32_t to, uint32_t e0,
                                uint8_t (*gen)(uint32_t)) {
  uint32_t i, e = e0, g = 0;
  for (i = from; i < to; ++i) {
    int d, found = 0;
    if (s->played[i] == gen(e)) {
      e++;
      continue;
    }
    for (d = -8; d <= 8 && !found; ++d)
      if ((int)e + d >= 0 && s->played[i] == gen(e + d) && i + 1 < to && s->played[i + 1] == gen(e + d + 1)) {
        e = e + d + 1;
        found = 1;
      }
    g++;
    if (!found)
      e++;
  }
  return g;
}

/* The bridge's lag for auto-init (SES_LAG_US = 6 ms, at most one block):
   the card plays that many bytes of silence before the guest's stream. */
#define T_LAG(rate, blk) ((uint32_t)((uint64_t)g_lag_us * (rate) / 1000000ull) < (blk) ? \
                          (uint32_t)((uint64_t)g_lag_us * (rate) / 1000000ull) : (blk))

typedef struct ai_guest {
  uint32_t phys, ring, blk, filled, irqs, half;
  uint16_t ackport;       /* 0: 22Eh (8-bit); SB16 16-bit: 22Fh */
  uint8_t (*gen)(uint32_t);
  uint64_t irq_t[64];
} ai_guest;

/* A game's auto-init loop: at every IRQ acknowledge, then refill the block
   that just finished (two halves, or Apogee's 16 blocks of 256). */
static void ai_run(sim *s, isa8888_bridge *br, ai_guest *g, uint32_t ms) {
  uint32_t k, i;
  for (k = 0; k < ms; ++k) {
    unsigned before = s->irq_raised;
    sim_step(s, 1000);
    isa8888_tick(br);
    if (s->irq_raised != before) {
      (void)isa8888_io_read(br, g->ackport ? g->ackport : 0x22E);
      for (i = 0; i < g->blk; ++i)
        s->ram[g->phys + g->half * g->blk + i] = g->gen(g->filled + i);
      g->filled += g->blk;
      g->half = (g->half + 1u) % (g->ring / g->blk); /* the block that just finished */
      if (g->irqs < 64)
        g->irq_t[g->irqs] = s->now;
      g->irqs++;
    }
    CHECK(s->dma.cur_count < g->ring, "8237 count in range");
    if (failures > 30)
      break;
  }
}

static isa8888_bridge *sb_play(sim *s, int ring, uint32_t phys, uint32_t len, int autoinit,
                               uint32_t ms);
static void sb_done(sim *s, isa8888_bridge *br, const char *what);
static uint8_t tone2(uint32_t i) { return (uint8_t)(0x40 + ((i * 7u) & 0x3F)); }

static void test_sb_ring(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  ai_guest g;
  isa8888_stats st;
  uint32_t i, p0, p1, irqs0;
  printf("SB session ring: auto-init game loop, D0/D4, 40h change, mask, DAh, exit\n");
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0;
  CHECK(br != NULL, "create");
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 4096; g.blk = 2048; g.gen = tone; g.filled = g.ring;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone(i);
  program_8237(s, g.phys, g.ring, 1);
  isa8888_io_write(br, 0x224, 0x22); /* the guest's mixer index (master volume) */
  CHECK(s->arms == 0, "nothing armed before the 40h");
  dsp(br, 0x40); dsp(br, 256 - 45);
  CHECK(s->arms == 1 && s->ring_arms == 1 && s->count == 32768 && s->arm_after_40 == 1,
        "armed once, as a 32 KB ring, right after 40h xx (arms %u, rings %u, count %u)", s->arms, s->ring_arms, (unsigned)s->count);
  CHECK(s->log_ring_path == 1, "the armed line names the backend's arm path (%u)", s->log_ring_path);
  dsp(br, 0x48); dsp(br, (uint8_t)((g.blk - 1) & 0xFF)); dsp(br, (uint8_t)((g.blk - 1) >> 8));
  dsp(br, 0x1C);
  CHECK(s->arms == 1 && s->finishes == 0, "no DDMA call at 48h or 1Ch");

  ai_run(s, br, &g, 8000);
  CHECK(s->arms == 1 && s->finishes == 0, "8 s, five ring wraps: never re-armed or finished");
  {
    uint32_t expect = (uint32_t)(8000ull * 22222ull * (1000000ull - 932ull) / 1000000000ull);
    CHECK(s->played_n + 64 >= expect && s->played_n <= expect + 64, "played %u of ~%u bytes", (unsigned)s->played_n, (unsigned)expect);
    CHECK(g.irqs + 1 >= expect / g.blk && g.irqs <= expect / g.blk + 1, "IRQs %u of ~%u", g.irqs, expect / g.blk);
  }
  p0 = stream_glitches(s, T_LAG(22222, 2048), s->played_n, 0, tone);
  isa8888_get_stats(br, &st);
  printf("  8 s: %u bytes, %u IRQs, glitch bytes %u, card stall %llu us, %u host ring writes, %u mixer reads\n", (unsigned)s->played_n,
         g.irqs, p0, (unsigned long long)s->s_stall_us, st.sb_ring_writes, st.sb_mixer_polls);
  CHECK(p0 == 0 && s->s_stall_us == 0, "stream exact across the wraps (%u bytes off), card never starved", p0);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_irq_card + 1 >= g.irqs && st.sb_irq_timed == 0, "IRQs from the card's block end (%u card, %u timed)",
        st.sb_irq_card, st.sb_irq_timed);
  CHECK(st.sb_mixer_polls <= 6 * g.irqs + 6, "mixer 82h read only near block ends (%u reads for %u IRQs)", st.sb_mixer_polls, g.irqs);
  /* 2026-12-13: read-only polls.  The index 82h went to the card once at
     the arm (no transfer yet); during the transfer the bridge never wrote
     the card. */
  CHECK(s->mix_idx == 0x82 && s->bw_dma == 0, "card mixer index 82h kept, no bridge write during DMA (index %02X, %u writes)",
        s->mix_idx, s->bw_dma);
  {
    unsigned mw = s->mix_idx_w, timed0 = st.sb_irq_timed;
    uint32_t pol0 = st.sb_mixer_polls;
    (void)isa8888_io_read(br, 0x225); /* the guest reads its own mixer register */
    CHECK(s->mix_idx == 0x22 && s->mix_idx_w == mw + 1, "the guest's mixer read goes to its own index (%02X)", s->mix_idx);
    ai_run(s, br, &g, 400);
    isa8888_get_stats(br, &st);
    CHECK(st.sb_mixer_polls == pol0 && st.sb_mixer_skipped > 0 && st.sb_irq_timed > timed0 && s->mix_idx == 0x22 && s->bw_dma == 0,
          "then no mixer poll during DMA (its index would need a write): IRQs from time (%u polls, %u skipped, %u timed, index %02X)",
          st.sb_mixer_polls - pol0, st.sb_mixer_skipped, st.sb_irq_timed - timed0, s->mix_idx);
  }
  /* the period the guest sees is the card's (-932 ppm), not the host's */
  if (g.irqs >= 40) {
    double per = (double)(g.irq_t[39] - g.irq_t[9]) / 30.0, want = 2048.0 * 1e6 / 22222.0 / (1.0 - 932e-6);
    CHECK(per > want - 30.0 && per < want + 30.0, "IRQ period %.1f us, card %.1f us", per, want);
  }

  /* D0h / D4h: the ring stays; the byte the live channel serves after D0h
     is counted, so the stream goes on exactly */
  dsp(br, 0xD0);
  p0 = s->played_n;
  ai_run(s, br, &g, 50);
  CHECK(s->played_n == p0 && s->armed && s->finishes == 0, "paused: nothing played, ring armed");
  dsp(br, 0xD4);
  ai_run(s, br, &g, 1000);
  p1 = stream_glitches(s, T_LAG(22222, 2048), s->played_n, 0, tone);
  CHECK(s->played_n > p0 + 15000 && p1 <= 1 && s->arms == 1, "continue: same ring, stream goes on (%u bytes off)", p1);

  /* 40h mid-session: only the rate changes (iv) */
  dsp(br, 0x40); dsp(br, 256 - 90); /* 11111 Hz */
  irqs0 = g.irqs;
  ai_run(s, br, &g, 1500);
  CHECK(s->arms == 1 && s->finishes == 0, "time constant change: no re-arm");
  if (g.irqs >= irqs0 + 6) {
    double per = (double)(g.irq_t[irqs0 + 5 < 64 ? irqs0 + 5 : 63] - g.irq_t[irqs0 + 2 < 64 ? irqs0 + 2 : 63]) / 3.0;
    double want = 2048.0 * 1e6 / 11111.0 / (1.0 - 932e-6);
    CHECK(irqs0 + 5 >= 64 || (per > want - 1500.0 && per < want + 1500.0), "IRQ period after 40h: %.0f us (card %.0f)", per, want);
  }
  p1 = stream_glitches(s, T_LAG(22222, 2048), s->played_n, 0, tone);
  CHECK(p1 <= 2, "stream through the rate change (%u bytes off)", p1);

  /* guest masks its channel: silence, then its data again; no DDMA call */
  s->dma.masked = 1;
  isa8888_dma_mask_event(br, 1, 1);
  p0 = s->played_n;
  ai_run(s, br, &g, 200);
  CHECK(s->played_n > p0 + 1000 && s->played[s->played_n - 1] == 0x80, "masked: the card hears silence");
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  p0 = s->played_n;
  ai_run(s, br, &g, 200);
  CHECK(s->played[s->played_n - 1] != 0x80 && s->arms == 1 && s->finishes == 0, "unmasked: guest data again, same ring");

  /* DAh: the card stops at its block end; the ring stays armed */
  irqs0 = g.irqs;
  dsp(br, 0xDA);
  ai_run(s, br, &g, 400);
  CHECK(!s->s_playing && g.irqs == irqs0 + 1 && s->armed && s->finishes == 0,
        "DAh: one last IRQ, card stopped, ring still armed (irqs +%u)", g.irqs - irqs0);
  p0 = s->played_n;
  ai_run(s, br, &g, 300);
  CHECK(s->played_n == p0, "idle ring: the card takes nothing (silence costs nothing)");

  /* a new auto-init start on the same ring */
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone2(i);
  g.gen = tone2; g.filled = g.ring; g.half = 0;
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x40); dsp(br, 256 - 45);
  dsp(br, 0x1C);
  p0 = s->played_n;
  ai_run(s, br, &g, 2000);
  p0 += T_LAG(22222, 2048);
  p1 = stream_glitches(s, p0, s->played_n, 0, tone2);
  if (p1) {
    uint32_t q;
    for (q = p0; q < s->played_n && s->played[q] == tone2(q - p0); ++q) {}
    printf("  restart: first difference at %u: %02X, expected %02X (%02X %02X %02X)\n", (unsigned)(q - p0), s->played[q], tone2(q - p0),
           s->played[q + 1], s->played[q + 2], tone2(q - p0 + 1));
  }
  CHECK(s->played_n > p0 + 40000 && p1 == 0 && s->arms == 1, "restart after DAh: same ring, stream exact (%u bytes off)", p1);

  /* exit while playing (vii): DAh, the card's block-end IRQ, then the finish */
  isa8888_destroy(br);
  CHECK(s->s_resets_live == 0 && !s->s_playing && s->finishes == 1, "exit: DAh and the block-end IRQ were enough (resets %u)", s->s_resets_live);
  settle(s, NULL);
  ses_invariant(s, "auto-init session", 0);
  free(s->played);
  free(s);
}

/* Single cycle (14h): the game sends the next block at every IRQ (DMX on an
   SB 1.x does).  Blocks cross the ring's wrap. */
/* 2026-12-13, Doom on the simulated card: against what a real SB + 8237
   would play from guest memory, the bridge played 2011 wrong bytes in 313
   bursts, each starting 12 bytes into a block, and rewrote 184 MB of host
   buffer in 200 s.  Two guest models over a 256-byte auto-init buffer of
   two 128-byte blocks at 11111 Hz:
     0  double buffer: at each IRQ, refill the half that just finished
     1  just ahead: at each IRQ, read the 8237 position P and rewrite from
        P + 12 for the next 232 bytes (what the Doom run looks like)
   The guest acts 300 us after the IRQ is raised. */
static unsigned g_refill_calls;
static void sb_refill_run(int model, uint64_t *mis, unsigned *runs, uint64_t *wbytes, unsigned *irqs) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  const uint32_t phys = 0x6A000, L = model == 2 ? 4096 : 256, n = 128;
  uint32_t i, us, seq = 0, act_at = 0;
  int pending = 0;
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  if (model == 2)
    s->s_ppm = -932;
  for (i = 0; i < L; ++i)
    s->ram[phys + i] = tone(i);
  program_8237(s, phys, L, 1);
  dsp(br, 0x40); dsp(br, 256 - 90);
  dsp(br, 0x48); dsp(br, (uint8_t)(n - 1)); dsp(br, 0);
  s->o_on = 1; s->o_base = phys; s->o_len = L; s->o_lag = T_LAG(11111, n);
  dsp(br, 0x1C);
  for (us = 0; us < (model == 2 ? 8000000u : 3000000u); us += 100) {
    unsigned before = s->irq_raised;
    sim_step(s, 100);
    if (us % 1000u == 0)
      isa8888_tick(br);
    if (s->irq_raised != before) {
      pending = 1;
      act_at = us + 300;
    }
    if (pending && us >= act_at) {
      pending = 0;
      (void)isa8888_io_read(br, 0x22E);
      seq++;
      if (model == 0) {
        uint32_t half = (seq & 1u) ? 0 : n; /* the half that just finished */
        for (i = 0; i < n; ++i)
          s->ram[phys + half + i] = (uint8_t)(seq * 37u + i * 5u);
      } else if (model == 2) {
        /* Doom/DMX (2026-12-13, simulated card): 4096-byte buffer, at each
           IRQ it writes the block after the one now playing */
        uint32_t p = (uint32_t)(s->dma.cur_addr - s->dma.base_addr) % L;
        uint32_t blk = ((p / n) + 1u) % (L / n);
        for (i = 0; i < n; ++i)
          s->ram[phys + blk * n + i] = (uint8_t)(seq * 37u + i * 5u);
      } else {
        uint32_t p = (uint32_t)(s->dma.cur_addr - s->dma.base_addr) % L;
        for (i = 0; i < L - 24; ++i)
          s->ram[phys + (p + 12 + i) % L] = (uint8_t)(seq * 37u + i * 5u);
      }
    }
  }
  *mis = s->o_mis;
  *runs = s->o_runs;
  *wbytes = s->dmaw_bytes;
  g_refill_calls = s->dmaw_calls;
  *irqs = s->irq_raised;
  dsp(br, 0xDA);
  sb_done(s, br, "refill");
  free(s);
}

/* 2026-12-13: emulator stalls.  The Doom/DMX guest (4096-byte buffer,
   128-byte blocks, writes the block after the one playing) on a card at
   -932 ppm; every 2 s the emulator stops for stall_ms (no bridge tick, no
   guest action) while the card plays on.  Two or more card block ends then
   fall between two bridge polls and the mixer shows one pending IRQ.  The
   bridge must keep its position on the card's (no snap back by the blocks
   it missed), give the guest every block end, and the guest's data must
   reach the card from 500 ms after each stall. */
static int64_t g_pe_min, g_pe_max;
static uint32_t g_ack_jitter_us;
static int32_t g_stall_ppm = -932; /* guest ISR runs 300 us + 0..this after the IRQ */
static void sb_stall_run(uint32_t stall_ms, unsigned *blocks, unsigned *irqs, uint64_t *mis_late,
                         int64_t *pos_err, unsigned *timed) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  const uint32_t phys = 0x6A000, L = 4096, n = 128;
  uint32_t i, us, seq = 0, act_at = 0;
  int pending = 0;
  uint64_t mis_mark = 0;
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  s->s_ppm = g_stall_ppm;
  for (i = 0; i < L; ++i)
    s->ram[phys + i] = tone(i);
  program_8237(s, phys, L, 1);
  dsp(br, 0x40); dsp(br, 256 - 90);
  dsp(br, 0x48); dsp(br, (uint8_t)(n - 1)); dsp(br, 0);
  s->o_on = 1; s->o_base = phys; s->o_len = L; s->o_lag = 0;
  dsp(br, 0x1C);
  *mis_late = 0;
  for (us = 0; us < 9000000u; us += 100) {
    unsigned before = s->irq_raised;
    uint32_t ph = us % 2000000u;
    int stalled = us >= 1000000u && ph >= 1000000u && ph < 1000000u + stall_ms * 1000u;
    int counting = us >= 1000000u && (ph >= 1000000u + stall_ms * 1000u + 500000u || ph < 1000000u);
    uint64_t m0 = s->o_mis;
    sim_step(s, 100);
    if (counting)
      *mis_late += s->o_mis - m0;
    if (stalled)
      continue;
    if (us % 1000u == 0)
      isa8888_tick(br);
    if (us >= 500000u) {
      /* card byte minus the guest's 8237 position, all the time */
      int64_t d = (int64_t)(s->o_k % L) - (int64_t)((uint32_t)(s->dma.cur_addr - s->dma.base_addr) % L);
      if (d > (int64_t)L / 2) d -= L;
      if (d < -(int64_t)L / 2) d += L;
      if (d < g_pe_min) g_pe_min = d;
      if (d > g_pe_max) g_pe_max = d;
    }
    if (s->irq_raised != before) {
      static uint32_t rnd = 12345u;
      rnd = rnd * 1103515245u + 12345u;
      pending = 1;
      act_at = us + 300 + (g_ack_jitter_us ? (rnd >> 8) % g_ack_jitter_us : 0u);
    }
    if (pending && us >= act_at) {
      uint32_t p = (uint32_t)(s->dma.cur_addr - s->dma.base_addr) % L;
      uint32_t blk = ((p / n) + 1u) % (L / n);
      pending = 0;
      (void)isa8888_io_read(br, 0x22E);
      seq++;
      for (i = 0; i < n; ++i)
        s->ram[phys + blk * n + i] = (uint8_t)(seq * 37u + i * 5u);
    }
  }
  (void)mis_mark;
  isa8888_get_stats(br, &st);
  *blocks = s->s_blocks;
  *irqs = s->irq_raised;
  *timed = st.sb_irq_timed;
  {
    /* the guest's 8237 position against the card's (both in this lap of
       the 4096-byte buffer) */
    uint32_t guest = (uint32_t)(s->dma.cur_addr - s->dma.base_addr) % L;
    uint32_t card = (uint32_t)(s->o_k % L);
    int64_t d = (int64_t)card - (int64_t)guest;
    if (d > (int64_t)L / 2) d -= L;
    if (d < -(int64_t)L / 2) d += L;
    *pos_err = d;
  }
  dsp(br, 0xDA);
  sb_done(s, br, "stall");
  free(s);
}

static void test_sb_ring_stall(void) {
  /* the last three: limits, printed only.  The guest's ISR runs up to
     15 ms after its IRQ, longer than a block (Doom in DOSBox-X answers within
     1-2 ms), so card IRQs are mostly not seen fresh and block ends come from
     time; two of them also have a card clock 20x worse than the measured
     one.  The bridge before 2026-12-13 failed them as well. */
  static const uint32_t stalls[] = {0, 15, 30, 37, 100, 250, 20, 20, 40, 40, 40, 20};
  static const uint32_t jitter[] = {0, 0, 0, 0, 0, 0, 4000, 9000, 9000, 15000, 15000, 15000};
  static const int32_t ppm[] = {-932, -932, -932, -932, -932, -932, -932, -932, -932, -932, -20000, +20000};
  const unsigned n_checked = 9;
  unsigned k;
  printf("SB session ring: emulator stalls (Doom-like guest, merged card IRQs)\n");
  for (k = 0; k < 12; ++k) {
    unsigned fails0 = (unsigned)failures;
    unsigned blocks, irqs, timed;
    g_ack_jitter_us = jitter[k];
    g_stall_ppm = ppm[k];
    printf("  card clock %+d ppm, guest ISR 300 us + 0..%u us after its IRQ\n", (int)ppm[k], jitter[k]);
    uint64_t mis;
    int64_t pe;
    g_pe_min = 0; g_pe_max = 0;
    sb_stall_run(stalls[k], &blocks, &irqs, &mis, &pe, &timed);
    printf("  stall %3u ms: card byte minus guest 8237 over the run: %+lld to %+lld\n", stalls[k], (long long)g_pe_min, (long long)g_pe_max);
    printf("  stall %3u ms every 2 s: card %u block ends, guest %u IRQs (%u timed), %llu wrong bytes outside the stalls, "
           "guest 8237 %+lld bytes from the card\n", stalls[k], blocks, irqs, timed, (unsigned long long)mis, (long long)pe);
    CHECK(irqs + 1 >= blocks && irqs <= blocks, "stall %u ms: guest IRQs %u for %u card block ends", stalls[k], irqs, blocks);
    CHECK(pe > -(int64_t)128 && pe < (int64_t)128, "stall %u ms: guest position within one block of the card (%+lld)", stalls[k], (long long)pe);
    CHECK(mis == 0, "stall %u ms: the guest's data reaches the card again after each stall (%llu wrong)", stalls[k], (unsigned long long)mis);
    if (stalls[k] * 11111u / 1000u < 2048u - 256u)
      CHECK(g_pe_min > -64 && g_pe_max < (int64_t)(stalls[k] * 11111u / 1000u) + 256,
            "stall %u ms: the guest's 8237 never runs ahead of the card, nor behind it by more than the stall + 2 blocks (%+lld..%+lld)",
            stalls[k], (long long)g_pe_min, (long long)g_pe_max);
    if (k >= n_checked && (unsigned)failures > fails0) {
      printf("  (a limit case, printed only: %u checks above not counted)\n", (unsigned)failures - fails0);
      failures = (int)fails0;
    }
  }
}

static void test_sb_ring_refill(void) {
  uint64_t mis, wb;
  unsigned runs, irqs;
  static const uint32_t lags[] = {0, 1000, 2000, 3000, 4000, 6000};
  unsigned li;
  printf("SB session ring: guest refills against a real SB (oracle)\n");
  for (li = 0; li < 6; ++li) {
    uint64_t m0, m1, w0, w1;
    unsigned r0, r1;
    g_lag_us = lags[li];
    unsigned c0, c1;
    sb_refill_run(0, &m0, &r0, &w0, &irqs);
    c0 = g_refill_calls;
    sb_refill_run(1, &m1, &r1, &w1, &irqs);
    c1 = g_refill_calls;
    printf("  lag %4u us: double buffer %llu wrong in %u runs, just ahead %llu wrong in %u runs; writes %llu / %llu bytes, %u / %u calls\n",
           (unsigned)lags[li], (unsigned long long)m0, r0, (unsigned long long)m1, r1,
           (unsigned long long)w0, (unsigned long long)w1, c0, c1);
  }
  g_lag_us = 0;
  sb_refill_run(0, &mis, &runs, &wb, &irqs);
  CHECK(irqs > 250, "double buffer: guest IRQs %u", irqs);
  CHECK(mis == 0, "double buffer, no lag: %llu wrong bytes in %u runs (want 0)", (unsigned long long)mis, runs);
  CHECK(g_refill_calls < 450u && wb < 10u * 33333u, "double buffer: %u host-buffer writes, %llu bytes in 3 s (old feed: about 2000 writes a second)",
        g_refill_calls, (unsigned long long)wb);
  sb_refill_run(2, &mis, &runs, &wb, &irqs);
  CHECK(mis == 0, "Doom/DMX pattern (4 KB buffer, next block): %llu wrong bytes in %u runs (want 0)", (unsigned long long)mis, runs);
  CHECK(g_refill_calls < 1200u, "Doom/DMX pattern: %u host-buffer writes in 8 s", g_refill_calls);
  g_lag_us = 1000;
  sb_refill_run(1, &mis, &runs, &wb, &irqs);
  CHECK(mis == 0, "just ahead, 1 ms lag: %llu wrong bytes in %u runs (want 0)", (unsigned long long)mis, runs);
  CHECK(g_refill_calls < 450u, "just ahead: %u host-buffer writes in 3 s", g_refill_calls);
  g_lag_us = 0;
}

/* 2026-12-14: Duke3D on an SB Pro writes the voice volume (2x4 = 04h, 2x5 =
   DDh) while the card plays, leaving the card's mixer index at 04h.  With
   sb mixer restore the bridge writes 82h back right after the game's data
   access (then the usual read of base+0): the block-end polls go on and the
   IRQs stay the card's.  The game's next 2x5 read is re-pointed to its own
   index first and gets its register, not 82h. */
static void test_sb_mixer_restore(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  ai_guest g;
  isa8888_stats st;
  uint32_t i, timed0, polls0;
  unsigned ww0;
  printf("SB mixer restore: the game's mixer write during a transfer, index 82h put back\n");
  make_ring = 1; make_mixrestore = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0; make_mixrestore = 0;
  CHECK(br != NULL, "create");
  s->s_ppm = -300;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 4096; g.blk = 256; g.gen = tone; g.filled = g.ring;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone(i);
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x40); dsp(br, 0xA5);
  dsp(br, 0x48); dsp(br, (uint8_t)((g.blk - 1) & 0xFF)); dsp(br, (uint8_t)((g.blk - 1) >> 8));
  dsp(br, 0x1C);
  ai_run(s, br, &g, 1000);
  isa8888_get_stats(br, &st);
  timed0 = st.sb_irq_timed; polls0 = st.sb_mixer_polls;
  CHECK(s->mix_idx == 0x82 && timed0 == 0, "before: index 82h, IRQs from the card (%02X, %u timed)", s->mix_idx, timed0);
  ww0 = (unsigned)st.sb_ww_dma;
  isa8888_io_write(br, 0x224, 0x04);
  isa8888_io_write(br, 0x225, 0xDD);
  isa8888_get_stats(br, &st);
  CHECK(s->mix_idx == 0x82 && st.sb_mix_restores == 1, "after the game's 04h = DD: index back at 82h (%02X), 1 restore (%u)",
        s->mix_idx, (unsigned)st.sb_mix_restores);
  CHECK(st.sb_bridge_writes_dma == 0, "the restore is not counted as a stray bridge write (%u)", (unsigned)st.sb_bridge_writes_dma);
  CHECK((unsigned)st.sb_ww_dma == ww0, "no two card writes without a read between (%u -> %u)", ww0, (unsigned)st.sb_ww_dma);
  ai_run(s, br, &g, 2000);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_irq_timed == timed0 && st.sb_mixer_skipped == 0 && st.sb_mixer_polls > polls0,
        "then the polls go on: IRQs from the card (%u timed, %u skipped, %u more polls)",
        st.sb_irq_timed - timed0, st.sb_mixer_skipped, st.sb_mixer_polls - polls0);
  /* the game reads its own register without writing 2x4 again */
  (void)isa8888_io_read(br, 0x225);
  isa8888_get_stats(br, &st);
  CHECK(s->mix_idx == 0x82 && st.sb_mix_restores == 2, "the game's 2x5 read: re-pointed to 04h, then 82h back (%02X, %u restores)",
        s->mix_idx, (unsigned)st.sb_mix_restores);
  ai_run(s, br, &g, 500);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_irq_timed == timed0 && st.sb_mixer_skipped == 0, "still IRQs from the card (%u timed)", st.sb_irq_timed - timed0);
  dsp(br, 0xDA);
  sb_done(s, br, "mixer restore");
  free(s);
}

/* sb clock steer (2026-12-14): a card 1900 ppm slower than the nominal time
   constant rate (the PicoGUS firmware's resampler, about -64 ppm at D2 mono,
   plus a guessed -900 from its own clock, rounded up), 512-byte blocks at
   40h D2, 120 s.  late: 4 of 5 acks (or all) come 22 ms after the IRQ, after
   the bridge's poll window for the next block end opened, so the card IRQ is
   seen "unsure" and the old code anchors at its own estimate. */
static void steer_run(int steer, int all_late, isa8888_stats *out, uint32_t *glitch, uint32_t *irqs, uint32_t *blocks) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  ai_guest g;
  uint32_t i, k, ack_at = 0, pend = 0;
  make_ring = 1; make_steer = steer;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0; make_steer = -1;
  CHECK(br != NULL, "create");
  s->s_ppm = -1900;
  s->played_cap = 3u << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 4096; g.blk = 512; g.gen = tone; g.filled = g.ring;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone(i);
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x40); dsp(br, 0xD2);
  dsp(br, 0x48); dsp(br, (uint8_t)((g.blk - 1) & 0xFF)); dsp(br, (uint8_t)((g.blk - 1) >> 8));
  dsp(br, 0x1C);
  for (k = 0; k < 120000; ++k) {
    unsigned before = s->irq_raised;
    sim_step(s, 1000);
    isa8888_tick(br);
    if (s->irq_raised != before) {
      pend = 1;
      ack_at = k + ((all_late || (g.irqs % 5u) != 4u) ? 22u : 0u);
    }
    if (pend && k >= ack_at) {
      pend = 0;
      (void)isa8888_io_read(br, 0x22E);
      for (i = 0; i < g.blk; ++i)
        s->ram[g.phys + g.half * g.blk + i] = g.gen(g.filled + i);
      g.filled += g.blk;
      g.half = (g.half + 1u) % (g.ring / g.blk);
      g.irqs++;
    }
    if (failures > 30)
      break;
  }
  isa8888_get_stats(br, out);
  *glitch = stream_glitches(s, T_LAG(21739, 512), s->played_n, 0, tone);
  *irqs = g.irqs;
  *blocks = (uint32_t)(s->played_n / g.blk);
  dsp(br, 0xDA);
  sb_done(s, br, steer ? "clock steer" : "clock steer off");
  free(s);
}

static void test_sb_clock_steer(void) {
  isa8888_stats st;
  uint32_t gl, irqs, blocks;
  printf("SB clock steer: card -1900 ppm, 512-byte blocks at 40h D2, late acks, 120 s\n");
  steer_run(1, 0, &st, &gl, &irqs, &blocks);
  printf("  steer on, 4 of 5 acks late: model %+d ppm, steering %+d ppm (%u updates), fresh error %+d..%+d bytes, all %+d..%+d, "
         "%u late, %u merged, %u held; %u guest IRQs, %u blocks played, %u glitch bytes\n",
         (int)st.sb_clock_model_ppm, (int)st.sb_clock_steer_ppm, st.sb_clock_steer_updates, (int)st.sb_irq_fresh_min,
         (int)st.sb_irq_fresh_max, (int)st.sb_irq_err_min, (int)st.sb_irq_err_max, st.sb_irq_late, st.sb_irq_merged,
         st.sb_irq_merge_held, irqs, blocks, gl);
  CHECK(st.sb_irq_merged == 0, "steer, mostly late: no block end counted as merged (%u)", st.sb_irq_merged);
  CHECK(st.sb_irq_fresh_min >= -32 && st.sb_irq_fresh_max <= 32, "steer, mostly late: fresh error within 32 bytes (%+d..%+d)",
        (int)st.sb_irq_fresh_min, (int)st.sb_irq_fresh_max);
  CHECK(st.sb_clock_steer_updates > 10 && st.sb_clock_model_ppm + st.sb_clock_steer_ppm < -1600 &&
        st.sb_clock_model_ppm + st.sb_clock_steer_ppm > -2200,
        "steer, mostly late: model + steering finds the card's -1900 ppm (%+d %+d)", (int)st.sb_clock_model_ppm, (int)st.sb_clock_steer_ppm);
  CHECK(irqs + 2 >= blocks && irqs <= blocks + 2 && st.sb_irq_timed == 0, "steer, mostly late: one guest IRQ per card block (%u for %u, %u timed)",
        irqs, blocks, st.sb_irq_timed);
  CHECK(gl == 0, "steer, mostly late: stream exact (%u bytes off)", gl);

  steer_run(1, 1, &st, &gl, &irqs, &blocks);
  printf("  steer on, every ack late: model %+d ppm, steering %+d ppm (%u updates), all %+d..%+d, %u late, %u merged, %u held; "
         "%u guest IRQs, %u blocks played, %u glitch bytes\n",
         (int)st.sb_clock_model_ppm, (int)st.sb_clock_steer_ppm, st.sb_clock_steer_updates, (int)st.sb_irq_err_min,
         (int)st.sb_irq_err_max, st.sb_irq_late, st.sb_irq_merged, st.sb_irq_merge_held, irqs, blocks, gl);
  CHECK(st.sb_irq_merged == 0, "steer, all late: no block end counted as merged (%u)", st.sb_irq_merged);
  CHECK(irqs + 2 >= blocks && irqs <= blocks + 2, "steer, all late: one guest IRQ per card block (%u for %u)", irqs, blocks);
  CHECK(gl == 0, "steer, all late: stream exact (%u bytes off)", gl);

  steer_run(0, 1, &st, &gl, &irqs, &blocks);
  printf("  steer OFF (the old code), every ack late: all %+d..%+d, %u late, %u merged; %u guest IRQs, %u blocks played, %u glitch bytes\n",
         (int)st.sb_irq_err_min, (int)st.sb_irq_err_max, st.sb_irq_late, st.sb_irq_merged, irqs, blocks, gl);
  CHECK(st.sb_irq_merged > 0, "steer off, all late: the old code counts phantom merged block ends (%u): what the steering prevents",
        st.sb_irq_merged);
}

/* sb mixer 0e restore (2026-12-14): a game sets SB Pro stereo (0Eh = 22),
   plays 48h + 1Ch, exits by DAh; at the bridge's exit, after the finish,
   0Eh goes back to 20 (mono), each write followed by a read; a game that
   leaves 0Eh mono gets nothing written. */
static void mix0e_run(uint8_t v0e, unsigned *restored, unsigned *seq_ok) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  ai_guest g;
  isa8888_stats st;
  uint32_t i, k, n0;
  make_ring = 1; make_0e = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0; make_0e = 0;
  CHECK(br != NULL, "create");
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 4096; g.blk = 512; g.gen = tone; g.filled = g.ring;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone(i);
  program_8237(s, g.phys, g.ring, 1);
  isa8888_io_write(br, 0x224, 0x0E); isa8888_io_write(br, 0x225, v0e);
  dsp(br, 0x40); dsp(br, 0xD2);
  dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x01);
  dsp(br, 0x1C);
  ai_run(s, br, &g, 500);
  dsp(br, 0xDA);
  ai_run(s, br, &g, 60);
  g_rwlog_n = 0; g_rwlog_on = 1;
  settle(s, br);
  n0 = g_rwlog_n;
  isa8888_quiesce(br); /* the exit path destroy runs, with the stats still readable */
  isa8888_get_stats(br, &st);
  *restored = st.sb_mix_0e_restored;
  isa8888_destroy(br);
  g_rwlog_on = 0;
  *seq_ok = 0;
  /* the accesses of the exit: W 224=0E, R, W 225=v, R, W 224=82, R (reads carry bit 31) */
  for (k = n0; k + 5 < g_rwlog_n; ++k) {
    if (g_rwlog[k] == (((uint32_t)(ALIAS + 0x224) << 8) | 0x0Eu) && (g_rwlog[k + 1] & 0x80000000u) &&
        g_rwlog[k + 2] == (((uint32_t)(ALIAS + 0x225) << 8) | (uint8_t)(v0e & ~2u)) && (g_rwlog[k + 3] & 0x80000000u) &&
        g_rwlog[k + 4] == (((uint32_t)(ALIAS + 0x224) << 8) | 0x82u) && (g_rwlog[k + 5] & 0x80000000u))
      *seq_ok = 1;
  }
  settle(s, NULL);
  r6_police(s);
  CHECK(s->v_strand == 0 && !s->armed && violations(s) == 0, "0Eh %02X: exit clean (strand %u, %s, %u violations)",
        v0e, s->v_strand, s->armed ? "armed" : "finished", violations(s));
  free(s->played);
  free(s);
}

static void test_sb_mixer_0e_restore(void) {
  unsigned r1, q1, r2, q2;
  printf("SB mixer 0Eh restore at exit: stereo left on by the game goes back to mono after the finish\n");
  mix0e_run(0x22, &r1, &q1);
  mix0e_run(0x20, &r2, &q2);
  CHECK(r1 == 1 && r2 == 0, "restores counted: stereo game %u (want 1), mono game %u (want 0)", r1, r2);
  printf("  stereo game: 0E/20/82 written at exit, each followed by a read: %s; mono game: %s\n", q1 ? "yes" : "NO", q2 ? "written (wrong)" : "nothing written");
  CHECK(q1 == 1, "stereo game (0Eh = 22): the exit writes 0Eh = 20, then index 82h, each followed by a read");
  CHECK(q2 == 0, "mono game (0Eh = 20): nothing written at exit");
}

/* SB16 on the session ring (2026-12-14, the PicoGUS v4.1.1 model in the sim):
   41h 22050, then C6h (8-bit) or B6h (16-bit) auto-init, mono or stereo,
   over a looping 8192-byte guest buffer on the 8-bit channel 1 (BLASTER
   H1); the guest acknowledges with 2xEh (8-bit) or 2xFh (16-bit); exit by
   DAh / D9h.  Checks: one guest IRQ per block, all from the card (82h bit 0 /
   bit 1), no back-to-back writes, the card's stream is the guest's data, a
   clean exit. */
static uint8_t tone16(uint32_t i) { return (uint8_t)(0x20 + ((i * 13u) % 0xB0u)); }
static void sb16_run(int w16, int st) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  ai_guest g;
  isa8888_stats st_;
  uint32_t i, sr = 22050, bpf = (w16 ? 2u : 1u) * (st ? 2u : 1u), brate = sr * bpf, blk = 2048, len, o, best = 0, best_o = 0;
  unsigned want;
  uint8_t cmd = w16 ? 0xB6 : 0xC6, mode = (uint8_t)((w16 ? 0x10 : 0x00) | (st ? 0x20 : 0x00));
  printf("SB16 session ring: 41h %u Hz, %02Xh mode %02Xh (%s %s, %u bytes/s), 2048-byte blocks over an 8192-byte looping buffer, %s exit\n",
         (unsigned)sr, cmd, mode, w16 ? "16-bit" : "8-bit", st ? "stereo" : "mono", (unsigned)brate, w16 ? "D9h" : "DAh");
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0;
  CHECK(br != NULL, "create");
  s->played_cap = 1 << 21;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 8192; g.blk = blk; g.gen = tone16; g.filled = g.ring;
  g.ackport = w16 ? 0x22F : 0x22E;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone16(i);
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x41); dsp(br, (uint8_t)(sr >> 8)); dsp(br, (uint8_t)(sr & 0xFF));
  len = blk / (w16 ? 2u : 1u) - 1u;
  dsp(br, cmd); dsp(br, mode); dsp(br, (uint8_t)(len & 0xFF)); dsp(br, (uint8_t)(len >> 8));
  ai_run(s, br, &g, 3000);
  dsp(br, w16 ? 0xD9 : 0xDA);
  ai_run(s, br, &g, 200);
  isa8888_get_stats(br, &st_);
  want = (unsigned)((uint64_t)3000 * brate / 1000u / blk);
  printf("  %u guest IRQs (about %u expected), %u from the card, %u timed; 2xFh reads at the card %u; 16-bit starts %u; clock model %+d ppm\n",
         g.irqs, want, st_.sb_irq_card, st_.sb_irq_timed, s->s_ack16, st_.sb16_w16_starts, st_.sb_clock_model_ppm);
  CHECK(g.irqs + 2u >= want && g.irqs <= want + 2u, "one guest IRQ per block (%u, about %u)", g.irqs, want);
  CHECK(st_.sb_irq_timed == 0, "every block end from the card's IRQ (82h bit %u): %u timed", w16 ? 1u : 0u, st_.sb_irq_timed);
  CHECK(w16 ? (st_.sb16_w16_starts == 1 && s->s_ack16 > 0) : (st_.sb16_w16_starts == 0 && s->s_ack16 == 0),
        "%s (16-bit starts %u, 2xFh reads %u)", w16 ? "a 16-bit transfer, acknowledged at 2xFh" : "an 8-bit transfer, nothing at 2xFh", st_.sb16_w16_starts, s->s_ack16);
  CHECK(st_.sb_ww_dma == 0, "back-to-back card writes during the transfer: %u", st_.sb_ww_dma);
  /* the card's stream against the guest's data: the best alignment over 2000 bytes from 1 s in */
  if (s->played_n > (uint32_t)brate + 2000u) {
    for (o = 0; o < g.ring; ++o) {
      uint32_t ok = 0, k;
      for (k = 0; k < 2000u; ++k)
        ok += s->played[brate + k] == tone16(brate + k - o);
      if (ok > best) { best = ok; best_o = o; }
    }
  }
  printf("  card stream vs guest data: %u of 2000 bytes match at offset %u\n", (unsigned)best, (unsigned)best_o);
  CHECK(best >= 1990u, "the card plays the guest's bytes (%u of 2000)", (unsigned)best);
  settle(s, br);
  isa8888_destroy(br);
  settle(s, NULL);
  r6_police(s);
  CHECK(s->v_strand == 0 && !s->armed && violations(s) == 0, "exit clean (strand %u, %s, %u violations)",
        s->v_strand, s->armed ? "armed" : "finished", violations(s));
  free(s->played);
  free(s);
}

static void test_sb16(void) {
  sb16_run(0, 0);
  sb16_run(1, 0);
  sb16_run(0, 1);
  sb16_run(1, 1);
}

static void test_sb_ring_single(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  const uint32_t n = 3000, nb = 14, phys = 0x52000;
  uint32_t i, blk, ms;
  printf("SB session ring: single-cycle blocks across the wrap\n");
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0;
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  for (i = 0; i < nb * n; ++i)
    s->ram[phys + i] = tone(i);
  dsp(br, 0x40); dsp(br, 256 - 45);
  for (blk = 0; blk < nb; ++blk) {
    unsigned irqs = s->irq_raised;
    program_8237(s, phys + blk * n, n, 0);
    dsp(br, 0x14); dsp(br, (uint8_t)((n - 1) & 0xFF)); dsp(br, (uint8_t)((n - 1) >> 8));
    for (ms = 0; ms < 400 && s->irq_raised == irqs; ++ms) {
      sim_step(s, 1000);
      isa8888_tick(br);
      if (s->irq_raised == irqs)
        CHECK(!s->dma.tc, "no TC shown to the guest before the IRQ");
    }
    CHECK(s->irq_raised == irqs + 1 && ms >= 134 && ms <= 138, "block %u: IRQ after %u ms", (unsigned)blk, (unsigned)ms);
    CHECK(s->dma.tc && s->dma.masked, "8237 shadow at TC");
    (void)isa8888_io_read(br, 0x22E);
    sim_step(s, 300); /* the game's handler takes a moment */
  }
  CHECK(s->played_n == nb * n, "card played %u of %u bytes", (unsigned)s->played_n, (unsigned)(nb * n));
  CHECK(stream_glitches(s, 0, s->played_n, 0, tone) == 0, "stream exact across %u blocks and the wrap", (unsigned)nb);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_irq_card == nb && st.sb_irq_timed == 0, "IRQs from the card (%u card, %u timed)", st.sb_irq_card, st.sb_irq_timed);
  CHECK(s->arms == 1 && s->finishes == 0, "one arm, no finish in %u blocks", (unsigned)nb);
  /* exit with a block still playing: DSP reset on the live channel */
  program_8237(s, phys, n, 0);
  dsp(br, 0x14); dsp(br, (uint8_t)((n - 1) & 0xFF)); dsp(br, (uint8_t)((n - 1) >> 8));
  for (ms = 0; ms < 40; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  isa8888_destroy(br);
  CHECK(s->s_resets_live == 1, "exit mid-block: DSP reset on the live channel, then the finish");
  settle(s, NULL);
  ses_invariant(s, "single-cycle session", 0);
  free(s->played);
  free(s);
}

/* Reset mid-play (vi), a game with no 40h (v), a mixer that does not answer,
   exit while paused, and the police itself. */
static void test_sb_ring_events(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  ai_guest g;
  uint32_t i, p0, p1, ms;
  printf("SB session ring: reset mid-play, late arm, no mixer, exit paused, police\n");

  /* reset mid-play, then a new transfer on the same ring */
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 8192; g.blk = 4096; g.gen = tone; g.filled = g.ring;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone(i);
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x40); dsp(br, 256 - 90);
  dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x0F);
  dsp(br, 0x1C);
  ai_run(s, br, &g, 1700);
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  CHECK(s->s_resets_live == 1 && s->armed && s->finishes == 0, "reset: reached the card on the live ring, ring stays armed");
  settle(s, br);
  CHECK(s->v_strand == 0, "reset: the request it left was served by the live channel");
  p0 = s->played_n;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone2(i);
  g.gen = tone2; g.filled = g.ring; g.half = 0;
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x40); dsp(br, 256 - 90);
  dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x0F);
  dsp(br, 0x1C);
  ai_run(s, br, &g, 2000);
  p1 = stream_glitches(s, p0 + T_LAG(11111, 4096), s->played_n, 0, tone2);
  CHECK(s->played_n > p0 + 20000 && p1 <= 2, "after the reset: new stream on the same ring (%u bytes off)", p1);
  /* exit while paused: the card is idle, a read, then the finish */
  dsp(br, 0xD0);
  ai_run(s, br, &g, 20);
  dsp(br, 0xD3); /* the guest's last access a write */
  isa8888_destroy(br);
  CHECK(s->s_resets_live == 1, "exit paused: no DSP reset needed");
  settle(s, NULL);
  ses_invariant(s, "reset mid-play, exit paused", 0);
  free(s->played);

  /* (v) no 40h: late arm at the start command, counted */
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  s->s_rate = 11025; /* the card's default rate */
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  for (i = 0; i < 2000; ++i)
    s->ram[0x52000 + i] = tone(i);
  program_8237(s, 0x52000, 2000, 0);
  dsp(br, 0x14); dsp(br, (uint8_t)(1999 & 0xFF));
  CHECK(s->arms == 0, "nothing armed before the start command is complete");
  dsp(br, (uint8_t)(1999 >> 8));
  CHECK(s->arms == 1 && s->ring_arms == 1 && s->arm_s_in, "late arm before the command's last byte reached the card");
  for (ms = 0; ms < 400 && s->irq_raised == 0; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  (void)isa8888_io_read(br, 0x22E);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_late_arms == 1 && s->irq_raised == 1 && ms >= 180 && ms <= 184 && s->played_n == 2000 &&
        stream_glitches(s, 0, 2000, 0, tone) == 0, "late arm: counted (%u), block played at 11025 Hz in %u ms", st.sb_late_arms, ms);
  isa8888_destroy(br);
  settle(s, NULL);
  ses_invariant(s, "late arm", 1);
  free(s->played);

  /* mixer 82h does not answer: IRQs from time */
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  s->mix_dead = 1;
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  memset(&g, 0, sizeof(g));
  g.phys = 0x6A000; g.ring = 4096; g.blk = 2048; g.gen = tone; g.filled = g.ring;
  for (i = 0; i < g.ring; ++i)
    s->ram[g.phys + i] = tone(i);
  program_8237(s, g.phys, g.ring, 1);
  dsp(br, 0x40); dsp(br, 256 - 45);
  dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x07);
  dsp(br, 0x1C);
  ai_run(s, br, &g, 3000);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_irq_card == 0 && st.sb_irq_timed + 1 >= g.irqs && g.irqs >= 31 && g.irqs <= 33,
        "no mixer: %u IRQs from time (%u card)", st.sb_irq_timed, st.sb_irq_card);
  p1 = stream_glitches(s, 0, s->played_n, 0, tone);
  printf("  no mixer, 3 s at -932 ppm: %u bytes off\n", p1);
  isa8888_destroy(br);
  settle(s, NULL);
  ses_invariant(s, "time-only IRQs", 0);
  free(s->played);
  make_ring = 0;

  /* the police catches the segments path (DDMA calls after DSP writes) */
  br = sb_play(s, 0, 0x6A000, 8192, 1, 4000);
  CHECK(s->ddma_after_dsp > 2, "police: segments make %u DDMA calls after DSP writes", s->ddma_after_dsp);
  dsp(br, 0xDA);
  sb_done(s, br, "segments for the police");
  free(s);
}

/* SB: a port access of 20 ms or more stops the bridge: channel finished
   first, then no more card access. */
static void test_sb_slow_stop(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  uint32_t i, ports_before;
  printf("SB slow access stop\n");
  for (i = 0; i < 4096; ++i)
    s->ram[0x6A000 + i] = tone(i);
  program_8237(s, 0x6A000, 4096, 1);
  dsp(br, 0x40); dsp(br, 256 - 45);
  dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x07);
  dsp(br, 0x1C);
  CHECK(s->armed, "armed");
  s->io_stall_us = 19000;
  (void)isa8888_io_read(br, 0x22E);
  CHECK(!isa8888_is_dead(br) && s->armed, "19 ms is not a stop");
  s->io_stall_us = 25000;
  (void)isa8888_io_read(br, 0x22E);
  CHECK(isa8888_is_dead(br) && s->armed && s->finishes == 0 && s->log_errors == 1 && s->stopped,
        "25 ms stops: dead, one error, backend stopped, NO finish (channel left as it is)");
  CHECK(s->log_trace > 10, "the trace of the last accesses is in the log (%u lines)", s->log_trace);
  ports_before = s->io_total;
  CHECK(isa8888_io_read(br, 0x22A) == 0xFF, "guest reads FFh afterwards");
  isa8888_io_write(br, 0x226, 1);
  isa8888_tick(br);
  isa8888_quiesce(br);
  isa8888_destroy(br);
  CHECK(s->arms == 1 && s->finishes == 0 && s->io_total == ports_before && s->v_after_stop == 0,
        "nothing reaches the card or the driver after the slow access, exit included (%u)", s->v_after_stop);
  free(s);
}

/* Rule 5 (2026-12-12 16:28 freeze): every way playback ends must leave the
   card with no DMA request pending under a masked channel.  The sim card
   keeps its request after D0h / reset until one more byte is served, like
   PicoGUS v4.1.1. */
static isa8888_bridge *sb_play(sim *s, int ring, uint32_t phys, uint32_t len, int autoinit,
                               uint32_t ms) {
  isa8888_bridge *br;
  uint32_t i, k;
  make_ring = ring;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  make_ring = 0;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  for (i = 0; i < len; ++i)
    s->ram[phys + i] = tone(i);
  program_8237(s, phys, len, autoinit);
  dsp(br, 0x40); dsp(br, 256 - 90); /* 11111 Hz */
  if (autoinit) {
    dsp(br, 0x48); dsp(br, (uint8_t)((len / 2 - 1) & 0xFF)); dsp(br, (uint8_t)((len / 2 - 1) >> 8));
    dsp(br, 0x1C);
  } else {
    dsp(br, 0x14); dsp(br, (uint8_t)((len - 1) & 0xFF)); dsp(br, (uint8_t)((len - 1) >> 8));
  }
  for (k = 0; k < ms; ++k) {
    unsigned before = s->irq_raised;
    sim_step(s, 1000);
    isa8888_tick(br);
    if (s->irq_raised != before)
      (void)isa8888_io_read(br, 0x22E);
  }
  return br;
}

static void sb_done(sim *s, isa8888_bridge *br, const char *what) {
  if (br) {
    settle(s, br);
    isa8888_destroy(br);
  }
  settle(s, NULL);
  r6_police(s); /* the next process's first config read (16:28) */
  CHECK(s->v_strand == 0 && !s->armed, "%s: card DREQ left pending under no live channel (%u), channel %s",
        what, s->v_strand, s->armed ? "left armed" : "finished");
  CHECK(violations(s) == 0, "%s: rule violations: io_after_tc=%u overrun=%u early=%u strand=%u wedge=%u",
        what, s->v_io_after_tc, s->v_overrun, s->v_early_finish, s->v_strand, s->v_wedge);
  free(s->played);
}

static void test_sb_stop_paths(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  uint32_t ms, before;
  printf("SB stop paths (rule 5: no DREQ left under a masked channel)\n");

  /* 1. guest resets the DSP mid-ring */
  br = sb_play(s, 1, 0x6A000, 8192, 1, 500);
  CHECK(s->ring_mode && s->s_playing, "ring playing");
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  CHECK(s->s_resets_live == 1 && s->armed, "reset on the live session ring, which stays armed");
  sb_done(s, br, "reset mid-ring");

  /* 2. guest masks, then resets (a common exit order) */
  br = sb_play(s, 1, 0x6A000, 8192, 1, 500);
  s->dma.masked = 1;
  isa8888_dma_mask_event(br, 1, 1);
  for (ms = 0; ms < 300; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  CHECK(s->armed && s->v_strand == 0, "masked: channel live on silence");
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  CHECK(s->s_resets_live == 1 && s->armed, "reset while masked reached the live ring");
  sb_done(s, br, "mask then reset");

  /* 3. segments: D0h for 2 s (longer than any segment slack), D4h, DAh */
  br = sb_play(s, 0, 0x6A000, 8192, 1, 400);
  CHECK(!s->ring_mode && s->armed, "segments playing");
  dsp(br, 0xD0);
  for (ms = 0; ms < 2000; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  CHECK(s->v_strand == 0, "pause: no DREQ left pending");
  before = s->played_n;
  dsp(br, 0xD4);
  for (ms = 0; ms < 300; ++ms) { sim_step(s, 1000); isa8888_tick(br); if (s->irq_line) (void)isa8888_io_read(br, 0x22E); }
  CHECK(s->played_n > before + 2000, "continue plays again (%u bytes; stall %llu us, arms %u, pos %u/%u, playing %d)",
        (unsigned)(s->played_n - before), (unsigned long long)s->s_stall_us, s->arms, s->pos, s->count, s->s_playing);
  dsp(br, 0xDA);
  for (ms = 0; ms < 1000 && s->armed; ++ms) { sim_step(s, 1000); isa8888_tick(br); if (s->irq_line) (void)isa8888_io_read(br, 0x22E); }
  CHECK(!s->armed && !s->s_playing, "DAh: card stopped, then finished");
  sb_done(s, br, "segments pause/continue/DAh");

  /* 4. segments: guest masks for 3 s (silence segments re-armed), unmasks */
  br = sb_play(s, 0, 0x6A000, 8192, 1, 400);
  s->dma.masked = 1;
  isa8888_dma_mask_event(br, 1, 1);
  for (ms = 0; ms < 3000; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  CHECK(s->armed && s->v_strand == 0 && s->s_stall_us == 0, "masked 3 s: card fed silence, never starved");
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  before = s->played_n;
  for (ms = 0; ms < 200; ++ms) { sim_step(s, 1000); isa8888_tick(br); if (s->irq_line) (void)isa8888_io_read(br, 0x22E); }
  CHECK(s->played_n > before && s->played[s->played_n - 1] != 0x80, "unmask: guest data again");
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  sb_done(s, br, "segments mask/unmask");

  /* 5. single cycle with the guest's channel still masked at the command */
  make_ring = 0;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  program_8237(s, 0x52000, 2000, 0);
  s->dma.masked = 1;
  dsp(br, 0x40); dsp(br, 256 - 90);
  dsp(br, 0x14); dsp(br, (uint8_t)((2000 - 1) & 0xFF)); dsp(br, (uint8_t)((2000 - 1) >> 8));
  CHECK(s->armed, "command under a masked guest channel: channel live on silence");
  sim_step(s, 1000);
  s->dma.masked = 0;
  isa8888_dma_mask_event(br, 1, 0);
  for (ms = 0; ms < 400 && s->irq_raised == 0; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  CHECK(s->irq_raised == 1 && !s->armed, "block IRQ, channel finished after the card stopped");
  sb_done(s, br, "single cycle, unmask late");

  /* 6. emulator exit mid-ring: the bridge resets the card on a live channel */
  br = sb_play(s, 1, 0x6A000, 8192, 1, 500);
  isa8888_destroy(br);
  CHECK(!s->s_playing && !s->armed && s->fin_after_w == 0, "exit: DAh, the card stopped at its block end, then finished");
  sb_done(s, NULL, "exit mid-ring");

  /* 7. slow-access stop mid-ring (2026-12-13, 189 s): no DSP reset, no
     finish, the host ring filled with silence, nothing after it */
  br = sb_play(s, 1, 0x6A000, 8192, 1, 500);
  s->io_stall_us = 25000;
  before = s->io_total;
  (void)isa8888_io_read(br, 0x22E);
  {
    uint32_t k, loud = 0;
    for (k = 0; k < 32768; ++k)
      loud += s->hbuf[k] != 0x80;
    CHECK(isa8888_is_dead(br) && s->armed && s->finishes == 0 && s->s_resets == 0 && loud == 0 && s->stopped,
          "slow stop mid-ring: dead, no reset, no finish, ring silent (%u loud bytes)", loud);
  }
  for (ms = 0; ms < 50; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
  isa8888_destroy(br);
  CHECK(s->io_total == before + 1 && s->v_after_stop == 0 && s->v_overrun == 0,
        "slow stop mid-ring: nothing after the slow access (%u accesses, %u calls after stop)", s->io_total - before, s->v_after_stop);
  free(s->played);

  /* 8. segments: emulator exit mid-segment */
  br = sb_play(s, 0, 0x6A000, 8192, 1, 500);
  isa8888_destroy(br);
  CHECK(s->s_resets_live == 1 && !s->armed, "exit mid-segment: reset on a live channel, finished");
  sb_done(s, NULL, "exit mid-segment");
  free(s);
}

/* sb ring asked for but the backend cannot: the proven segments. */
static void test_sb_ring_fallback(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8788");
  uint32_t i;
  printf("SB ring fallback\n");
  for (i = 0; i < 4096; ++i)
    s->ram[0x6A000 + i] = tone(i);
  program_8237(s, 0x6A000, 4096, 1);
  dsp(br, 0x40); dsp(br, 256 - 45);
  dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x07);
  dsp(br, 0x1C);
  CHECK(s->arms == 1 && s->ring_arms == 0 && s->count != 4096, "segments without sb ring (count %u)", (unsigned)s->count);
  isa8888_destroy(br);
  free(s);
}

static void test_refuse_channel(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_config cfg;
  isa8888_backend be;
  isa8888_host host;
  isa8888_bridge *br;
  printf("channel safety\n");
  memset(s, 0, sizeof(*s));
  s->card = ISA8888_CARD_GUS;
  isa8888_config_defaults(&cfg, ISA8888_CARD_GUS);
  cfg.dma = 0; /* the 2026-12-01 freeze */
  isa8888_config_parse_ports(&cfg, "240-24f,340-347", ALIAS);
  memset(&be, 0, sizeof(be));
  be.ctx = s; be.port_read = b_port_read; be.port_write = b_port_write;
  be.dma_buf_size = b_dma_buf_size; be.dma_write = b_dma_write;
  be.ddma_arm_start = b_arm; be.ddma_finish = b_finish;
  be.now_us = b_now; be.sleep_ms = b_sleep;
  memset(&host, 0, sizeof(host));
  host.ctx = s; host.raise_irq = h_raise; host.lower_irq = h_lower;
  host.dma_get = h_dma_get; host.dma_set = h_dma_set; host.mem_read = h_mem_read;
  host.log = h_log;
  br = isa8888_create(&cfg, &be, &host);
  CHECK(br != NULL && s->log_errors == 1, "channel 0 is refused with an error");
  program_8237(s, 0x30000, 4096, 0);
  gus_kick(br, 0x01);
  CHECK(s->arms == 0, "channel 0 is never armed");
  isa8888_destroy(br);
  free(s);
}

/* Rule 6: every DDMA call and the bridge letting go of the card come after a
   card read; a slow guard read stops all DDMA calls (no finish either). */
static void test_sb_rule6(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  uint32_t fin, arms;
  printf("SB rule 6 (a card read between a card write and any DDMA call)\n");

  br = sb_play(s, 0, 0x6A000, 8192, 1, 400);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_guard_reads > 0 && s->v_wedge == 0, "segments: %u guard reads, %u wedges", st.sb_guard_reads, s->v_wedge);
  CHECK(st.sb_guard_wait_us >= 10000ull * st.sb_guard_reads, "segments: 10 ms off the bus after each guard read (%llu us for %u)",
        (unsigned long long)st.sb_guard_wait_us, st.sb_guard_reads);
  dsp(br, 0xDA);
  sb_done(s, br, "rule 6 segments");

  br = sb_play(s, 1, 0x6A000, 8192, 1, 400);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_guard_reads > 0 && s->v_wedge == 0, "ring: %u guard reads, %u wedges", st.sb_guard_reads, s->v_wedge);
  dsp(br, 0xD3); /* the guest's last access is a write: quiesce must read first */
  sb_done(s, br, "rule 6 last guest write D3h");

  br = sb_play(s, 0, 0x52000, 2000, 0, 50);
  sb_done(s, br, "rule 6 single cycle");

  /* rule 2 before rule 6 (segments): the guest's reset ends the run; the
     finish comes with no guard read in front of it */
  br = sb_play(s, 0, 0x6A000, 8192, 1, 300);
  isa8888_get_stats(br, &st);
  fin = s->finishes; arms = st.sb_guard_reads;
  isa8888_io_write(br, 0x226, 1);
  isa8888_io_write(br, 0x226, 0);
  isa8888_get_stats(br, &st);
  CHECK(s->finishes > fin && st.sb_guard_reads == arms && s->v_io_after_tc == 0,
        "reset: finish with no guard read before it (finishes %u -> %u, guard reads %u -> %u)",
        fin, s->finishes, arms, st.sb_guard_reads);
  /* a slow guard read (the IT8888 already retrying): no DDMA call after it */
  dsp(br, 0xD3); /* last guest access a write; letting go needs a guard read */
  fin = s->finishes; arms = s->arms;
  s->r6_stall_us = 25000;
  isa8888_tick(br);
  isa8888_destroy(br);
  CHECK(s->arms == arms && s->finishes == fin && s->v_wedge == 0, "slow guard read at exit: no arm or finish after it (wedges %u)", s->v_wedge);
  free(s->played);
  free(s);
}

/* GUS rule 6 (2026-12-14, gus read after write): the 23:42 card run had one
   driver "no read" per DDMA upload (a write to 3x3, then DDMA_ARM).  With the
   setting on, every arm follows a read of base+6 and the exit ends on a read
   after the GF1 reset; off, the old behaviour stays. */
static void test_gus_rule6(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  unsigned on, k, arms;
  printf("GUS rule 6 read after write (default off)\n");
  for (on = 0; on < 2; ++on) {
    make_gus_r6 = (int)on;
    br = make(s, ISA8888_CARD_GUS, "240-24f,340-347");
    for (k = 0; k < 4; ++k) {
      program_8237(s, 0x3C000, 512, 0);
      gus_kick(br, 0x01);
      isa8888_io_write(br, 0x343, 0x41);
      (void)isa8888_io_read(br, 0x345); /* the guest's own TC check */
      isa8888_io_write(br, 0x343, 0x0E); /* a write, so the next arm follows one */
      isa8888_io_write(br, 0x344, 0x00);
    }
    arms = s->arms;
    isa8888_get_stats(br, &st);
    isa8888_destroy(br);
    if (on) {
      CHECK(arms == 4 && s->g_noread == 0, "on: 4 arms, %u right after a card write (must be 0)", s->g_noread);
      CHECK(st.gus_guard_reads >= 4, "on: %u reads of base+6 before the arms", st.gus_guard_reads);
      CHECK(!s->r6_lastw, "on: the exit ends on a read after the GF1 reset");
      CHECK(s->v_wedge == 0 && st.sb_guard_reads == 0, "on: SB counters untouched");
    } else {
      CHECK(arms == 4 && s->g_noread == 4, "off: 4 arms, %u right after a card write (as on the card, 23:42)", s->g_noread);
      CHECK(st.gus_guard_reads == 0, "off: no extra reads");
      CHECK(s->r6_lastw, "off: the exit still ends on the GF1 reset write (unchanged)");
    }
  }
  make_gus_r6 = 0;
  free(s);
}

/* AdLib in SB mode (2026-12-13): guest 388h-38Bh to the card's OPL alias at
   base+0..3 (real 8220-8223).  389h/38Bh reads are answered by the bridge:
   on the PicoGUS, base+1/+3 reads go to the DSP. */
static void test_sb_opl(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st, st0;
  uint8_t v;
  printf("SB mode AdLib ports (388-38b:8220), read after write off\n");
  make_raw = 0;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  make_raw = -1;
  CHECK(br != NULL, "create");
  g_oplog_n = 0; g_oplog_on = 1;
  isa8888_io_write(br, 0x388, 0x04);
  CHECK(g_oplog_n == 0, "388h select is held back until a data write needs it (%u card writes)", g_oplog_n);
  isa8888_io_write(br, 0x389, 0x60);
  CHECK(g_oplog_n == 2 && g_oplog[0] == 0x822004u && g_oplog[1] == 0x822160u,
        "389h data: select 8220 = 04, then 8221 = 60 (%u writes, %06X %06X)", g_oplog_n, g_oplog[0], g_oplog[1]);
  isa8888_io_write(br, 0x38A, 0x05);
  isa8888_io_write(br, 0x38B, 0x00);
  CHECK(g_oplog_n == 4 && g_oplog[2] == 0x822205u && g_oplog[3] == 0x822300u, "bank 2: 8222 = 05, 8223 = 00");
  /* redundant writes: same value again, select already on the card */
  isa8888_io_write(br, 0x388, 0xB0); isa8888_io_write(br, 0x389, 0x31); /* key on: sent */
  isa8888_io_write(br, 0x388, 0xB0); isa8888_io_write(br, 0x389, 0x31); /* same value: nothing */
  CHECK(g_oplog_n == 6, "a repeated value is not sent (%u writes)", g_oplog_n);
  isa8888_io_write(br, 0x388, 0xB0); isa8888_io_write(br, 0x389, 0x11); /* key off: data only */
  CHECK(g_oplog_n == 7 && g_oplog[6] == 0x822111u, "same register again: data only, no select (%u writes)", g_oplog_n);
  isa8888_io_write(br, 0x388, 0x04); isa8888_io_write(br, 0x389, 0x60); /* timer register: always sent */
  CHECK(g_oplog_n == 9, "timer register 4 is always sent (%u writes)", g_oplog_n);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_opl_data_skipped == 1 && st.sb_opl_sel_skipped == 2 && st.sb_opl_card_writes == 9,
        "counts: %u data skipped, %u selects skipped, %u card writes", st.sb_opl_data_skipped, st.sb_opl_sel_skipped, st.sb_opl_card_writes);
  g_oplog_on = 0;
  /* the first status read goes to the card; after it, with timers off, the
     bridge answers the learned value (the fake card answers 00h, as the
     owner's card did) */
  isa8888_get_stats(br, &st0);
  (void)isa8888_io_read(br, 0x388);
  isa8888_get_stats(br, &st);
  CHECK(st.port_reads == st0.port_reads + 1, "first 388h read goes to the card");
  st0 = st;
  v = isa8888_io_read(br, 0x388);
  isa8888_get_stats(br, &st);
  CHECK(v == 0x00 && st.port_reads == st0.port_reads, "388h status with timers off: the learned %02X from the bridge, no card read", v);
  isa8888_io_write(br, 0x388, 0x04);
  isa8888_io_write(br, 0x389, 0x21); /* start timer 1 */
  isa8888_get_stats(br, &st0);
  (void)isa8888_io_read(br, 0x388);
  CHECK(s->last_port == 0x8220, "388h read with timer 1 running is a card read of 8220h");
  v = isa8888_io_read(br, 0x389);
  v &= isa8888_io_read(br, 0x38B);
  isa8888_get_stats(br, &st);
  CHECK(v == 0xFF && st.port_reads == st0.port_reads + 1, "389h/38Bh reads answered FFh with no card access (card reads %u -> %u)",
        st0.port_reads, st.port_reads);
  isa8888_io_write(br, 0x388, 0x04);
  isa8888_io_write(br, 0x389, 0x80); /* timers off, flags reset */
  isa8888_get_stats(br, &st0);
  v = isa8888_io_read(br, 0x388);
  isa8888_get_stats(br, &st);
  CHECK(v == 0x00 && st.port_reads == st0.port_reads, "after reg 4 = 80h: local again");
  CHECK(st.sb_opl_writes == 16 && st.sb_opl_reads == 2 && st.sb_opl_status_local == 2 && st.sb_opl_reads_local == 2 && st.sb_opl_writes_dma == 0,
        "counts: %u writes, %u card reads, %u local status, %u local 389/38B, %u during a transfer", st.sb_opl_writes, st.sb_opl_reads,
        st.sb_opl_status_local, st.sb_opl_reads_local, st.sb_opl_writes_dma);
  CHECK(s->mix_idx_w == 0, "no mixer index write");
  isa8888_destroy(br);
  free(s);

  /* OPL writes while the ring plays: counted, not touching the session */
  s = (sim *)malloc(sizeof(sim));
  make_raw = 0;
  br = sb_play(s, 1, 0x6A000, 8192, 1, 200);
  make_raw = -1;
  {
    int i;
    for (i = 0; i < 50; ++i) { isa8888_io_write(br, 0x388, 0xB0); isa8888_io_write(br, 0x389, (uint8_t)i); (void)isa8888_io_read(br, 0x388); }
  }
  isa8888_get_stats(br, &st);
  CHECK(st.sb_opl_writes == 100 && st.sb_opl_writes_dma == 100 && st.sb_opl_card_writes == 51, "during the ring: %u OPL writes, %u while in a transfer", st.sb_opl_writes, st.sb_opl_writes_dma);
  CHECK(st.sb_bridge_writes_dma == 0, "no bridge write during DMA (%u)", st.sb_bridge_writes_dma);
  dsp(br, 0xDA);
  sb_done(s, br, "OPL during the ring");
}

/* read after write (the default, 2026-12-13): every OPL write as select,
   read 8220, data, read 8220 - the sb-step-test opl=2000 oplread=2 pattern -
   and every other card write during a transfer followed by a read of 8220. */
static int rw_is(unsigned i, uint32_t want) { return i < g_rwlog_n && g_rwlog[i] == want; }
/* 2026-12-13: Doom left a note keyed on when DOSBox-X closed; music far
   below the effects.  Exit key-off and the start mixer writes. */
static void test_sb_opl_exit_and_mixer(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  unsigned i, ww = 0, seen_b0 = 0, seen_b3 = 0, seen_bd = 0, other = 0;
  printf("SB OPL key off at exit, mixer at start\n");
  make_mixfm = 0xFFu + 1u; make_mixvoice = 0xAAu + 1u;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  make_mixfm = make_mixvoice = 0;
  CHECK(br != NULL, "create");
  g_rwlog_n = 0; g_rwlog_on = 1;
  (void)isa8888_io_read(br, 0x22E);
  CHECK(g_rwlog_n == 9 && rw_is(0, 0x822426u) && rw_is(1, 0x80822000u) && rw_is(2, 0x8225FFu) && rw_is(3, 0x80822000u) &&
        rw_is(4, 0x822404u) && rw_is(5, 0x80822000u) && rw_is(6, 0x8225AAu) && rw_is(7, 0x80822000u),
        "first SB access: mixer 26h = FF and 04h = AA, each write followed by a read, then the game's read (%u accesses)", g_rwlog_n);
  (void)isa8888_io_read(br, 0x22E);
  CHECK(g_rwlog_n == 10, "mixer written once only (%u)", g_rwlog_n);
  isa8888_io_write(br, 0x388, 0xA0); isa8888_io_write(br, 0x389, 0x41);
  isa8888_io_write(br, 0x388, 0xB0); isa8888_io_write(br, 0x389, 0x32);   /* key on ch 0 */
  isa8888_io_write(br, 0x388, 0xB3); isa8888_io_write(br, 0x389, 0x2E);   /* key on ch 3 */
  isa8888_io_write(br, 0x388, 0xB5); isa8888_io_write(br, 0x389, 0x0E);   /* ch 5 written, key off */
  isa8888_io_write(br, 0x388, 0xBD); isa8888_io_write(br, 0x389, 0x30);   /* rhythm on, bass drum key */
  g_rwlog_n = 0;
  isa8888_destroy(br);
  for (i = 0; i < g_rwlog_n; ++i) {
    uint32_t a = g_rwlog[i];
    if (a == 0x822112u) seen_b0++;
    else if (a == 0x82210Eu) seen_b3++;
    else if (a == 0x822120u) seen_bd++;
    else if (!(a & 0x80000000u) && a != 0x8220B0u && a != 0x8220B3u && a != 0x8220BDu) other++;
    if (i && !(a & 0x80000000u) && !(g_rwlog[i - 1] & 0x80000000u)) ww++;
  }
  CHECK(seen_b0 == 1 && seen_b3 == 1 && seen_bd == 1 && other == 0,
        "exit: key off B0 = 12, B3 = 0E, BD = 20 and nothing else (%u %u %u, %u other writes)", seen_b0, seen_b3, seen_bd, other);
  CHECK(ww == 0 && g_rwlog_n == 12 && (g_rwlog[g_rwlog_n - 1] & 0x80000000u),
        "exit: each write followed by a read, the last access a read (%u accesses: %08X %08X %08X %08X %08X %08X ... last %08X)", g_rwlog_n,
        g_rwlog[0], g_rwlog[1], g_rwlog[2], g_rwlog[3], g_rwlog[4], g_rwlog[5], g_rwlog[g_rwlog_n ? g_rwlog_n - 1 : 0]);
  g_rwlog_on = 0;
  free(s);
}

/* Apogee Sound System on an SB 2.0 (Duke3D, ROTT; from its source as I
   remember it, 2026-12-13): D1h, 40h A5h (11000 Hz asked, 10989 Hz),
   48h with 256-byte blocks, 1Ch over a 4096-byte auto-init buffer; its stop
   is D0h, D3h, then a DSP reset; a sound restart (menu) does it all again,
   once with a different rate. */
static uint8_t tone3(uint32_t i) { return (uint8_t)(((i * 29u) ^ (i >> 5)) + 0x11u); }

static void test_sb_apogee(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  ai_guest g;
  uint32_t i, p0, p1, round;
  printf("SB session ring: Apogee Sound System pattern (D1, 40 A5, 48 FF 00, 1C; stop D0 D3 reset; restart)\n");
  make_ring = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  s->s_ppm = -932;
  g_rwlog_n = 0; g_rwlog_on = 1;
  s->played_cap = 1 << 21;
  s->played = (uint8_t *)malloc(s->played_cap);
  for (round = 0; round < 3; ++round) {
    uint8_t tc = round == 2 ? (uint8_t)(256 - 45) : 0xA5;
    memset(&g, 0, sizeof(g));
    g.phys = 0x6A000; g.ring = 4096; g.blk = 256; g.gen = round & 1 ? tone3 : tone; g.filled = g.ring;
    for (i = 0; i < g.ring; ++i)
      s->ram[g.phys + i] = g.gen(i);
    p0 = s->played_n;
    isa8888_io_write(br, 0x226, 1);
    isa8888_io_write(br, 0x226, 0);
    (void)isa8888_io_read(br, 0x22E);
    (void)isa8888_io_read(br, 0x22A);
    dsp(br, 0xD1);
    program_8237(s, g.phys, g.ring, 1);
    dsp(br, 0x40); dsp(br, tc);
    dsp(br, 0x48); dsp(br, 0xFF); dsp(br, 0x00);
    dsp(br, 0x1C);
    ai_run(s, br, &g, 1500);
    {
      /* The stream may start a little off: at a D0h pause the bridge's
         position trails the card by up to one tick (it sees a card block
         end at the tick after it), so a restart's first bytes go that much
         behind where the card is (8-16 bytes here at 1 ms ticks).  Find
         the offset, then require the stream to follow from there. */
      uint32_t rate = 1000000u / (256u - tc), lim = rate / 500u + 2u, best = 0xFFFFFFFFu;
      int32_t off, best_off = 0;
      for (off = -(int32_t)lim; off <= (int32_t)lim; ++off) {
        uint32_t from = p0 + T_LAG(rate, 4096) + 64u, e0 = (uint32_t)(64 + off), gl;
        gl = stream_glitches(s, from, s->played_n, e0, g.gen);
        if (gl < best) { best = gl; best_off = off; }
      }
      p1 = best;
      CHECK(s->played_n > p0 + 10000 && p1 <= 2 && g.irqs >= 50,
            "round %u (40h %02X): the game's stream plays (%u bytes off after a start offset of %+d bytes, %u IRQs)",
            round, tc, p1, (int)best_off, g.irqs);
      if (round == 0)
        CHECK(best_off == 0, "round 0 (first start): no start offset (%+d)", (int)best_off);
      printf("  round %u (40h %02X, %u Hz): start offset %+d bytes, %u bytes off after it, %u IRQs\n",
             round, tc, rate, (int)best_off, p1, g.irqs);
    }
    /* BLASTER_StopPlayback as I remember it: halt, speaker off, reset */
    dsp(br, 0xD0);
    ai_run(s, br, &g, 5);
    dsp(br, 0xD3);
    isa8888_io_write(br, 0x226, 1);
    isa8888_io_write(br, 0x226, 0);
    (void)isa8888_io_read(br, 0x22E);
    (void)isa8888_io_read(br, 0x22A);
    settle(s, br);
    CHECK(s->armed && s->finishes == 0 && s->v_strand == 0, "round %u stop: ring still armed, no finish, nothing left asking", round);
  }
  {
    /* from the arm on (the first 40h), no two card writes back to back:
       also the guest's D0h, D3h and reset writes between transfers */
    unsigned k, ww = 0, from = 0, n = g_rwlog_n < (1u << 16) ? g_rwlog_n : (1u << 16);
    for (k = 0; k + 1 < n; ++k)
      if (g_rwlog[k] == 0x822C40u) { from = k + 1; break; } /* the arm comes after its time constant byte */
    for (k = from + 1; k < n; ++k)
      if (!(g_rwlog[k] & 0x80000000u) && !(g_rwlog[k - 1] & 0x80000000u)) { ww++; if (ww <= 3) printf("  back to back at %u: %08X then %08X\n", k, g_rwlog[k - 1], g_rwlog[k]); }
    CHECK(from > 0 && ww == 0 && g_rwlog_n < (1u << 16), "no two card writes back to back once the ring is armed (%u in %u accesses)", ww, g_rwlog_n);
    g_rwlog_on = 0;
  }
  isa8888_get_stats(br, &st);
  CHECK(st.sb_ring_arms == 1 && st.sb_ring_ddma_late == 0 && st.sb_ses_starts == 3 && st.sb_rate_changes == 1 &&
        st.sb_ses_resets == 5 && st.sb_dsp_cmd_n[0x1C] == 3 && st.sb_dsp_cmd_n[0x40] == 3 && st.sb_dsp_cmd_n[0xD0] == 3 &&
        st.sb_dsp_cmd_n[0xD1] == 3 && st.sb_dsp_cmd_n[0xD3] == 3 && st.sb_dsp_cmd_n[0x48] == 3 && st.sb_ww_dma == 0,
        "one arm for three starts (%u arms, %u starts, %u time constant changes, %u resets while armed, %u DDMA late, %u back-to-back)",
        st.sb_ring_arms, st.sb_ses_starts, st.sb_rate_changes, st.sb_ses_resets, st.sb_ring_ddma_late, st.sb_ww_dma);
  isa8888_destroy(br);
  settle(s, NULL);
  CHECK(s->finishes == 1, "exit: one finish (%u)", s->finishes);
  ses_invariant(s, "Apogee pattern", 0);
  free(s->played);
  make_ring = 0;
  free(s);
}

/* Scream Tracker 3 / Second Reality on SB 2.0 (DSP logs of 2026-12-13, simulator):
   detection with 40h 83 and three 14h 04 00 over a 22-byte auto-init 8237 buffer;
   then reset, D1h, 40h CE (20000 Hz) and 14h E8 FD (65001 bytes, single cycle)
   while the 8237 loops a small buffer (ST3 1024, Second Reality 4096 bytes),
   sometimes still masked when the 14h lands.  The program follows the 8237
   position and mixes into the part just passed (the next lap); at each DSP IRQ
   it sends 14h E8 FD again.  The guest here does the same with gen(stream
   index), so the card must play gen(0), gen(1), ... with no gap in the data
   across the transfers. */
static uint8_t sc_gen(uint32_t i) { return (uint8_t)(0x20 + ((i * 11u + (i >> 9)) % 0xC0u)); }
static void sc_loop_run(uint32_t L, int masked_ms) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  const uint32_t phys = 0x4D2D0 & ~0xFu, p_probe = 0x32DA0, n = 65001, chunk = 160;
  uint32_t i, ms, p0, lap = 0, last_o = 0, w_next, view_bad = 0, tap_bad = 0, tap_n = 0, worst = 0;
  unsigned irq0, starts = 0, k;
  uint64_t t_start = 0, irq_at[4] = {0, 0, 0, 0};
  unsigned resets_live0;
  printf("SB session ring: 14h E8 FD single cycle over a looping %u-byte 8237 buffer at 20000 Hz%s\n",
         (unsigned)L, masked_ms ? ", channel masked at the 14h" : "");
  make_ring = 1; make_tap = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  make_ring = 0; make_tap = 0;
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  g_rwlog_n = 0; g_rwlog_on = 1;
  /* detection: reset, 40h 83, 14h 04 00 three times over 22 bytes */
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  dsp(br, 0x40); dsp(br, 0x83);
  program_8237(s, p_probe, 22, 1);
  for (k = 0; k < 3; ++k) {
    irq0 = s->irq_raised;
    dsp(br, 0x14); dsp(br, 0x04); dsp(br, 0x00);
    for (ms = 0; ms < 20 && s->irq_raised == irq0; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
    CHECK(s->irq_raised == irq0 + 1, "probe %u: IRQ after %u ms", k, ms);
    (void)isa8888_io_read(br, 0x22E);
  }
  /* playback */
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  dsp(br, 0xD1);
  dsp(br, 0x40); dsp(br, 0xCE);
  for (i = 0; i < L; ++i)
    s->ram[phys + i] = sc_gen(i);
  w_next = L;
  program_8237(s, phys, L, 1);
  if (masked_ms) s->dma.masked = 1;
  p0 = s->played_n;
  dsp(br, 0x14); dsp(br, 0xE8); dsp(br, 0xFD);
  starts++;
  t_start = s->now;
  for (ms = 0; ms < 7400; ++ms) {
    unsigned before = s->irq_raised;
    uint32_t o, p;
    sim_step(s, 1000);
    isa8888_tick(br);
    if (masked_ms && ms + 1 == (uint32_t)masked_ms) {
      s->dma.masked = 0;
      isa8888_dma_mask_event(br, 1, 0);
    }
    /* the guest follows its 8237 and mixes the part just passed, for the next lap */
    o = (uint32_t)(uint16_t)(s->dma.cur_addr - s->dma.base_addr);
    if (o < last_o) lap++;
    last_o = o;
    p = lap * L + o;
    if (p + L >= w_next + chunk) {
      for (; w_next < p + L; ++w_next)
        s->ram[phys + w_next % L] = sc_gen(w_next);
    }
    if (!masked_ms && starts == 1) {
      /* the guest's 8237 against the card, in stream bytes */
      uint32_t card = s->played_n - p0, d = card > p ? card - p : p - card;
      if (d > worst) worst = d;
      /* 2 ms of ticks, plus the card clock's drift over one transfer: the
         card's IRQ is the only anchor and comes once per 65001 bytes
         (-932 ppm: about 60 bytes by the end) */
      if (d > 2u * 20u + 8u + 70u) view_bad++;
      if (ms % 97u == 50u && p > 16) {
        uint64_t view = 0;
        int tb = isa8888_sb_ring_tap(br, p - 10u, &view);
        tap_n++;
        if (tb != sc_gen(p - 10u)) tap_bad++;
      }
    }
    if (s->irq_raised != before) {
      if (starts <= 4) irq_at[starts - 1] = s->now - t_start;
      (void)isa8888_io_read(br, 0x22E);
      dsp(br, 0x14); dsp(br, 0xE8); dsp(br, 0xFD);
      starts++;
      t_start = s->now;
    }
    if (failures > 30) break;
  }
  printf("  card played %u bytes in %u transfers; IRQs at %.1f / %.1f ms; guest 8237 against the card: worst %u bytes; tap %u of %u wrong\n",
         (unsigned)(s->played_n - p0), starts, irq_at[0] / 1000.0, irq_at[1] / 1000.0, (unsigned)worst, (unsigned)tap_bad, (unsigned)tap_n);
  CHECK(starts >= 3, "two single-cycle ends in 7.4 s (%u transfers)", starts);
  CHECK(irq_at[0] >= 3240000u && irq_at[0] <= 3262000u && irq_at[1] >= 3240000u && irq_at[1] <= 3262000u,
        "each DSP IRQ about 65001 bytes (3250 ms) after its 14h (%.1f, %.1f ms)", irq_at[0] / 1000.0, irq_at[1] / 1000.0);
  {
    /* played against the guest's stream: start offset (masked: silence first), then exact */
    uint32_t best = 0xFFFFFFFFu, from, sil = 0, gl;
    int32_t off, best_off = 0;
    while (p0 + sil < s->played_n && s->played[p0 + sil] == 0x80) sil++;
    from = p0 + sil;
    for (off = 0; off <= 4; ++off) {
      gl = stream_glitches(s, from + 8u, s->played_n, (uint32_t)(8 + (off < 0 ? 0 : off)), sc_gen);
      if (gl < best) { best = gl; best_off = off; }
    }
    printf("  %u bytes of silence first, then the stream: %u bytes off (start offset %+d)\n", (unsigned)sil, (unsigned)best, (int)best_off);
    CHECK(best == 0, "the card plays the guest's stream across %u transfers with no byte off (%u off)", starts, (unsigned)best);
    if (masked_ms)
      CHECK(sil >= (uint32_t)(masked_ms - 2) * 19u && sil <= (uint32_t)(masked_ms + 2) * 21u,
            "masked for %d ms at the 14h: %u bytes of silence first (the card is fed silence while the guest's channel is masked)", masked_ms, (unsigned)sil);
    else
      CHECK(sil == 0 || sil < 4u, "no silence at the start (%u)", (unsigned)sil);
  }
  if (!masked_ms) {
    CHECK(view_bad == 0, "the guest's 8237 view stays within 2 ms + the card clock drift of one transfer (worst %u bytes)", (unsigned)worst);
    CHECK(tap_n > 10 && tap_bad == 0, "tap: the byte the guest's 8237 passed is the guest's stream (%u of %u wrong)", (unsigned)tap_bad, (unsigned)tap_n);
  }
  isa8888_get_stats(br, &st);
  CHECK(st.sb_ses_sc_loop == starts && st.sb_ses_masked_start == (masked_ms ? 1u : 0u) && st.sb_ring_arms == 1 &&
        st.sb_ring_ddma_late == 0 && st.sb_ww_dma == 0,
        "stats: %u loop transfers (want %u), %u masked starts, %u arms, %u late DDMA, %u back-to-back",
        st.sb_ses_sc_loop, starts, st.sb_ses_masked_start, st.sb_ring_arms, st.sb_ring_ddma_late, st.sb_ww_dma);
  CHECK(st.sb_ring_writes < 7400u * 4u, "host-buffer writes %u in 7.4 s (a lead ahead, not 16 laps)", st.sb_ring_writes);
  {
    unsigned kk, ww = 0, from = 0, nn = g_rwlog_n < (1u << 16) ? g_rwlog_n : (1u << 16);
    for (kk = 0; kk + 1 < nn; ++kk)
      if (g_rwlog[kk] == 0x822C83u) { from = kk + 1; break; }
    for (kk = from + 1; kk < nn; ++kk)
      if (!(g_rwlog[kk] & 0x80000000u) && !(g_rwlog[kk - 1] & 0x80000000u)) ww++;
    CHECK(from > 0 && ww == 0, "no two card writes back to back once the ring is armed (%u in %u accesses logged)", ww, nn);
    g_rwlog_on = 0;
  }
  /* exit with the single cycle still playing: DSP reset on the live channel, then the finish */
  resets_live0 = s->s_resets_live;
  isa8888_destroy(br);
  CHECK(s->s_resets_live == resets_live0 + 1, "exit mid-transfer: one DSP reset on the live channel (%u)", s->s_resets_live - resets_live0);
  settle(s, NULL);
  ses_invariant(s, "single cycle over a looping 8237", 0);
  free(s->played);
  free(s);
}

/* ST3's restart with time between the guest's reset 1 and 0 (2026-12-13,
   sim: the card played the guest's stream 243 bytes, 12 ms, behind the
   guest's 8237 for the rest of the run).  The card stops at the write of 1
   (PicoGUS sbdsp.cpp 1138-1148); the bridge stopped its clock at the write
   of 0, so it counted bytes the card never took and put the next transfer
   that far ahead of the card.  Checked here: when the card plays stream
   byte e after the restart, the guest's 8237 is at about e. */
static uint8_t rg_gen(uint32_t i) { uint32_t h = i * 2654435761u; return (uint8_t)(0x30 + ((h >> 15) % 0xA0u)); }
static void sc_reset_gap_run(unsigned gap_ms) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  const uint32_t L = 1024, phys = 0x4D2D0 & ~0xFu, chunk = 160;
  uint32_t i, ms, lap = 0, last_o = 0, w_next = L, worst = 0, found = 0, lost = 0, p_re = 0;
  uint32_t slot_n = 0, slot_bad = 0;
  int64_t off_min = 0, off_max = 0;
  int restarted = 0;
  printf("SB session ring: ST3's mid-transfer reset with %u ms between the reset's 1 and 0, then 14h E8 FD again\n", gap_ms);
  make_ring = 1; make_tap = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  make_ring = 0; make_tap = 0;
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  dsp(br, 0xD1); dsp(br, 0x40); dsp(br, 0xCE);
  for (i = 0; i < L; ++i)
    s->ram[phys + i] = rg_gen(i);
  program_8237(s, phys, L, 1);
  dsp(br, 0x14); dsp(br, 0xE8); dsp(br, 0xFD);
  for (ms = 0; ms < 3000; ++ms) {
    uint32_t o, p;
    sim_step(s, 1000);
    isa8888_tick(br);
    o = (uint32_t)(uint16_t)(s->dma.cur_addr - s->dma.base_addr);
    if (o < last_o) lap++;
    last_o = o;
    p = lap * L + o;
    if (p + L >= w_next + chunk)
      for (; w_next < p + L; ++w_next)
        s->ram[phys + w_next % L] = rg_gen(w_next);
    if (ms == 1000) {
      unsigned g;
      isa8888_io_write(br, 0x226, 1);
      for (g = 0; g < gap_ms; ++g) { sim_step(s, 1000); isa8888_tick(br); }
      isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
      dsp(br, 0xD3);
      dsp(br, 0xD1); dsp(br, 0x40); dsp(br, 0xCE);
      dsp(br, 0x14); dsp(br, 0xE8); dsp(br, 0xFD);
      restarted = 1;
      p_re = s->played_n;
      continue;
    }
    if (restarted && ms % 37u == 5u && s->played_n > p_re + 64u) {
      /* the sim's reference by ring slot: the byte the card took last is
         the bridge's transfer byte k + off, exactly */
      int64_t off = 0;
      uint64_t view = 0;
      int tb = isa8888_sb_ring_tap_slot(br, s->played_n - p_re - 1u, (s->pos + s->count - 1u) % s->count, &off, &view);
      if (!slot_n || off < off_min) off_min = off;
      if (!slot_n || off > off_max) off_max = off;
      slot_n++;
      if (tb != s->played[s->played_n - 1]) slot_bad++;
    }
    if (restarted && ms > 1100 && s->played_n >= 8) {
      /* the stream index of the last 8 bytes the card played, near p */
      int32_t d, best = 0x7FFFFFFF;
      for (d = -3000; d <= 600; ++d) {
        int64_t e = (int64_t)p + d;
        unsigned j;
        if (e < 8) continue;
        for (j = 0; j < 8; ++j)
          if (s->played[s->played_n - 8 + j] != rg_gen((uint32_t)(e - 8 + j))) break;
        if (j == 8 && (best == 0x7FFFFFFF || (d < 0 ? -d : d) < (best < 0 ? -best : best))) best = d;
      }
      if (best == 0x7FFFFFFF) lost++;
      else {
        uint32_t a = (uint32_t)(best < 0 ? -best : best);
        found++;
        if (a > worst) worst = a;
      }
    }
  }
  printf("  after the restart: the card's stream byte against the guest's 8237: worst %u bytes over %u ms (%u ms not found)\n",
         (unsigned)worst, (unsigned)found, (unsigned)lost);
  CHECK(found > 1500 && lost == 0, "after the restart the card plays the guest's stream (%u found, %u not)", (unsigned)found, (unsigned)lost);
  CHECK(worst <= 2u * 20u + 8u + 70u, "after a reset with %u ms between its 1 and 0, the card plays where the guest's 8237 is (worst %u bytes; %u ms = %u bytes)",
        gap_ms, (unsigned)worst, gap_ms, gap_ms * 20u);
  printf("  tap by ring slot: %u of %u bytes wrong, card offset %+lld..%+lld bytes\n", (unsigned)slot_bad, (unsigned)slot_n, (long long)off_min, (long long)off_max);
  CHECK(slot_n > 20 && slot_bad == 0, "the tap by ring slot gives the byte the card played (%u of %u wrong)", (unsigned)slot_bad, (unsigned)slot_n);
  CHECK(off_max - off_min <= 4, "the card's ring offset stays constant within the transfer (%+lld..%+lld)", (long long)off_min, (long long)off_max);
  isa8888_destroy(br);
  settle(s, NULL);
  free(s->played);
  free(s);
}

/* ST3's whole sequence as the 2026-12-13 sim logged it (masked 14h, reset
   while masked, re-issues at the IRQ, a reset 677 ms into a transfer,
   another masked start reset at once): the card's ring offset per transfer,
   from the slot of each byte it plays.  Within a transfer it must not move
   (a move would be bytes skipped or repeated), and the bytes must be the
   tap's. */
typedef struct { sim *s; isa8888_bridge *br; uint32_t L, phys, w_next, lap, last_o, p_x; uint32_t id;
                 int64_t omin[64], omax[64]; uint32_t on[64], bad, bad0; } st3seq;
static void st3_ms(st3seq *q, unsigned n) {
  while (n--) {
    uint32_t o, p;
    sim_step(q->s, 1000);
    isa8888_tick(q->br);
    if (!q->s->dma.masked) {
      o = (uint32_t)(uint16_t)(q->s->dma.cur_addr - q->s->dma.base_addr);
      if (o < q->last_o) q->lap++;
      q->last_o = o;
      p = q->lap * q->L + o;
      for (; q->w_next < p + q->L; ++q->w_next)
        q->s->ram[q->phys + q->w_next % q->L] = rg_gen(q->w_next);
    }
    if (q->s->played_n > q->p_x + 2u) {
      int64_t off = 0; uint64_t view = 0;
      uint32_t id = isa8888_sb_ring_xfer_id(q->br) & 63u;
      int tb = isa8888_sb_ring_tap_slot(q->br, q->s->played_n - q->p_x - 1u, (q->s->pos + q->s->count - 1u) % q->s->count, &off, &view);
      /* every byte, also those from before s0 (tb -1): the offset must be
         the true one there too (2026-12-13: it read 0, and the DOSBox-X
         sim showed "+0 at the first, -72 at the last" in every transfer) */
      if (tb != -2) {
        if (!q->on[id] || off < q->omin[id]) q->omin[id] = off;
        if (!q->on[id] || off > q->omax[id]) q->omax[id] = off;
        q->on[id]++;
        if (tb >= 0 && tb != q->s->played[q->s->played_n - 1]) q->bad++;
        { /* the same transfer's byte 0, from its slot: the same offset */
          uint32_t k = q->s->played_n - q->p_x - 1u, c = q->s->count;
          int64_t off0 = 12345; uint64_t v0;
          (void)isa8888_sb_ring_tap_slot(q->br, 0, (uint32_t)(((q->s->pos + c - 1u) % c + c - k % c) % c), &off0, &v0);
          if (off0 != off) q->bad0++;
        }
      }
    }
  }
}
static void st3_14h(st3seq *q) { dsp(q->br, 0x14); dsp(q->br, 0xE8); dsp(q->br, 0xFD); q->p_x = q->s->played_n; }
static void st3_restart(st3seq *q) {
  isa8888_io_write(q->br, 0x226, 1); isa8888_io_write(q->br, 0x226, 0); (void)isa8888_io_read(q->br, 0x22A);
  dsp(q->br, 0xD3);
  isa8888_io_write(q->br, 0x226, 1); isa8888_io_write(q->br, 0x226, 0); (void)isa8888_io_read(q->br, 0x22A);
  dsp(q->br, 0xD3);
  isa8888_io_write(q->br, 0x226, 1); isa8888_io_write(q->br, 0x226, 0); (void)isa8888_io_read(q->br, 0x22A);
  dsp(q->br, 0xD1); dsp(q->br, 0x40); dsp(q->br, 0xCE);
}
static void st3_mask(st3seq *q, int m) { q->s->dma.masked = m; isa8888_dma_mask_event(q->br, 1, m ? 1 : 0); }
static void st3_to_irq(st3seq *q) {
  unsigned irq0 = q->s->irq_raised, ms;
  for (ms = 0; ms < 3400 && q->s->irq_raised == irq0; ++ms) st3_ms(q, 1);
  (void)isa8888_io_read(q->br, 0x22E);
}
static void test_sb_st3_sequence(void) {
  st3seq *q = (st3seq *)calloc(1, sizeof(st3seq));
  unsigned i, worst_move = 0, used = 0;
  int64_t gmin = 0, gmax = 0;
  printf("SB session ring: Scream Tracker 3's sequence (masked starts, resets, re-issues): the card's ring offset per transfer\n");
  q->s = (sim *)malloc(sizeof(sim));
  q->L = 1024; q->phys = 0x4D2D0 & ~0xFu; q->w_next = q->L;
  make_ring = 1; make_tap = 1;
  q->br = make(q->s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  make_ring = 0; make_tap = 0;
  q->s->s_ppm = -932;
  q->s->played_cap = 1 << 22;
  q->s->played = (uint8_t *)malloc(q->s->played_cap);
  for (i = 0; i < q->L; ++i) q->s->ram[q->phys + i] = rg_gen(i);
  isa8888_io_write(q->br, 0x226, 1); isa8888_io_write(q->br, 0x226, 0); (void)isa8888_io_read(q->br, 0x22A);
  dsp(q->br, 0x40); dsp(q->br, 0x83);
  program_8237(q->s, 0x32DA0, 22, 1);
  dsp(q->br, 0x14); dsp(q->br, 0x04); dsp(q->br, 0x00); q->p_x = q->s->played_n;
  st3_ms(q, 5); (void)isa8888_io_read(q->br, 0x22E);
  /* transfer 2: masked 14h over the 22-byte buffer, reset 17 ms in */
  isa8888_io_write(q->br, 0x226, 1); isa8888_io_write(q->br, 0x226, 0); (void)isa8888_io_read(q->br, 0x22A);
  dsp(q->br, 0xD1); dsp(q->br, 0x40); dsp(q->br, 0xCE);
  st3_mask(q, 1); st3_14h(q); st3_ms(q, 17);
  st3_restart(q);
  /* transfer 3: the 1024-byte buffer, masked at the 14h, unmasked 40 ms later; then re-issued at its IRQ */
  program_8237(q->s, q->phys, q->L, 1); st3_mask(q, 1);
  st3_14h(q); st3_ms(q, 40); st3_mask(q, 0); st3_to_irq(q);
  st3_14h(q); st3_ms(q, 677);                       /* transfer 4, reset 677 ms in */
  st3_restart(q);
  st3_mask(q, 1); st3_14h(q); st3_ms(q, 20);        /* transfer 5: masked, reset at once */
  st3_restart(q);
  st3_mask(q, 1); st3_14h(q); st3_ms(q, 30); st3_mask(q, 0); st3_to_irq(q); /* transfer 6 */
  st3_14h(q); st3_to_irq(q);                        /* 7 */
  st3_14h(q); st3_ms(q, 500);                       /* 8, cut by the exit */
  for (i = 0; i < 64; ++i)
    if (q->on[i]) {
      unsigned mv = (unsigned)(q->omax[i] - q->omin[i]);
      printf("  transfer %u: offset %+lld..%+lld over %u samples\n", i, (long long)q->omin[i], (long long)q->omax[i], q->on[i]);
      if (mv > worst_move) worst_move = mv;
      if (!used || q->omin[i] < gmin) gmin = q->omin[i];
      if (!used || q->omax[i] > gmax) gmax = q->omax[i];
      used++;
    }
  CHECK(q->bad == 0, "every sampled byte the card played is the tap's byte for its ring slot (%u wrong)", q->bad);
  CHECK(q->bad0 == 0, "the offset at a transfer's byte 0 is the transfer's offset, also when that byte is from before its start (%u differ)", q->bad0);
  CHECK(worst_move <= 2, "the card's ring offset does not move within a transfer (worst %u bytes)", worst_move);
  CHECK(gmax <= 0 && gmin >= -200, "the card never runs ahead of the bridge's clock, and lags it by little (%+lld..%+lld)", (long long)gmin, (long long)gmax);
  isa8888_destroy(q->br);
  settle(q->s, NULL);
  free(q->s->played);
  free(q->s);
  free(q);
}

/* Second Reality as "Sound Blaster Pro stereo" (card run 2026-12-14 01:36:02,
   black screen): detection as on SB 2.0, then mixer 0Eh = 22, reset, D1h,
   40h E7 (40000 bytes/s: 20000 Hz a side), 48h E8 FD, 91h (high-speed single
   cycle, 65001 bytes) with the guest's channel still masked; the guest
   unmasks a little later, follows its 4096-byte looping buffer, and at each
   DSP IRQ sends 91h again (48h stays set). */
static void sc_hs_run(int masked_ms, int nocard, unsigned *irqs_out) {
  /* nocard 2: the card's IRQ shows 30 ms after its block end, after the
     bridge's timed one (about 8 ms): one guest IRQ per transfer, and the late
     card IRQ is not taken for the next 91h's end */
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  const uint32_t phys = 0x4D2D0 & ~0xFu, p_probe = 0x11000, L = 4096;
  uint32_t i, ms;
  unsigned irq0, k, irqs = 0;
  uint64_t t_start = 0, irq_at[3] = {0, 0, 0};
  printf("SB session ring: 40h E7, 48h E8 FD, 91h high-speed single cycle, SB Pro stereo, over a looping 4096-byte buffer%s%s\n",
         masked_ms ? ", channel masked at the 91h" : "", nocard == 1 ? "; the card never raises its IRQ (timed ends only)" :
         nocard == 2 ? "; the card's IRQ comes 30 ms late (after the timed one)" : "");
  make_ring = 1; make_mixrestore = 1;
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  make_ring = 0; make_mixrestore = 0;
  s->s_ppm = -932;
  s->played_cap = 1 << 20;
  s->played = (uint8_t *)malloc(s->played_cap);
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  dsp(br, 0x40); dsp(br, 0x83);
  program_8237(s, p_probe, 22, 1);
  for (k = 0; k < 3; ++k) {
    irq0 = s->irq_raised;
    dsp(br, 0x14); dsp(br, 0x04); dsp(br, 0x00);
    for (ms = 0; ms < 20 && s->irq_raised == irq0; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
    CHECK(s->irq_raised == irq0 + 1, "hs probe %u: IRQ after %u ms", k, ms);
    (void)isa8888_io_read(br, 0x22E);
  }
  /* the card log: a 4th probe reset 9 ms in (226h = 01 during the transfer, 00 0.3 ms later),
     a second reset, then three more probes */
  dsp(br, 0x14); dsp(br, 0x04); dsp(br, 0x00);
  sim_step(s, 1000); isa8888_tick(br);
  isa8888_io_write(br, 0x226, 1); sim_step(s, 300); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  dsp(br, 0x40); dsp(br, 0x83);
  for (k = 0; k < 3; ++k) {
    irq0 = s->irq_raised;
    dsp(br, 0x14); dsp(br, 0x04); dsp(br, 0x00);
    for (ms = 0; ms < 20 && s->irq_raised == irq0; ++ms) { sim_step(s, 1000); isa8888_tick(br); }
    CHECK(s->irq_raised == irq0 + 1, "hs probe %u after the reset: IRQ after %u ms", k, ms);
    (void)isa8888_io_read(br, 0x22E);
  }
  isa8888_io_write(br, 0x224, 0x0E); isa8888_io_write(br, 0x225, 0x22);
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  dsp(br, 0xD1);
  dsp(br, 0x40); dsp(br, 0xE7);
  dsp(br, 0x48); dsp(br, 0xE8); dsp(br, 0xFD);
  if (masked_ms) s->dma.masked = 1;
  g_sim_no91 = nocard == 1;
  g_sim_irq_late_us = nocard == 2 ? 30000u : 0u;
  dsp(br, 0x91);
  t_start = s->now;
  for (ms = 0; ms < 5000; ++ms) {
    unsigned before = s->irq_raised;
    sim_step(s, 1000);
    isa8888_tick(br);
    if (ms == 86) { /* the game's 0Eh = 22 again, 86 ms into the 91h (the card log) */
      isa8888_io_write(br, 0x224, 0x0E); isa8888_io_write(br, 0x225, 0x22);
    }
    if (masked_ms && ms + 1 == (uint32_t)masked_ms) {
      /* the guest programs its buffer now, then unmasks */
      for (i = 0; i < L; ++i)
        s->ram[phys + i] = sc_gen(i);
      program_8237(s, phys, L, 1);
      s->dma.masked = 1;
      isa8888_dma_mask_event(br, 1, 1);
      s->dma.masked = 0;
      isa8888_dma_mask_event(br, 1, 0);
    }
    if (s->irq_raised != before) {
      if (irqs < 3) irq_at[irqs] = s->now - t_start;
      irqs++;
      (void)isa8888_io_read(br, 0x22E);
      dsp(br, 0x91);
      t_start = s->now;
    }
    if (failures > 30) break;
  }
  printf("  %u DSP IRQs in 5 s; first two %.1f / %.1f ms after their 91h (65001 bytes at about 39987 bytes/s: about 1626 ms)\n",
         irqs, irq_at[0] / 1000.0, irq_at[1] / 1000.0);
  CHECK(irqs >= 2, "91h single cycle: a DSP IRQ at each 65001-byte end, and the next 91h starts again (%u IRQs in 5 s)", irqs);
  CHECK(irq_at[0] >= 1590000u && irq_at[0] <= 1660000u, "first 91h ends about 1626 ms after it (%.1f ms)", irq_at[0] / 1000.0);
  isa8888_get_stats(br, &st);
  g_sim_no91 = 0;
  g_sim_irq_late_us = 0;
  printf("  %u from the card, %u timed\n", st.sb_irq_card, st.sb_irq_timed);
  CHECK(nocard ? st.sb_irq_timed >= 2 : st.sb_irq_timed == 0, "%s (%u timed)", nocard ? "no card IRQ in time: timed ends" : "every end from the card", st.sb_irq_timed);
  if (nocard == 2)
    CHECK(irqs == 3 && irq_at[1] >= 1628000u && irq_at[1] <= 1660000u && st.sb_irq_timed >= 3,
          "late card IRQ: one guest IRQ per 91h (3 in 5 s); the stale card IRQ is not taken for the next end: the second comes by time, about 1634 ms after its 91h (%u, %.1f ms, %u timed)", irqs, irq_at[1] / 1000.0, st.sb_irq_timed);
  CHECK(st.sb_ww_dma == 0 && st.sb_ring_arms == 1, "stats: %u back-to-back, %u arms", st.sb_ww_dma, st.sb_ring_arms);
  if (irqs_out) *irqs_out = irqs;
  isa8888_io_write(br, 0x226, 1); isa8888_io_write(br, 0x226, 0); (void)isa8888_io_read(br, 0x22A);
  sb_done(s, br, "91h stereo");
  free(s);
}

static void test_sb_sc_loop(void) {
  sc_loop_run(1024, 0);  /* Scream Tracker 3 */
  sc_loop_run(4096, 0);  /* Second Reality */
  sc_loop_run(4096, 3);  /* masked when the 14h lands, unmasked 3 ms later */
  sc_hs_run(0, 0, NULL);  /* Second Reality, SB Pro stereo, 91h */
  sc_hs_run(40, 0, NULL); /* ... with the channel masked at the 91h, programmed and unmasked 40 ms later */
  sc_hs_run(40, 1, NULL); /* ... and the card never raising its IRQ: the bridge's timed end must come */
  sc_hs_run(40, 2, NULL); /* ... and the card's IRQ 30 ms late: no double IRQ, no stale end for the next 91h */
  sc_reset_gap_run(0);
  sc_reset_gap_run(15); /* ST3 in DOSBox-X: time between the reset's two writes */
  test_sb_st3_sequence();
}

static void test_sb_read_after_write(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br;
  isa8888_stats st;
  unsigned i, ww = 0, n0;
  printf("SB read after write (the default)\n");
  br = make(s, ISA8888_CARD_SB, "220-22f,388-38b:8220");
  CHECK(br != NULL, "create");
  g_rwlog_n = 0; g_rwlog_on = 1;
  isa8888_io_write(br, 0x388, 0xA0);
  CHECK(g_rwlog_n == 0, "select held back (%u accesses)", g_rwlog_n);
  isa8888_io_write(br, 0x389, 0x41);
  CHECK(g_rwlog_n == 4 && rw_is(0, 0x8220A0u) && rw_is(1, 0x80822000u) && rw_is(2, 0x822141u) && rw_is(3, 0x80822000u),
        "data: 8220 = A0, read 8220, 8221 = 41, read 8220 (%u accesses: %08X %08X %08X %08X)", g_rwlog_n,
        g_rwlog[0], g_rwlog[1], g_rwlog[2], g_rwlog[3]);
  isa8888_io_write(br, 0x388, 0xA0); isa8888_io_write(br, 0x389, 0x42);
  CHECK(g_rwlog_n == 8 && rw_is(4, 0x8220A0u) && rw_is(5, 0x80822000u) && rw_is(6, 0x822142u) && rw_is(7, 0x80822000u),
        "same register again: the select is sent anyway (the tested pattern)");
  isa8888_io_write(br, 0x388, 0xA0); isa8888_io_write(br, 0x389, 0x42);
  CHECK(g_rwlog_n == 8, "an unchanged value: the whole pair is skipped (%u accesses)", g_rwlog_n);
  isa8888_io_write(br, 0x38A, 0x05); isa8888_io_write(br, 0x38B, 0x01);
  CHECK(g_rwlog_n == 12 && rw_is(8, 0x822205u) && rw_is(9, 0x80822000u) && rw_is(10, 0x822301u) && rw_is(11, 0x80822000u),
        "bank 2: 8222, read 8220, 8223, read 8220");
  for (i = 1; i < g_rwlog_n; ++i)
    if (!(g_rwlog[i] & 0x80000000u) && !(g_rwlog[i - 1] & 0x80000000u)) ww++;
  CHECK(ww == 0, "no two card writes back to back (%u)", ww);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_opl_card_writes == 6 && st.sb_protect_reads == 6 && st.sb_opl_data_skipped == 1,
        "counts: %u OPL card writes, %u reads after them, %u pair skipped", st.sb_opl_card_writes, st.sb_protect_reads, st.sb_opl_data_skipped);
  g_rwlog_on = 0;
  isa8888_destroy(br);
  free(s);

  /* during the ring: OPL and the game's own DSP and mixer writes */
  s = (sim *)malloc(sizeof(sim));
  br = sb_play(s, 1, 0x6A000, 8192, 1, 200);
  g_rwlog_n = 0; g_rwlog_on = 1;
  for (i = 0; i < 50; ++i) { isa8888_io_write(br, 0x388, 0xB0); isa8888_io_write(br, 0x389, (uint8_t)i); (void)isa8888_io_read(br, 0x388); }
  n0 = g_rwlog_n;
  isa8888_io_write(br, 0x224, 0x22);   /* the game's mixer: index 22h (master volume), then data */
  isa8888_io_write(br, 0x225, 0xFF);
  isa8888_io_write(br, 0x22C, 0xD1);   /* a DSP command while the card plays */
  for (i = 1, ww = 0; i < g_rwlog_n; ++i)
    if (!(g_rwlog[i] & 0x80000000u) && !(g_rwlog[i - 1] & 0x80000000u)) ww++;
  CHECK(ww == 0, "during the ring: no two card writes back to back (%u of %u accesses)", ww, g_rwlog_n);
  CHECK(g_rwlog_n - n0 == 6, "mixer index, mixer data and DSP byte each followed by a read (%u accesses)", g_rwlog_n - n0);
  isa8888_get_stats(br, &st);
  CHECK(st.sb_ww_dma == 0 && st.sb_writes_dma_all > 100 && st.sb_protect_reads_dma == st.sb_writes_dma_all,
        "counts: %u card writes during the transfer, %u reads after them, %u back to back (must be 0)",
        st.sb_writes_dma_all, st.sb_protect_reads_dma, st.sb_ww_dma);
  g_rwlog_on = 0;
  dsp(br, 0xDA);
  sb_done(s, br, "read after write during the ring");
}

/* ------------------------------------------------------------- NE2000 */

/* A small DP8390 behind the alias window: CR with pages, ISR (write 1 to
   clear), IMR, remote DMA over 32 KB with RSAR/RBCR, data port in word
   mode, reset port.  Separate from `sim`: the NE2000 has no DMA. */
typedef struct ne_sim {
  uint64_t now;
  uint8_t cr, isr, imr, dcr, rsar0, rsar1, rbcr0, rbcr1;
  uint8_t mem[0x8000];
  uint16_t rptr, rcnt;
  unsigned byte_data, word_data, writes, reads, resets;
  int last_was_write;
  uint16_t last_port;
  uint8_t last_wval;
  unsigned raised, lowered;
  int line;
} ne_sim;

static uint16_t ne_off(uint16_t port) { return (uint16_t)(port - (ALIAS + 0x300)); }
static void ne_rd_word(ne_sim *n, uint16_t *v) {
  *v = (uint16_t)(n->mem[n->rptr & 0x7FFF] | (n->mem[(n->rptr + 1) & 0x7FFF] << 8));
  n->rptr = (uint16_t)(n->rptr + 2);
  n->rcnt = (uint16_t)(n->rcnt > 2 ? n->rcnt - 2 : 0);
  if (!n->rcnt) n->isr |= 0x40;
}
static int ne_b_read(void *c, uint16_t port, uint8_t *v) {
  ne_sim *n = (ne_sim *)c;
  uint16_t o = ne_off(port);
  int page = n->cr >> 6;
  n->reads++; n->last_was_write = 0; n->last_port = port;
  if (o >= 0x18) { n->resets++; n->cr = 0x21; n->isr |= 0x80; n->imr = 0; *v = 0; return 0; }
  if (o >= 0x10) { uint16_t w; n->byte_data++; ne_rd_word(n, &w); *v = (uint8_t)w; return 0; }
  if (o == 0) *v = n->cr;
  else if (page == 0 && o == 7) *v = n->isr;
  else *v = 0x5A;
  return 0;
}
static int ne_b_write(void *c, uint16_t port, uint8_t v) {
  ne_sim *n = (ne_sim *)c;
  uint16_t o = ne_off(port);
  int page = n->cr >> 6;
  n->writes++; n->last_was_write = 1; n->last_port = port; n->last_wval = v;
  if (o >= 0x18) { n->resets++; n->cr = 0x21; n->isr |= 0x80; n->imr = 0; return 0; }
  if (o >= 0x10) { n->byte_data++; return 0; }
  if (o == 0) {
    n->cr = v;
    if ((v & 0x38) == 0x08 || (v & 0x38) == 0x10) {   /* remote read / write */
      n->rptr = (uint16_t)(n->rsar0 | (n->rsar1 << 8));
      n->rcnt = (uint16_t)(n->rbcr0 | (n->rbcr1 << 8));
    }
    return 0;
  }
  if (page != 0) return 0;
  switch (o) {
  case 7: n->isr &= (uint8_t)~v; break;
  case 8: n->rsar0 = v; break;
  case 9: n->rsar1 = v; break;
  case 0xA: n->rbcr0 = v; break;
  case 0xB: n->rbcr1 = v; break;
  case 0xE: n->dcr = v; break;
  case 0xF: n->imr = v; break;
  }
  return 0;
}
static int ne_b_read16(void *c, uint16_t port, uint16_t *v) {
  ne_sim *n = (ne_sim *)c;
  n->reads++; n->last_was_write = 0; n->last_port = port;
  if (ne_off(port) < 0x10 || ne_off(port) >= 0x18) { *v = 0xFFFF; return 0; }
  n->word_data++;
  ne_rd_word(n, v);
  return 0;
}
static int ne_b_write16(void *c, uint16_t port, uint16_t v) {
  ne_sim *n = (ne_sim *)c;
  n->writes++; n->last_was_write = 1; n->last_port = port;
  if (ne_off(port) < 0x10 || ne_off(port) >= 0x18) return 0;
  n->word_data++;
  n->mem[n->rptr & 0x7FFF] = (uint8_t)v;
  n->mem[(n->rptr + 1) & 0x7FFF] = (uint8_t)(v >> 8);
  n->rptr = (uint16_t)(n->rptr + 2);
  n->rcnt = (uint16_t)(n->rcnt > 2 ? n->rcnt - 2 : 0);
  if (!n->rcnt) n->isr |= 0x40;
  return 0;
}
static uint64_t ne_b_now(void *c) { return ((ne_sim *)c)->now += 5; }
static void ne_b_sleep(void *c, uint32_t ms) { ((ne_sim *)c)->now += (uint64_t)ms * 1000u; }
static void ne_h_raise(void *c, unsigned irq) { ne_sim *n = (ne_sim *)c; (void)irq; n->raised++; n->line = 1; }
static void ne_h_lower(void *c, unsigned irq) { ne_sim *n = (ne_sim *)c; (void)irq; n->lowered++; n->line = 0; }
static void ne_h_log(void *c, int level, const char *m) { (void)c; if (level <= ISA8888_LOG_WARN) printf("    [log] %s\n", m); }

static isa8888_bridge *ne_make(ne_sim *n, int with16) {
  isa8888_config cfg;
  isa8888_backend be;
  isa8888_host host;
  memset(n, 0, sizeof(*n));
  n->now = 1000000;
  n->cr = 0x21;
  isa8888_config_defaults(&cfg, ISA8888_CARD_NE2K);
  if (isa8888_config_parse_ports(&cfg, "300-31f", ALIAS) != 0)
    return NULL;
  memset(&be, 0, sizeof(be));
  be.ctx = n;
  be.port_read = ne_b_read;
  be.port_write = ne_b_write;
  if (with16) {
    be.port_read16 = ne_b_read16;
    be.port_write16 = ne_b_write16;
  }
  be.now_us = ne_b_now;
  be.sleep_ms = ne_b_sleep;
  memset(&host, 0, sizeof(host));
  host.ctx = n;
  host.raise_irq = ne_h_raise;
  host.lower_irq = ne_h_lower;
  host.log = ne_h_log;
  return isa8888_create(&cfg, &be, &host);
}

static void ne_remote(isa8888_bridge *br, uint16_t addr, uint16_t count, uint8_t cmd) {
  isa8888_io_write(br, 0x300, 0x22);
  isa8888_io_write(br, 0x308, (uint8_t)addr);
  isa8888_io_write(br, 0x309, (uint8_t)(addr >> 8));
  isa8888_io_write(br, 0x30A, (uint8_t)count);
  isa8888_io_write(br, 0x30B, (uint8_t)(count >> 8));
  isa8888_io_write(br, 0x300, cmd);
}

static void test_ne2k(void) {
  ne_sim *n = (ne_sim *)malloc(sizeof(ne_sim));
  isa8888_bridge *br = ne_make(n, 1);
  isa8888_stats st;
  uint16_t w0, w1;
  unsigned r0;
  printf("ne2000\n");
  CHECK(br != NULL, "create");
  if (!br) { free(n); return; }
  CHECK(isa8888_owns_port(br, 0x300) && isa8888_owns_port(br, 0x31F) && !isa8888_owns_port(br, 0x320), "owns 300-31F");

  /* reset, as ne.c does: read the reset port, write it back */
  (void)isa8888_io_read(br, 0x31F);
  isa8888_io_write(br, 0x31F, 0);
  CHECK(n->resets == 2, "reset port reaches the card (%u)", n->resets);

  /* word-mode remote write then read: one 16-bit cycle per word */
  isa8888_io_write(br, 0x30E, 0x49);
  ne_remote(br, 0x4000, 4, 0x12);
  isa8888_io_write16(br, 0x310, 0xBEEF);
  isa8888_io_write16(br, 0x310, 0x1234);
  ne_remote(br, 0x4000, 4, 0x0A);
  w0 = isa8888_io_read16(br, 0x310);
  w1 = isa8888_io_read16(br, 0x310);
  CHECK(w0 == 0xBEEF && w1 == 0x1234, "data port words round trip (%04X %04X)", w0, w1);
  CHECK(n->word_data == 4 && n->byte_data == 0, "data port: %u word cycles, %u byte cycles (want 4, 0)", n->word_data, n->byte_data);
  /* a word access to a register is two byte accesses */
  r0 = n->reads;
  (void)isa8888_io_read16(br, 0x300);
  CHECK(n->reads == r0 + 2, "word read of CR/01h is two byte reads");

  /* IRQ from ISR & IMR, polled each tick on page 0 */
  isa8888_io_write(br, 0x307, 0xFF);   /* ack everything */
  isa8888_io_write(br, 0x30F, 0x01);   /* IMR: PRX */
  CHECK(n->raised == 0, "nothing pending yet");
  n->isr |= 0x01;                       /* a frame arrived */
  isa8888_tick(br);
  CHECK(n->raised == 1 && n->line, "PRX raises the guest IRQ on the next tick");
  isa8888_tick(br);
  CHECK(n->raised == 1, "not raised twice for one ISR");
  n->isr |= 0x40;                       /* RDC: masked */
  isa8888_io_write(br, 0x307, 0x01);   /* guest acks PRX */
  CHECK(!n->line && n->lowered == 1, "ack of the only enabled cause lowers the line");
  isa8888_tick(br);
  CHECK(n->raised == 1, "a masked cause (RDC) does not raise");

  /* the guest masks inside its handler, then unmasks with a cause pending */
  n->isr |= 0x01;
  isa8888_tick(br);
  CHECK(n->raised == 2, "second frame raises again");
  isa8888_io_write(br, 0x30F, 0x00);
  CHECK(!n->line, "IMR 00h lowers the line");
  isa8888_io_write(br, 0x30F, 0x01);
  CHECK(n->line && n->raised == 3, "IMR back with PRX pending: a new edge");
  isa8888_io_write(br, 0x307, 0x01);
  CHECK(!n->line, "ack lowers");

  /* page 1: the bridge must not read offset 07h (CURR there) */
  isa8888_io_write(br, 0x300, 0x62);
  n->isr |= 0x01;
  r0 = n->reads;
  isa8888_tick(br);
  CHECK(n->reads == r0 && n->raised == 3, "no poll and no IRQ while the guest is on page 1");
  isa8888_io_write(br, 0x300, 0x22);
  isa8888_tick(br);
  CHECK(n->raised == 4, "back on page 0: the pending frame raises");
  /* the guest's own ISR read updates the line too */
  n->isr = 0;
  (void)isa8888_io_read(br, 0x307);
  CHECK(!n->line, "guest ISR read of 00h lowers the line");

  /* reset clears the IMR shadow */
  isa8888_io_write(br, 0x31F, 0);
  n->isr |= 0x01;
  isa8888_tick(br);
  CHECK(n->raised == 4, "after a reset IMR is 0: no IRQ");

  isa8888_get_stats(br, &st);
  CHECK(st.ne_word_reads == 2 && st.ne_word_writes == 2, "word stats %llu/%llu",
        (unsigned long long)st.ne_word_reads, (unsigned long long)st.ne_word_writes);
  CHECK(st.ne_poll_skips == 1, "one poll skipped on page 1 (%u)", (unsigned)st.ne_poll_skips);
  isa8888_destroy(br);
  CHECK(!n->last_was_write && n->last_port == ALIAS + 0x307 && n->cr == 0x21,
        "exit stops the NIC (CR 21h) and ends on a read of ISR");

  /* no backend 16-bit: the data port falls back to two byte cycles */
  br = ne_make(n, 0);
  isa8888_io_write(br, 0x30E, 0x49);
  ne_remote(br, 0x4000, 4, 0x0A);
  (void)isa8888_io_read16(br, 0x310);
  CHECK(n->byte_data == 2 && n->word_data == 0, "no port_read16: two byte cycles (%u)", n->byte_data);
  isa8888_destroy(br);
  free(n);
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "steer")) {
    g_steer_all = 1;
    printf("every test with sb clock steer on\n");
  }
  test_ports();
  test_port_syntax();
  test_gus();
  test_gus_kick_order();
  test_gus_pio();
  test_gus_pio_fast();
  test_gus_pio_sizes();
  test_gus_music_mix();
  test_gus_reg_gap();
  test_gus_dram_check();
  test_gus_irq_poll();
  test_gus_voice_watch();
  test_gus_batch();
  test_gus_rule6();
  test_sb_single();
  test_sb_fa_args();
  test_sb_autoinit();
  test_sb_ring();
  test_sb_ring_single();
  test_sb_mixer_restore();
  test_sb_clock_steer();
  test_sb_mixer_0e_restore();
  test_sb16();
  test_sb_ring_events();
  test_sb_ring_refill();
  test_sb_ring_stall();
  test_sb_ring_fallback();
  test_sb_slow_stop();
  test_sb_stop_paths();
  test_sb_rule6();
  test_sb_opl();
  test_sb_read_after_write();
  test_sb_opl_exit_and_mixer();
  test_sb_apogee();
  test_sb_sc_loop();
  test_refuse_channel();
  test_ne2k();
  printf("\nSB card writes during DMA over all tests: %u by the bridge on its own, %u by the guest\n", g_bw_dma, g_gw_dma);
  CHECK(g_bw_dma == 0, "no bridge-originated card write while the SB is in DMA (%u seen)", g_bw_dma);
  printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
  return failures ? 1 : 0;
}

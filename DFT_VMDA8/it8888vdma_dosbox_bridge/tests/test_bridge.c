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

  /* rule police */
  int tc_seen_unfinished; /* bridge saw TC and has not finished yet */
  unsigned v_io_after_tc;
  unsigned v_overrun;      /* card wanted a byte past the armed count */
  unsigned v_early_finish; /* finish cut a single-cycle block short */
  unsigned v_bad_port;

  /* GF1 */
  uint8_t g_reg, g_ctrl, g_tc, g_irqstat;
  int g_dma_active;
  uint64_t g_last;
  uint8_t dram[65536];
  uint32_t dram_n;

  /* SB DSP */
  uint8_t s_cmd, s_args[2], s_need, s_have, s_in;
  uint32_t s_rate, s_block, s_left;
  int s_playing, s_auto, s_irq;
  uint64_t s_last;
  uint64_t s_frac;
  uint8_t *played;
  uint32_t played_n, played_cap;
  uint64_t s_stall_us;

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
    while (n-- && s->pos < s->count)
      s->dram[s->dram_n++] = s->hbuf[s->pos++];
    if (s->pos >= s->count) {
      s->g_dma_active = 0;
      s->g_tc = 1;
      if (s->g_ctrl & 0x20)
        s->g_irqstat |= 0x80;
    }
  }
}

static void sim_sb_advance(sim *s) {
  uint64_t dt = s->now - s->s_last;
  uint64_t bytes;
  s->s_last = s->now;
  if (!s->s_playing)
    return;
  s->s_frac += dt * s->s_rate;
  bytes = s->s_frac / 1000000u;
  s->s_frac %= 1000000u;
  while (bytes--) {
    if (!s->armed) { /* DREQ pending, nobody serves it: the card just waits */
      s->s_stall_us += 1000000u / s->s_rate;
      continue;
    }
    if (s->pos >= s->count) { /* real hardware would wrap past the buffer */
      s->v_overrun++;
      continue;
    }
    if (s->played_n < s->played_cap)
      s->played[s->played_n++] = s->hbuf[s->pos];
    s->pos++;
    if (--s->s_left == 0) {
      s->s_irq = 1;
      if (s->s_auto)
        s->s_left = s->s_block;
      else {
        s->s_playing = 0;
        break;
      }
    }
  }
}

static void sim_advance(sim *s) {
  if (s->card == ISA8888_CARD_GUS)
    sim_gus_advance(s);
  else if (s->card == ISA8888_CARD_SB)
    sim_sb_advance(s);
}

static void sim_step(sim *s, uint64_t us) {
  s->now += us;
  sim_advance(s);
}

static void police_io(sim *s, uint16_t port) {
  if (port < ALIAS || port > ALIAS + 0xFFF)
    s->v_bad_port++;
  if (s->tc_seen_unfinished && s->armed)
    s->v_io_after_tc++;
}

/* backend */
static int b_port_read(void *c, uint16_t port, uint8_t *val) {
  sim *s = (sim *)c;
  uint16_t p = (uint16_t)(port - ALIAS);
  police_io(s, port);
  sim_advance(s);
  *val = 0xFF;
  if (s->card == ISA8888_CARD_GUS) {
    if (p == 0x246) {
      *val = s->g_irqstat;
    } else if (p == 0x345 && s->g_reg == 0x41) {
      *val = (uint8_t)((s->g_ctrl & 0xBF) | (s->g_tc ? 0x40 : 0));
      if (s->g_tc && s->armed)
        s->tc_seen_unfinished = 1;
      s->g_tc = 0;
      s->g_irqstat &= 0x7F;
    } else {
      *val = 0;
    }
  } else if (s->card == ISA8888_CARD_SB) {
    if (p == 0x22E) {
      *val = 0x7F;
      s->s_irq = 0;
    } else {
      *val = 0;
    }
  } else {
    *val = (uint8_t)(p ^ 0x5A);
  }
  return 0;
}

static void sim_sb_cmd(sim *s) {
  uint32_t len = ((uint32_t)s->s_args[0] | ((uint32_t)s->s_args[1] << 8)) + 1;
  switch (s->s_cmd) {
  case 0x40: s->s_rate = 1000000u / (256u - s->s_args[0]); break;
  case 0x48: s->s_block = len; break;
  case 0x14: s->s_left = len; s->s_auto = 0; s->s_playing = 1; break;
  case 0x1C: s->s_left = s->s_block; s->s_auto = 1; s->s_playing = 1; break;
  case 0xD0: s->s_playing = 0; break;
  case 0xD4: s->s_playing = 1; break;
  case 0xDA: s->s_auto = 0; break;
  default: break;
  }
  if (s->s_playing) {
    s->s_last = s->now;
    if (s->s_cmd != 0xD4)
      s->s_frac = 0;
  }
}

static int b_port_write(void *c, uint16_t port, uint8_t val) {
  sim *s = (sim *)c;
  uint16_t p = (uint16_t)(port - ALIAS);
  police_io(s, port);
  sim_advance(s);
  if (s->card == ISA8888_CARD_GUS) {
    if (p == 0x343)
      s->g_reg = val;
    else if (p == 0x345 && s->g_reg == 0x41) {
      s->g_ctrl = val;
      if (val & 1) {
        s->g_dma_active = 1;
        s->g_last = s->now;
      }
    }
  } else if (s->card == ISA8888_CARD_SB && p == 0x22C) {
    if (!s->s_in) {
      s->s_cmd = val;
      s->s_have = 0;
      s->s_need = (val == 0x40) ? 1 : (val == 0x48 || val == 0x14) ? 2 : 0;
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

static uint32_t b_dma_buf_size(void *c) { (void)c; return 65536; }

static int b_dma_write(void *c, uint32_t off, const uint8_t *d, uint32_t n) {
  sim *s = (sim *)c;
  if (off + n > sizeof(s->hbuf))
    return -1;
  memcpy(s->hbuf + off, d, n);
  return 0;
}

static int b_arm(void *c, unsigned ch, uint32_t count, uint64_t deadline) {
  sim *s = (sim *)c;
  (void)deadline;
  sim_advance(s);
  s->armed = 1;
  s->arm_ch = ch;
  s->count = count;
  s->pos = 0;
  s->arms++;
  s->g_last = s->now;
  return 0;
}

static int b_finish(void *c, int *gone) {
  sim *s = (sim *)c;
  sim_advance(s);
  if (s->armed && s->card == ISA8888_CARD_SB && !s->s_auto && s->s_playing)
    s->v_early_finish++;
  s->armed = 0;
  s->tc_seen_unfinished = 0;
  s->finishes++;
  *gone = s->finish_gone;
  return 0;
}

static uint64_t b_now(void *c) { return ((sim *)c)->now; }
static void b_sleep(void *c, uint32_t ms) { sim_step((sim *)c, (uint64_t)ms * 1000u); }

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
  if (getenv("ISA8888_TEST_VERBOSE"))
    printf("    [log %d] %s\n", level, msg);
}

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
  memset(&be, 0, sizeof(be));
  be.ctx = s;
  be.port_read = b_port_read;
  be.port_write = b_port_write;
  be.dma_buf_size = b_dma_buf_size;
  be.dma_write = b_dma_write;
  be.ddma_arm_start = b_arm;
  be.ddma_finish = b_finish;
  be.now_us = b_now;
  be.sleep_ms = b_sleep;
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
  return s->v_io_after_tc + s->v_overrun + s->v_early_finish + s->v_bad_port;
}

/* ------------------------------------------------------------------ tests */

static void test_ports(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_GENERIC, "388-38b, 1d0-1d2,330");
  isa8888_stats st;
  printf("port passthrough\n");
  CHECK(br != NULL, "create");
  CHECK(isa8888_owns_port(br, 0x388) && isa8888_owns_port(br, 0x38B), "owns opl");
  CHECK(isa8888_owns_port(br, 0x330) && !isa8888_owns_port(br, 0x331), "single port");
  CHECK(!isa8888_owns_port(br, 0x220), "does not own sb");
  CHECK(isa8888_io_read(br, 0x389) == (uint8_t)(0x389 ^ 0x5A), "read maps to alias");
  CHECK(isa8888_io_read(br, 0x220) == 0xFF, "unmapped reads FF");
  isa8888_io_write(br, 0x388, 0x20);
  isa8888_io_write(br, 0x220, 0x20);
  isa8888_get_stats(br, &st);
  CHECK(st.port_reads == 1 && st.port_writes == 1, "only mapped ports reach hw");
  CHECK(s->v_bad_port == 0, "host ports stay in the alias window");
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

  /* 3. status-port IRQs (voices, timers) come from the tick */
  s->g_irqstat = 0x04;
  isa8888_tick(br);
  CHECK(s->irq_raised == 2 && s->irq_line, "timer IRQ raised from status poll");
  isa8888_tick(br);
  CHECK(s->irq_raised == 2, "not raised twice for the same status");
  s->g_irqstat = 0;
  isa8888_tick(br);
  CHECK(!s->irq_line, "line dropped when status clears");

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

static void test_sb_single(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b");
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

static void test_sb_autoinit(void) {
  sim *s = (sim *)malloc(sizeof(sim));
  isa8888_bridge *br = make(s, ISA8888_CARD_SB, "220-22f,388-38b");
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
  /* stop the way games do: pause, then reset */
  dsp(br, 0xD0);
  CHECK(!s->armed, "pause finishes the channel");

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
  CHECK(s->arms >= 5 && s->arms == s->finishes, "re-armed in segments (%u/%u)", s->arms, s->finishes);
  CHECK(s->s_stall_us < 2000, "card never starved for long");
  CHECK(violations(s) == 0, "rule violations: io_after_tc=%u overrun=%u early=%u",
        s->v_io_after_tc, s->v_overrun, s->v_early_finish);
  isa8888_destroy(br);
  free(s->played);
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

int main(void) {
  test_ports();
  test_gus();
  test_sb_single();
  test_sb_autoinit();
  test_refuse_channel();
  printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
  return failures ? 1 : 0;
}

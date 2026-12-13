/* Simulated SB card behind the bridge's backend interface (see the header).
   No driver, no port I/O: everything here is host memory and the clock. */
#include "isa8888_backend_sim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#include <unistd.h>
#endif

#define SIM_BUF 65536u

typedef struct sim_wav {
  FILE *f;
  uint32_t n, rate;
  /* bytes per rate (up to 4 rates): the header takes the one with the most
     bytes.  It took the first rate: ST3 and Second Reality start with 8000 Hz
     detection probes, so their 20000 Hz music played 2.5 times too slow
     (2026-12-13). */
  uint32_t r_rate[4], r_n[4];
} sim_wav;

typedef struct sim_ctx {
  isa8888_sim_opts o;
  isa8888_sim_stats st;
  uint64_t t0;
#ifdef _WIN32
  LARGE_INTEGER freq;
#endif
  int stopped;
  /* host DMA buffer + DDMA channel */
  uint8_t hbuf[SIM_BUF];
  int armed, ring;
  uint32_t count, pos;
  /* DSP */
  int in_reset;
  uint8_t cmd, args[2], need, have, cmd_open;
  uint8_t q[16];
  unsigned qn, qh;
  uint8_t last_out;
  uint32_t rate, block, left;
  int playing, autoi, irq, req, hold;
  int speaker;                 /* DSP 2.01: off at power-on and after a reset; D1h on, D3h off */
  int speaker_ever;            /* a D1h has come: muted bytes before it are detection transfers */
  int lastw;                   /* the last card access was a write */
  uint8_t last_smp;      /* the last sample played (held while waiting for an ack) */
  uint64_t last, frac, last_stall;
  uint64_t k;            /* bytes taken since the start command */
  int in_mis;
  /* mixer */
  uint8_t mix_idx, mix[256];
  /* OPL, as the PicoGUS opl_pico.c: status 06h | timer flags, recomputed on
     every read; timer 1 at 80 us per tick, timer 2 at 320 us; reg 4 bit 7
     disables both (clears the flags) */
  uint16_t opl_idx[2];
  uint8_t opl_t1, opl_t2;
  int opl_t1on, opl_t2on;
  uint64_t opl_t1end, opl_t2end;
  uint64_t opl_slice, opl_slice10;
  uint64_t opl_clk;      /* OPL time: host time, but at least 4 us per status read (a real ISA read through the
                            driver takes that long; a game timing the 80 us timer with status reads sees it run) */
  uint32_t opl_n1, opl_n10;
  sim_wav wp, wi;
} sim_ctx;

static uint64_t s_now(void *c) {
  sim_ctx *s = (sim_ctx *)c;
#ifdef _WIN32
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return (uint64_t)((double)q.QuadPart * 1000000.0 / (double)s->freq.QuadPart) - s->t0;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u - s->t0;
#endif
}

static void wav_open(sim_wav *w, const char *path) {
  static const uint8_t hdr[44] = {0};
  memset(w, 0, sizeof(*w));
  if (!path || !*path)
    return;
  w->f = fopen(path, "wb");
  if (w->f)
    fwrite(hdr, 1, sizeof(hdr), w->f);
}

static void le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void wav_close(sim_wav *w) {
  uint8_t h[44];
  uint32_t rate = 0, bn = 0;
  unsigned i;
  if (!w->f)
    return;
  for (i = 0; i < 4; ++i)
    if (w->r_n[i] > bn) { bn = w->r_n[i]; rate = w->r_rate[i]; }
  if (!rate)
    rate = 11025u;
  w->rate = rate;
  memcpy(h, "RIFF", 4); le32(h + 4, 36u + w->n); memcpy(h + 8, "WAVEfmt ", 8);
  le32(h + 16, 16); h[20] = 1; h[21] = 0; h[22] = 1; h[23] = 0; /* PCM, mono */
  le32(h + 24, rate); le32(h + 28, rate); h[32] = 1; h[33] = 0; h[34] = 8; h[35] = 0;
  memcpy(h + 36, "data", 4); le32(h + 40, w->n);
  fseek(w->f, 0, SEEK_SET);
  fwrite(h, 1, sizeof(h), w->f);
  fclose(w->f);
  w->f = NULL;
}

static void wav_put(sim_wav *w, uint8_t b, uint32_t rate) {
  unsigned i;
  if (!w->f)
    return;
  for (i = 0; i < 4; ++i)
    if (w->r_rate[i] == rate || !w->r_rate[i]) {
      w->r_rate[i] = rate;
      w->r_n[i]++;
      break;
    }
  fputc(b, w->f);
  w->n++;
}

/* The card on the clock: bytes taken since the last call. */
static void s_advance(sim_ctx *s) {
  uint64_t now = s_now(s), dt = now - s->last, bytes;
  s->last = now;
  if (!s->playing) {
    if (s->req && s->armed) { /* a raised request left by D0h/reset: one more byte */
      if (s->pos >= s->count)
        s->pos = 0;
      s->pos++;
      s->req = 0;
    }
    return;
  }
  s->frac += dt * s->rate * (uint64_t)(1000000 + s->o.ppm);
  bytes = s->frac / 1000000000000ull;
  s->frac %= 1000000000000ull;
  while (bytes--) {
    uint8_t b;
    int ideal;
    if (s->hold && s->irq) {
      s->st.held++;
      wav_put(&s->wp, s->last_smp, s->rate);
      wav_put(&s->wi, s->last_smp, s->rate);
      continue;
    }
    s->hold = 0;
    if (!s->armed) {
      s->st.stalled++;
      continue;
    }
    if (s->pos >= s->count && s->ring)
      s->pos = 0;
    if (s->pos >= s->count) {
      s->st.stalled++;
      continue;
    }
    b = s->hbuf[s->pos++];
    s->last_smp = b;
    s->st.played++;
    if (!s->speaker) {
      if (s->speaker_ever)
        s->st.played_muted++;
      else
        s->st.played_muted_early++; /* before the first D1h: detection/IRQ probes, silent on a real SB too */
    }
    wav_put(&s->wp, b, s->rate);
    ideal = s->o.oracle ? s->o.oracle(s->o.octx, s->k, s->pos - 1u) : -1;
    if (ideal >= 0) {
      s->st.compared++;
      if ((uint8_t)ideal != b) {
        if (!s->st.mismatched)
          s->st.first_mismatch = s->k;
        if (s->o.on_mismatch && !s->in_mis && s->st.mismatch_runs < 12)
          s->o.on_mismatch(s->o.octx, s->k, s->pos - 1, b, ideal);
        s->st.mismatched++;
        if (!s->in_mis)
          s->st.mismatch_runs++;
        s->in_mis = 1;
      } else {
        s->in_mis = 0;
      }
    }
    wav_put(&s->wi, ideal >= 0 ? (uint8_t)ideal : 0x80, s->rate);
    s->k++;
    if (--s->left == 0) {
      s->irq = 1;
      s->st.irqs++;
      if (s->autoi) {
        s->left = s->block;
        s->hold = s->o.ack_wait;
      } else {
        s->playing = 0;
        s->req = 0;
        break;
      }
    }
  }
}

static void q_put(sim_ctx *s, uint8_t b) {
  if (s->qn < sizeof(s->q))
    s->q[(s->qh + s->qn++) % sizeof(s->q)] = b;
}

static uint8_t dsp_args(uint8_t c) {
  switch (c) {
  case 0x10: case 0x38: case 0x40: case 0xE0: case 0xE4: return 1;
  case 0x14: case 0x16: case 0x17: case 0x24: case 0x48: case 0x74: case 0x75:
  case 0x76: case 0x77: case 0x80: return 2;
  default: return 0;
  }
}

static void dsp_start(sim_ctx *s, uint32_t left, int autoi) {
  s->left = left ? left : 1;
  s->autoi = autoi;
  s->playing = 1;
  s->req = 1;
  s->frac = 0;
  s->k = 0;
  s->last = s_now(s);
}

static void dsp_cmd(sim_ctx *s) {
  uint32_t len = ((uint32_t)s->args[0] | ((uint32_t)s->args[1] << 8)) + 1;
  s->st.dsp_cmds++;
  switch (s->cmd) {
  case 0x40: s->rate = 1000000u / (256u - s->args[0]); break;
  case 0x48: s->block = len; break;
  case 0x14: dsp_start(s, len, 0); break;
  case 0x1C: dsp_start(s, s->block, 1); break;
  case 0x91: dsp_start(s, s->block, 0); break;
  case 0x90: dsp_start(s, s->block, 1); break;
  case 0xD1: s->speaker = 1; s->speaker_ever = 1; s->st.speaker_ons++; break;
  case 0xD3: s->speaker = 0; s->st.speaker_offs++; break;
  case 0xD0: s->playing = 0; break;
  case 0xD4: if (s->left) { s->playing = 1; s->req = 1; s->last = s_now(s); } break;
  case 0xDA: s->autoi = 0; break;
  case 0xE0: q_put(s, (uint8_t)~s->args[0]); break;
  case 0xE1: q_put(s, 2); q_put(s, 1); break;
  case 0xD8: q_put(s, 0xFF); break;
  case 0xF2: s->irq = 1; s->st.irqs++; break;
  default: break;
  }
}

static int s_port_read(void *c, uint16_t port, uint8_t *val) {
  sim_ctx *s = (sim_ctx *)c;
  unsigned off = port & 0x0Fu;
  s_advance(s);
  *val = 0xFF;
  if (s->stopped)
    return -1;
  s->lastw = 0;
  if ((port & 0x0F00u) != 0x0200u) { /* anything else: no chip */
    *val = 0x00;
    return 0;
  }
  if (off == 0x0 || off == 0x8) {
    uint64_t now = s_now(s);
    if (now < s->opl_clk) now = s->opl_clk;
    s->opl_clk = now + 4u;
    uint8_t r = (s->o.opl_status_low > 0) ? (uint8_t)((s->o.opl_status_low - 1) & 0x1F) : 0x06;
    if (s->opl_t1on && now > s->opl_t1end) r |= 0xC0;
    if (s->opl_t2on && now > s->opl_t2end) r |= 0xA0;
    s->st.opl_status_reads++;
    *val = r;
    return 0;
  }
  if (off == 0x2) { *val = 0xFF; s->st.opl_status_reads++; return 0; }
  switch (off) {
  case 0x5:
    s->st.mixer_reads++;
    *val = s->mix_idx == 0x82 ? (uint8_t)(s->irq ? 1 : 0) : s->mix[s->mix_idx];
    break;
  case 0xA:
    if (s->qn) {
      s->last_out = s->q[s->qh];
      s->qh = (s->qh + 1) % sizeof(s->q);
      s->qn--;
    }
    *val = s->last_out;
    break;
  case 0xC: *val = 0x7F; break;
  case 0xE: *val = (uint8_t)(s->qn ? 0xFF : 0x7F); s->irq = 0; break;
  case 0x4: *val = s->mix_idx; break;
  default: *val = 0xFF; break;
  }
  return 0;
}

static int s_port_write(void *c, uint16_t port, uint8_t v) {
  sim_ctx *s = (sim_ctx *)c;
  unsigned off = port & 0x0Fu;
  s_advance(s);
  if (s->stopped)
    return -1;
  if (s->playing) {
    s->st.writes_playing++;
    if (s->lastw) s->st.ww_playing++;
  }
  s->lastw = 1;
  if ((port & 0x0F00u) != 0x0200u)
    return 0;
  if (off <= 0x3 || off == 0x8 || off == 0x9) {
    int bank = off == 0x2 || off == 0x3;
    if (!(off & 1)) {
      s->opl_idx[bank] = v;
      s->st.opl_addr_writes++;
    } else {
      uint64_t now = s_now(s);
      unsigned reg = s->opl_idx[bank];
      if (now < s->opl_clk) now = s->opl_clk;
      s->st.opl_data_writes++;
      if (now / 1000u != s->opl_slice) { s->opl_slice = now / 1000u; s->opl_n1 = 0; }
      if (now / 10000u != s->opl_slice10) { s->opl_slice10 = now / 10000u; s->opl_n10 = 0; }
      if (s->opl_n1++ == 0) s->st.opl_ticks++;
      s->opl_n10++;
      if (s->opl_n1 > s->st.opl_max_per_tick) s->st.opl_max_per_tick = s->opl_n1;
      if (s->opl_n10 > s->st.opl_max_per_10ms) s->st.opl_max_per_10ms = s->opl_n10;
      if (!bank && reg >= 2 && reg <= 4) {
        s->st.opl_timer_writes++;
        if (reg == 2) s->opl_t1 = v;
        else if (reg == 3) s->opl_t2 = v;
        else if (v & 0x80) { s->opl_t1on = 0; s->opl_t2on = 0; }
        else {
          if (!(v & 0x40)) { s->opl_t1on = v & 1; if (s->opl_t1on) s->opl_t1end = now + (uint64_t)(0x100u - s->opl_t1) * 80u; }
          if (!(v & 0x20)) { s->opl_t2on = (v >> 1) & 1; if (s->opl_t2on) s->opl_t2end = now + (uint64_t)(0x100u - s->opl_t2) * 320u; }
        }
      }
    }
    return 0;
  }
  switch (off) {
  case 0x4: s->mix_idx = v; break;
  case 0x5: if (s->mix_idx == 0) memset(s->mix, 0, sizeof(s->mix)); else s->mix[s->mix_idx] = v; break;
  case 0x6:
    if (v & 1) {
      /* PicoGUS v4.1.1 sbdsp.cpp 1138-1148: the write of 1 stops the DMA
         (sbdsp_dma_disable: dma_enabled off, the request already raised
         stays until one more DACK), single cycle or auto-init alike; the
         write of 0 brings AAh 100 us later (DSP_Reset_EventHandler). */
      s->in_reset = 1;
      s->playing = 0; /* a raised request stays (served by a live channel) */
      s->autoi = 0;
    } else if (s->in_reset) {
      s->in_reset = 0;
      s->st.resets++;
      s->playing = 0;
      s->speaker = 0; /* PicoGUS DSP_Reset_EventHandler: speaker_on = (major >= 4) */
      s->autoi = 0;
      s->left = 0;
      s->cmd_open = 0;
      s->qn = s->qh = 0;
      q_put(s, 0xAA);
    }
    break;
  case 0xC:
    if (!s->cmd_open) {
      s->cmd = v;
      s->need = dsp_args(v);
      s->have = 0;
      s->cmd_open = 1;
    } else if (s->have < 2) {
      s->args[s->have++] = v;
    }
    if (s->cmd_open && s->have >= s->need) {
      s->cmd_open = 0;
      dsp_cmd(s);
    }
    break;
  default: break;
  }
  return 0;
}

static uint32_t s_buf_size(void *c) { (void)c; return SIM_BUF; }

static int s_dma_write(void *c, uint32_t off, const uint8_t *d, uint32_t n) {
  sim_ctx *s = (sim_ctx *)c;
  if (s->stopped || off + n > SIM_BUF)
    return -1;
  s_advance(s); /* bytes the card took before this write saw the old data */
  memcpy(s->hbuf + off, d, n);
  s->st.dma_writes++;
  s->st.dma_write_bytes += n;
  return 0;
}

static int s_arm(void *c, unsigned ch, uint32_t count, uint64_t deadline) {
  sim_ctx *s = (sim_ctx *)c;
  (void)ch; (void)deadline;
  if (s->stopped || count == 0 || count > SIM_BUF)
    return -1;
  s_advance(s);
  s->armed = 1;
  s->ring = 0;
  s->count = count;
  s->pos = 0;
  return 0;
}

static int s_arm_ring(void *c, unsigned ch, uint32_t count) {
  sim_ctx *s = (sim_ctx *)c;
  int rc = s_arm(c, ch, count, 0);
  if (rc == 0)
    s->ring = 1;
  return rc;
}

static int s_finish(void *c, int *gone) {
  sim_ctx *s = (sim_ctx *)c;
  *gone = 0;
  if (s->stopped)
    return -1;
  s_advance(s); /* serves a request left raised by D0h/reset while the channel is live */
  if (s->playing || s->req)
    s->st.finish_asking++;
  s->armed = 0;
  s->ring = 0;
  return 0;
}

static void s_sleep(void *c, uint32_t ms) {
  (void)c;
#ifdef _WIN32
  Sleep(ms);
#else
  usleep(ms * 1000u);
#endif
}

static void s_spin(void *c, uint32_t us) {
  uint64_t end = s_now(c) + us;
  while (s_now(c) < end) {
  }
}

static void s_stop_all(void *c) { ((sim_ctx *)c)->stopped = 1; }

int isa8888_sim_open(isa8888_backend *be, const isa8888_sim_opts *o) {
  sim_ctx *s = (sim_ctx *)calloc(1, sizeof(sim_ctx));
  if (!s)
    return -1;
  if (o)
    s->o = *o;
#ifdef _WIN32
  QueryPerformanceFrequency(&s->freq);
#endif
  s->t0 = 0;
  s->t0 = s_now(s);
  s->last = 0;
  s->rate = 11025;
  s->last_out = 0xFF;
  s->last_smp = 0x80;
  memset(s->hbuf, 0x80, sizeof(s->hbuf));
  wav_open(&s->wp, s->o.wav_played);
  wav_open(&s->wi, s->o.wav_ideal);
  memset(be, 0, sizeof(*be));
  be->ctx = s;
  be->port_read = s_port_read;
  be->port_write = s_port_write;
  be->dma_buf_size = s_buf_size;
  be->dma_write = s_dma_write;
  be->ddma_arm_start = s_arm;
  be->ddma_arm_ring = s_arm_ring;
  be->ddma_finish = s_finish;
  be->now_us = s_now;
  be->sleep_ms = s_sleep;
  be->spin_us = s_spin;
  be->stop_all = s_stop_all;
  return 0;
}

void isa8888_sim_get_stats(const isa8888_backend *be, isa8888_sim_stats *st) {
  const sim_ctx *s = be ? (const sim_ctx *)be->ctx : NULL;
  if (s)
    *st = s->st;
  else
    memset(st, 0, sizeof(*st));
}

void isa8888_sim_close(isa8888_backend *be) {
  sim_ctx *s = be ? (sim_ctx *)be->ctx : NULL;
  if (!s)
    return;
  wav_close(&s->wp);
  wav_close(&s->wi);
  free(s);
  be->ctx = NULL;
}

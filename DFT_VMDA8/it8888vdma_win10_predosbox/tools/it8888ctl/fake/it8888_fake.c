/* Simulated IT8888 + PicoGUS SB for it8888ctl_fake (see it8888_fake.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <windows.h>
#include "../public.h"
#include "isa8888_backend_sim.h"
#include "it8888_fake.h"
#undef DeviceIoControl

static isa8888_backend g_be;
static int g_open;
static double g_slow_ms = -1.0;
static LARGE_INTEGER g_qpf, g_t0;

static double fk_ms(void) {
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return (double)(t.QuadPart - g_t0.QuadPart) * 1000.0 / (double)g_qpf.QuadPart;
}

static void fk_slow(void) {
  if (g_slow_ms >= 0.0 && fk_ms() >= g_slow_ms) {
    g_slow_ms = -1.0;
    Sleep(45);
  }
}

HANDLE fake_open(void) {
  isa8888_sim_opts o;
  const char *e = getenv("IT8888_FAKE_SLOW_MS");
  if (!g_open) {
    memset(&o, 0, sizeof(o));
    o.ppm = -932;
    o.ack_wait = getenv("IT8888_FAKE_ACKWAIT") && *getenv("IT8888_FAKE_ACKWAIT") == '1';
    if (isa8888_sim_open(&g_be, &o) != 0)
      return INVALID_HANDLE_VALUE;
    QueryPerformanceFrequency(&g_qpf);
    QueryPerformanceCounter(&g_t0);
    if (e && *e)
      g_slow_ms = atof(e);
    g_open = 1;
    fprintf(stderr, "it8888ctl_fake: SIMULATED IT8888 + PicoGUS SB (no driver, no hardware)%s%s\n",
            g_slow_ms >= 0.0 ? "; one slow card access injected" : "",
            o.ack_wait ? "; the card holds each block until its IRQ is acknowledged" : "");
  }
  return (HANDLE)(intptr_t)0x8888;
}

/* ---- Part E mirror (FIX_PLACEMENT_AUDIT.md): the driver's rule 6 watch and
   slow stop, so dry runs see the same counters, refusals and errors.  Per
   process (the real driver keeps them until it restarts).  Hooks for dry runs:
   ISA8888_FAKE_RULE6_MODE=0|1|2 (off, count, refuse), ISA8888_FAKE_SLOW_MODE=0|1
   (record, latch); IT8888_FAKE_SLOW_MS / IT8888_FAKE_WEDGED make the slow
   accesses. ---- */
static IT8888_SAFETY g_sf;
static int g_sf_init, g_latched, g_r6_pend, g_armed;
static uint16_t g_r6_wport;
static double g_r6_gap_until;

static void sf_init(void) {
  if (g_sf_init) return;
  g_sf_init = 1;
  memset(&g_sf, 0, sizeof(g_sf));
  g_sf.Version = IT8888_SAFETY_VERSION;
  g_sf.Rule6Mode = IT8888_RULE6_COUNT;
  g_sf.Rule6GapUs = IT8888_RULE6_GAP_US_DEFAULT;
  g_sf.SlowMode = IT8888_SLOW_RECORD;
  g_sf.SlowUs = IT8888_SLOW_US_DEFAULT;
  if (getenv("ISA8888_FAKE_RULE6_MODE")) g_sf.Rule6Mode = (uint32_t)atoi(getenv("ISA8888_FAKE_RULE6_MODE"));
  if (getenv("ISA8888_FAKE_SLOW_MODE")) g_sf.SlowMode = (uint32_t)atoi(getenv("ISA8888_FAKE_SLOW_MODE"));
}
static int fk_host_only(DWORD code) {
  switch (code) {
  case IOCTL_IT8888_GET_FEATURES: case IOCTL_IT8888_GET_STATE: case IOCTL_IT8888_GET_SAFETY:
  case IOCTL_IT8888_SET_SAFETY: case IOCTL_IT8888_IRQ_STATUS: case IOCTL_IT8888_IRQ_ACK:
  case IOCTL_IT8888_WAIT_IRQ: case IOCTL_IT8888_TRACE_GET: case IOCTL_IT8888_TRACE_CLEAR:
  case IOCTL_IT8888_DMA_ALLOC: case IOCTL_IT8888_DMA_FREE: case IOCTL_IT8888_DMA_INFO:
  case IOCTL_IT8888_DMA_FILL: case IOCTL_IT8888_DMA_WRITE: case IOCTL_IT8888_DMA_DUMP:
  case IOCTL_IT8888_DMA_CHECK: case IOCTL_IT8888_8237_RESET: case IOCTL_IT8888_8237_OUT:
  case IOCTL_IT8888_8237_IN: case IOCTL_IT8888_8237_SNAPSHOT: case IOCTL_IT8888_8237_PREPARE:
    return 1;
  default:
    return 0;
  }
}
/* one timed access, as It8888AccEnd */
static void fk_acc(double t0, uint8_t kind, uint16_t where) {
  double d = (fk_ms() - t0) * 1000.0;
  uint32_t us = d < 0 ? 0u : (uint32_t)d;
  g_sf.Accesses++;
  if (us > g_sf.MaxUs) { g_sf.MaxUs = us; g_sf.MaxWhere = where; g_sf.MaxKind = kind; }
  if (us >= g_sf.SlowUs) {
    g_sf.SlowCount++; g_sf.SlowLastUs = us; g_sf.SlowLastWhere = where; g_sf.SlowLastKind = kind;
    if (g_sf.SlowMode == IT8888_SLOW_LATCH && !g_latched) { g_latched = 1; g_sf.LatchCount++; }
  }
}
static void fk_r6_note(uint16_t port, int write) {
  if (port >= 0x8380 && port <= 0x83FF) return;
  if (write) { g_r6_pend = 1; g_r6_wport = port; }
  else if (g_r6_pend) { g_r6_pend = 0; g_r6_gap_until = fk_ms() + g_sf.Rule6GapUs / 1000.0; }
}
/* as It8888Rule6Check: 0 = refuse */
static int fk_r6_check(DWORD code) {
  int no_read, short_gap;
  if (g_sf.Rule6Mode == IT8888_RULE6_OFF) return 1;
  if (code == IOCTL_IT8888_DDMA_FINISH || (code == IOCTL_IT8888_CFG_READ && g_armed)) {
    if (g_r6_pend) g_sf.Rule6FinishPending++;
    return 1;
  }
  if (code == IOCTL_IT8888_PORT_READ || code == IOCTL_IT8888_PORT_WRITE || code == IOCTL_IT8888_PORT_BATCH ||
      fk_host_only(code))
    return 1;
  g_sf.Rule6Checks++;
  no_read = g_r6_pend;
  short_gap = !no_read && g_r6_gap_until > 0.0 && fk_ms() < g_r6_gap_until;
  if (!no_read && !short_gap) return 1;
  if (no_read) g_sf.Rule6NoRead++; else g_sf.Rule6ShortGap++;
  g_sf.Rule6LastPort = g_r6_wport;
  g_sf.Rule6LastFunction = (uint16_t)((code >> 2) & 0xFFFu);
  fprintf(stderr, "it8888ctl_fake: driver rule 6: IOCTL function %03X %s after the card write to %04X%s\n",
          (unsigned)((code >> 2) & 0xFFFu), no_read ? "with no card read" : "less than the gap after the card read",
          (unsigned)g_r6_wport, g_sf.Rule6Mode == IT8888_RULE6_REFUSE ? ": REFUSED (1237)" : ": counted");
  if (g_sf.Rule6Mode == IT8888_RULE6_REFUSE) { g_sf.Rule6Refused++; return 0; }
  g_r6_pend = 0; g_r6_gap_until = 0.0;
  return 1;
}
/* the driver's settle read before a DDMA-window burst (the gate): 0 = stop */
static int fk_gate(void) {
  double t0 = fk_ms();
  if (getenv("IT8888_FAKE_WEDGED") && *getenv("IT8888_FAKE_WEDGED") == '1') Sleep(45);
  fk_acc(t0, IT8888_ACC_CFG_READ, 0);
  if ((fk_ms() - t0) * 1000.0 >= g_sf.SlowUs) {
    g_sf.GateStops++;
    if (g_sf.SlowMode == IT8888_SLOW_LATCH) {
      fprintf(stderr, "it8888ctl_fake: driver gate: the settle read was slow: stopped before the DDMA window (121)\n");
      return 0;
    }
  }
  return 1;
}

static uint32_t fk_cfg(uint16_t off) {
  switch (off) {
  case 0x00: return 0x88881283u;
  case 0x04: return 0x02000007u;
  case 0x40: return 0x83918381u;
  case 0x44: return 0x83B183A1u;
  case 0x48: return 0x83D30000u;
  case 0x4C: return 0x83F383E3u;
  case 0x50: return 0x01FFF023u;
  case 0x54: return 0x8C003F3Fu;
  case 0x58: return 0xE4000220u;
  case 0x5C: return 0xE3008340u;
  case 0x60: return 0xE4008220u;
  default: return 0;
  }
}

BOOL fake_DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD inb, LPVOID out, DWORD outb,
                          LPDWORD ret, LPOVERLAPPED ov) {
  DWORD n = 0;
  (void)ov;
  if (h != (HANDLE)(intptr_t)0x8888 || !g_open) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  /* in and out are often the same buffer (METHOD_BUFFERED): read the input
     first, then clear the output */
  uint8_t inb_copy[256];   /* IT8888_SAFETY is over 64 bytes */
  if (in && inb && inb <= sizeof(inb_copy)) {
    memcpy(inb_copy, in, inb);
    in = inb_copy;
  }
  if (out && outb && (code != IOCTL_IT8888_DMA_WRITE))
    memset(out, 0, outb);
  sf_init();
  if (g_latched && !fk_host_only(code)) {
    g_sf.SlowRefused++;
    SetLastError(ERROR_SEM_TIMEOUT);   /* the driver's STATUS_IO_TIMEOUT */
    return FALSE;
  }
  if (!fk_r6_check(code)) {
    SetLastError(ERROR_RETRY);         /* the driver's STATUS_RETRY */
    return FALSE;
  }
  switch (code) {
  case IOCTL_IT8888_GET_SAFETY:
    if (outb >= sizeof(IT8888_SAFETY)) {
      IT8888_SAFETY *o = (IT8888_SAFETY *)out;
      *o = g_sf;
      o->Flags = (g_latched ? IT8888_SAFETY_F_LATCHED : 0u) | (g_r6_pend ? IT8888_SAFETY_F_RULE6_PENDING : 0u);
      n = sizeof(*o);
    }
    break;
  case IOCTL_IT8888_SET_SAFETY:
    if (in && inb >= sizeof(IT8888_SAFETY) && outb >= sizeof(IT8888_SAFETY)) {
      IT8888_SAFETY q = *(IT8888_SAFETY *)in, *o = (IT8888_SAFETY *)out;
      uint32_t f = q.Flags;
      if (q.Version != IT8888_SAFETY_VERSION || (f & ~0x3Fu) ||
          ((f & IT8888_SAFETY_SET_RULE6_MODE) && q.Rule6Mode > IT8888_RULE6_REFUSE) ||
          ((f & IT8888_SAFETY_SET_RULE6_GAP) && q.Rule6GapUs > IT8888_RULE6_GAP_US_MAX) ||
          ((f & IT8888_SAFETY_SET_SLOW_MODE) && q.SlowMode > IT8888_SLOW_LATCH) ||
          ((f & IT8888_SAFETY_SET_SLOW_US) && (q.SlowUs < IT8888_SLOW_US_MIN || q.SlowUs > IT8888_SLOW_US_MAX))) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
      }
      if (f & IT8888_SAFETY_CLEAR_COUNTS) {
        size_t off = offsetof(IT8888_SAFETY, Rule6Checks);
        memset((uint8_t *)&g_sf + off, 0, sizeof(g_sf) - off);
      }
      if (f & IT8888_SAFETY_SET_RULE6_MODE) { g_sf.Rule6Mode = q.Rule6Mode; g_r6_pend = 0; g_r6_gap_until = 0.0; }
      if (f & IT8888_SAFETY_SET_RULE6_GAP) g_sf.Rule6GapUs = q.Rule6GapUs;
      if (f & IT8888_SAFETY_SET_SLOW_MODE) g_sf.SlowMode = q.SlowMode;
      if (f & IT8888_SAFETY_SET_SLOW_US) g_sf.SlowUs = q.SlowUs;
      if (f & IT8888_SAFETY_CLEAR_LATCH) g_latched = 0;
      *o = g_sf;
      o->Flags = (g_latched ? IT8888_SAFETY_F_LATCHED : 0u) | (g_r6_pend ? IT8888_SAFETY_F_RULE6_PENDING : 0u);
      n = sizeof(*o);
    }
    break;
  case IOCTL_IT8888_GET_FEATURES:
    /* 0x7F0: the 2026-12-14 driver safety bits (public.h IT8888_FEATURE_SINGLE_OWNER..NO_FREE_ARMED), mirrored only;
       0x1800: Part E (RULE6_WATCH, SLOW_LATCH), mirrored above */
    if (outb >= 4) { *(uint32_t *)out = 0x0Fu | 0x7F0u | 0x1800u; n = 4; }
    break;
  case IOCTL_IT8888_GET_STATE:   /* 2026-12-14: as the safety driver, idle and owned by the caller */
    if (outb >= sizeof(IT8888_STATE)) {
      IT8888_STATE *st = (IT8888_STATE *)out;
      st->Version = IT8888_STATE_VERSION;
      st->Features = 0x0Fu | 0x7F0u | 0x1800u;
      st->Flags = IT8888_STATE_OWNED | IT8888_STATE_CALLER_IS_OWNER;
      st->OwnerProcessId = (uint32_t)GetCurrentProcessId();
      st->ChannelAllowMask = 0x0Au;
      /* test hooks: another owner, or an abandoned arm (dry runs only) */
      if (getenv("ISA8888_FAKE_OTHER_OWNER")) {
        st->Flags = IT8888_STATE_OWNED;
        st->OwnerProcessId = (uint32_t)atoi(getenv("ISA8888_FAKE_OTHER_OWNER"));
      }
      if (getenv("ISA8888_FAKE_ABANDONED")) {
        st->Flags |= IT8888_STATE_ABANDONED;
        st->AbandonedChannel = 1; st->AbandonedFlags = 0x4005u; st->AbandonCount = 1;
        st->AbandonedProcessId = (uint32_t)atoi(getenv("ISA8888_FAKE_ABANDONED"));
      }
      if (g_latched) st->Flags |= IT8888_STATE_SLOW_LATCHED;
      if (g_r6_pend) st->Flags |= IT8888_STATE_RULE6_PENDING;
      n = sizeof(IT8888_STATE);
    }
    break;
  case IOCTL_IT8888_GET_INFO:
    if (outb >= sizeof(IT8888_INFO)) {
      IT8888_INFO *i = (IT8888_INFO *)out;
      i->VendorId = 0x1283; i->DeviceId = 0x8888; i->Started = 1;
      i->PciCommandStatus = fk_cfg(0x04);
      i->Cfg40 = fk_cfg(0x40); i->Cfg44 = fk_cfg(0x44); i->Cfg48 = fk_cfg(0x48);
      i->Cfg4C = fk_cfg(0x4C); i->Cfg50 = fk_cfg(0x50); i->Cfg54 = fk_cfg(0x54);
      i->DdmaBase[0] = 0x8380; i->DdmaBase[1] = 0x8390; i->DdmaBase[2] = 0x83A0; i->DdmaBase[3] = 0x83B0;
      i->DmaLogicalAddress = 0x00A00000u; i->DmaSize = 65536;
      n = sizeof(IT8888_INFO);
    }
    break;
  case IOCTL_IT8888_CFG_READ:
    if (in && inb >= sizeof(IT8888_CFG_ACCESS) && outb >= sizeof(IT8888_CFG_ACCESS)) {
      IT8888_CFG_ACCESS a = *(IT8888_CFG_ACCESS *)in;
      double t0 = fk_ms();
      a.Value = fk_cfg(a.Offset);
      if (getenv("IT8888_FAKE_WEDGED") && *getenv("IT8888_FAKE_WEDGED") == '1') {
        Sleep(45);                 /* a wedged bridge: every config read times out after ~45 ms, all ones */
        a.Value = 0xFFFFFFFFu;
      }
      fk_acc(t0, IT8888_ACC_CFG_READ, a.Offset);
      if (g_armed && a.Value != 0xFFFFFFFFu) { g_r6_pend = 0; g_r6_gap_until = 0.0; }  /* a gate read that answered */
      *(IT8888_CFG_ACCESS *)out = a;
      n = sizeof(a);
    }
    break;
  case IOCTL_IT8888_DMA_INFO:
    if (outb >= sizeof(IT8888_DMA_INFO)) {
      IT8888_DMA_INFO *d = (IT8888_DMA_INFO *)out;
      d->BufferId = 1; d->Size = 65536; d->LogicalAddress = 0x00A00000u;
      n = sizeof(*d);
    }
    break;
  case IOCTL_IT8888_PORT_READ:
    if (in && inb >= sizeof(IT8888_PORT_ACCESS) && outb >= sizeof(IT8888_PORT_ACCESS)) {
      IT8888_PORT_ACCESS a = *(IT8888_PORT_ACCESS *)in;
      uint8_t v = 0;
      double t0 = fk_ms();
      if (a.Port >= 0x8380 && a.Port <= 0x83FF) v = 0; /* the IT8888's DDMA registers */
      else { fk_slow(); g_be.port_read(g_be.ctx, a.Port, &v); }
      fk_acc(t0, IT8888_ACC_PORT_READ, a.Port);
      fk_r6_note(a.Port, 0);
      a.Value = v;
      *(IT8888_PORT_ACCESS *)out = a;
      n = sizeof(a);
    }
    break;
  case IOCTL_IT8888_PORT_WRITE:
    if (in && inb >= sizeof(IT8888_PORT_ACCESS)) {
      IT8888_PORT_ACCESS a = *(IT8888_PORT_ACCESS *)in;
      double t0 = fk_ms();
      if (!(a.Port >= 0x8380 && a.Port <= 0x83FF)) { fk_slow(); g_be.port_write(g_be.ctx, a.Port, (uint8_t)a.Value); }
      fk_acc(t0, IT8888_ACC_PORT_WRITE, a.Port);
      fk_r6_note(a.Port, 1);
    }
    break;
  case IOCTL_IT8888_DMA_WRITE:
    if (in && inb >= 8) {
      const IT8888_DMA_WRITE *w = (const IT8888_DMA_WRITE *)in;
      if (w->Count > IT8888_DMA_WRITE_MAX || g_be.dma_write(g_be.ctx, w->Offset, w->Data, w->Count) != 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
      }
    }
    break;
  case IOCTL_IT8888_DDMA_ARM:
    if (in && inb >= sizeof(IT8888_DDMA_REQUEST)) {
      const IT8888_DDMA_REQUEST *q = (const IT8888_DDMA_REQUEST *)in;
      if (!fk_gate()) { SetLastError(ERROR_SEM_TIMEOUT); return FALSE; }
      int rc = (q->Flags & IT8888_DDMA_FLAG_AUTOINIT) ? g_be.ddma_arm_ring(g_be.ctx, q->Channel, q->Count)
                                                      : g_be.ddma_arm_start(g_be.ctx, q->Channel, q->Count, 0);
      if (rc) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
      g_armed = 1;
    }
    break;
  case IOCTL_IT8888_DDMA_FINISH: {
    int gone = 0;
    isa8888_sim_stats st0, st1;
    if (!fk_gate()) { SetLastError(ERROR_SEM_TIMEOUT); return FALSE; }   /* channel left as it is */
    g_armed = 0;
    if (fk_cfg(0x04) != 0xFFFFFFFFu) { g_r6_pend = 0; g_r6_gap_until = 0.0; }
    isa8888_sim_get_stats(&g_be, &st0);
    g_be.ddma_finish(g_be.ctx, &gone);
    isa8888_sim_get_stats(&g_be, &st1);
    fprintf(stderr, "it8888ctl_fake: DDMA_FINISH: %s\n", st1.finish_asking != st0.finish_asking
            ? "the card was STILL ASKING (playing, or a request raised by D0h/reset not yet served): a stranded DREQ on the real card"
            : "the card was not asking (any request left by D0h/reset was served by the live channel first)");
    if (out && outb >= sizeof(IT8888_DDMA_FINISH_RESULT)) {
      IT8888_DDMA_FINISH_RESULT *f = (IT8888_DDMA_FINISH_RESULT *)out;
      f->WasArmed = 1; f->Channel = 1; f->Base = 0x8390; f->CfgCmdStatus = fk_cfg(0x04);
      n = sizeof(*f);
    }
    break;
  }
  default: /* every other call: succeeds, zeroed output */
    n = outb;
    break;
  }
  if (ret)
    *ret = n;
  return TRUE;
}

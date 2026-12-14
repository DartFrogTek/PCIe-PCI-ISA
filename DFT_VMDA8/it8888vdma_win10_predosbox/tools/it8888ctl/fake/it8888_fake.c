/* Simulated IT8888 + PicoGUS SB for it8888ctl_fake (see it8888_fake.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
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
  uint8_t inb_copy[64];
  if (in && inb && inb <= sizeof(inb_copy)) {
    memcpy(inb_copy, in, inb);
    in = inb_copy;
  }
  if (out && outb && (code != IOCTL_IT8888_DMA_WRITE))
    memset(out, 0, outb);
  switch (code) {
  case IOCTL_IT8888_GET_FEATURES:
    /* 0x7F0: the 2026-12-14 driver safety bits (public.h IT8888_FEATURE_SINGLE_OWNER..NO_FREE_ARMED), mirrored only */
    if (outb >= 4) { *(uint32_t *)out = 0x0Fu | 0x7F0u; n = 4; }
    break;
  case IOCTL_IT8888_GET_STATE:   /* 2026-12-14: as the safety driver, idle and owned by the caller */
    if (outb >= sizeof(IT8888_STATE)) {
      IT8888_STATE *st = (IT8888_STATE *)out;
      st->Version = IT8888_STATE_VERSION;
      st->Features = 0x0Fu | 0x7F0u;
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
      a.Value = fk_cfg(a.Offset);
      if (getenv("IT8888_FAKE_WEDGED") && *getenv("IT8888_FAKE_WEDGED") == '1') {
        Sleep(45);                 /* a wedged bridge: every config read times out after ~45 ms, all ones */
        a.Value = 0xFFFFFFFFu;
      }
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
      if (a.Port >= 0x8380 && a.Port <= 0x83FF) v = 0; /* the IT8888's DDMA registers */
      else { fk_slow(); g_be.port_read(g_be.ctx, a.Port, &v); }
      a.Value = v;
      *(IT8888_PORT_ACCESS *)out = a;
      n = sizeof(a);
    }
    break;
  case IOCTL_IT8888_PORT_WRITE:
    if (in && inb >= sizeof(IT8888_PORT_ACCESS)) {
      IT8888_PORT_ACCESS a = *(IT8888_PORT_ACCESS *)in;
      if (!(a.Port >= 0x8380 && a.Port <= 0x83FF)) { fk_slow(); g_be.port_write(g_be.ctx, a.Port, (uint8_t)a.Value); }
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
      int rc = (q->Flags & IT8888_DDMA_FLAG_AUTOINIT) ? g_be.ddma_arm_ring(g_be.ctx, q->Channel, q->Count)
                                                      : g_be.ddma_arm_start(g_be.ctx, q->Channel, q->Count, 0);
      if (rc) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    }
    break;
  case IOCTL_IT8888_DDMA_FINISH: {
    int gone = 0;
    isa8888_sim_stats st0, st1;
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

/*
 * Real-hardware backend: DeviceIoControl on \\.\IT8888VDMA (it8888vdma.sys).
 *
 * It uses only IOCTLs the driver already has, in exactly the order
 * it8888ctl's gus-ddma-tone-test uses them:
 *   DMA_WRITE -> DDMA_ARM (MASTER_CLEAR | UNMASK | NO_CFG_INIT, RAM->ISA)
 *   -> DDMA_START -> ... -> DDMA_FINISH
 *
 * One extra piece: a watchdog thread.  The core finishes transfers from the
 * emulator's tick, and an emulator can stall (pause, menu, debugger, a slow
 * disk).  A channel left unmasked past its terminal count is the documented
 * freeze hazard, so if the core misses its deadline the watchdog issues the
 * finish itself.  The driver's queue is sequential, so this is safe against
 * the emulator thread's own IOCTLs.
 */
#include "isa8888_backend_win32.h"

/* ISA8888_NO_DRIVER: the simulator-only DOSBox-X build.  None of the driver
   code below is compiled: no device name, no CreateFile, no IOCTL. */
#if defined(_WIN32) && !defined(ISA8888_NO_DRIVER)

#include "it8888_public.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct win32_ctx {
  HANDLE dev;
  CRITICAL_SECTION lock; /* armed / deadline, and arm+finish ordering */
  HANDLE wd_thread;
  HANDLE wd_stop;
  int armed;
  uint64_t deadline_us;
  volatile LONG wd_fired;
  LARGE_INTEGER qpf;
  uint32_t buf_size;
  IT8888_DMA_WRITE *wr;
  IT8888_DDMA_FINISH_RESULT last_finish; /* what the driver saw at the last finish */
  uint8_t *batch;                        /* IOCTL_IT8888_PORT_BATCH buffer */
  uint16_t ddma_base[8];                 /* DDMA slave window per channel (GET_INFO) */
  int no_config;                         /* isa8888_win32_open_no_config: never a config cycle */
  /* Rule 6 (SB, 2026-12-12): no IOCTL that makes the driver do a config cycle
     or a DDMA-window access may be the next bus cycle after a card write.
     The bridge core already reads base+0Ch before its own DDMA calls; this
     catches the watchdog's and close's finishes, and anything else. */
  CRITICAL_SECTION io_lock;              /* guard read + IOCTL as one unit */
  uint16_t g_port;                       /* guard read port (host), 0 = off (GUS) */
  int g_wpend;                           /* the last card access was a write */
  int g_block;                           /* a guard read failed or was slow */
  volatile LONG g_gates;
  volatile LONG g_reads, g_blocks;
  int ring_via_driver;                   /* isa8888_win32_set_ring_via_driver, default 0 */
  int ring_last;                         /* last ring arm: 0 none, 1 port path, 2 driver flag */
} win32_ctx;

static BOOL raw_ioctl(win32_ctx *c, DWORD code, void *in, DWORD inb, void *out,
                      DWORD outb) {
  DWORD r = 0;
  return DeviceIoControl(c->dev, code, in, inb, out, outb, &r, NULL);
}

static double qpc_ms(win32_ctx *c, LARGE_INTEGER a, LARGE_INTEGER b) {
  return (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)c->qpf.QuadPart;
}

static BOOL dev_ioctl(win32_ctx *c, DWORD code, void *in, DWORD inb, void *out,
                      DWORD outb) {
  BOOL ok;
  LARGE_INTEGER t0, t1;
  if (!c->g_port)
    return raw_ioctl(c, code, in, inb, out, outb);
  EnterCriticalSection(&c->io_lock);
  if (c->g_block) {
    LeaveCriticalSection(&c->io_lock);
    SetLastError(ERROR_IO_DEVICE);
    return FALSE;
  }
  switch (code) {
  case IOCTL_IT8888_PORT_WRITE:
  case IOCTL_IT8888_PORT_BATCH:
    ok = raw_ioctl(c, code, in, inb, out, outb);
    /* A write to the IT8888's own DDMA registers (the ring arm's 839Bh mode
       write) is not a card write: stage 7 (21:16) wrote 839Bh and sent
       DDMA_START 4.5 ms later with no guard read between. */
    if (!(code == IOCTL_IT8888_PORT_WRITE && in && inb >= sizeof(IT8888_PORT_ACCESS) &&
          ((const IT8888_PORT_ACCESS *)in)->Port >= 0x8380 &&
          ((const IT8888_PORT_ACCESS *)in)->Port <= 0x83FF))
      c->g_wpend = 1;
    break;
  case IOCTL_IT8888_PORT_READ:
    QueryPerformanceCounter(&t0);
    ok = raw_ioctl(c, code, in, inb, out, outb);
    QueryPerformanceCounter(&t1);
    if (c->g_wpend && (!ok || qpc_ms(c, t0, t1) >= 20.0)) {
      c->g_block = 1;
      InterlockedIncrement(&c->g_blocks);
    } else if (ok) {
      c->g_wpend = 0;
    }
    break;
  case IOCTL_IT8888_DMA_ALLOC: case IOCTL_IT8888_DMA_FREE: case IOCTL_IT8888_DMA_INFO:
  case IOCTL_IT8888_DMA_FILL: case IOCTL_IT8888_DMA_DUMP: case IOCTL_IT8888_DMA_WRITE:
  case IOCTL_IT8888_DMA_CHECK: case IOCTL_IT8888_IRQ_STATUS: case IOCTL_IT8888_WAIT_IRQ:
  case IOCTL_IT8888_TRACE_GET: case IOCTL_IT8888_TRACE_CLEAR: case IOCTL_IT8888_GET_FEATURES:
    ok = raw_ioctl(c, code, in, inb, out, outb); /* host memory / driver state only */
    break;
  default:
    /* No guard read before a FINISH (rule 2: nothing between a block end and
       its finish); the gate below still runs. */
    if (c->g_wpend && code != IOCTL_IT8888_DDMA_FINISH) {
      IT8888_PORT_ACCESS a;
      BOOL gok;
      memset(&a, 0, sizeof(a));
      a.Port = c->g_port;
      a.Width = 1;
      QueryPerformanceCounter(&t0);
      gok = raw_ioctl(c, IOCTL_IT8888_PORT_READ, &a, sizeof(a), &a, sizeof(a));
      QueryPerformanceCounter(&t1);
      InterlockedIncrement(&c->g_reads);
      if (!gok || qpc_ms(c, t0, t1) >= 20.0) {
        c->g_block = 1;
        InterlockedIncrement(&c->g_blocks);
        LeaveCriticalSection(&c->io_lock);
        SetLastError(ERROR_IO_DEVICE);
        return FALSE;
      }
      c->g_wpend = 0;
      /* 2026-12-13: a config cycle 4.5 ms after the guard read still wedged;
         every clean case had 12-20 ms.  Stay off the bus 10 ms. */
      {
        LARGE_INTEGER t2;
        do { QueryPerformanceCounter(&t2); } while (qpc_ms(c, t1, t2) < 10.0);
      }
    }
    if (code == IOCTL_IT8888_DDMA_ARM || code == IOCTL_IT8888_DDMA_FINISH) {
      /* Finish/arm gate (2026-12-12 19:51 froze in a FINISH): one timed raw
         config read first.  A slow or refused one means the IT8888 is wedged,
         and the driver's ARM/FINISH chain (settle read, window writes, config
         retries) is what freezes the PC: refuse it and every later IOCTL. */
      IT8888_CFG_ACCESS ca;
      BOOL gok;
      memset(&ca, 0, sizeof(ca));
      ca.Offset = 0;
      ca.Width = 4;
      ca.Reserved = IT8888_CFG_FLAG_RAW;
      QueryPerformanceCounter(&t0);
      gok = raw_ioctl(c, IOCTL_IT8888_CFG_READ, &ca, sizeof(ca), &ca, sizeof(ca));
      QueryPerformanceCounter(&t1);
      InterlockedIncrement(&c->g_gates);
      if (!gok || qpc_ms(c, t0, t1) >= 20.0) {
        c->g_block = 1;
        InterlockedIncrement(&c->g_blocks);
        LeaveCriticalSection(&c->io_lock);
        SetLastError(ERROR_IO_DEVICE);
        return FALSE;
      }
      c->g_wpend = 0; /* a config cycle answered since the last write */
    }
    ok = raw_ioctl(c, code, in, inb, out, outb);
    break;
  }
  LeaveCriticalSection(&c->io_lock);
  return ok;
}

static uint64_t w_now_us(void *ctx) {
  win32_ctx *c = (win32_ctx *)ctx;
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return (uint64_t)((t.QuadPart / c->qpf.QuadPart) * 1000000ll +
                    ((t.QuadPart % c->qpf.QuadPart) * 1000000ll) /
                        c->qpf.QuadPart);
}

/* Exact sleep: Sleep() alone can overshoot by a whole scheduler tick, and the
   GUS upload timing (time from TC to finish) depends on it.  Sleep most of
   it, spin the rest on the performance counter. */
static void w_sleep_ms(void *ctx, uint32_t ms) {
  uint64_t end = w_now_us(ctx) + (uint64_t)ms * 1000u;
  if (ms >= 3)
    Sleep(ms - 2);
  while (w_now_us(ctx) < end)
    YieldProcessor();
}

static void w_spin_us(void *ctx, uint32_t us) {
  uint64_t end = w_now_us(ctx) + us;
  while (w_now_us(ctx) < end)
    YieldProcessor();
}

/* n port writes in one IOCTL_IT8888_PORT_BATCH call (writes only, no delays). */
static int w_port_batch(void *ctx, const isa8888_port_op *ops, unsigned n) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_PORT_BATCH_HEADER *h = (IT8888_PORT_BATCH_HEADER *)c->batch;
  IT8888_PORT_BATCH_OP *o = (IT8888_PORT_BATCH_OP *)(h + 1);
  unsigned i;
  if (n > ISA8888_BATCH_MAX || n > IT8888_BATCH_MAX_OPS)
    return -1;
  memset(h, 0, sizeof(*h));
  h->Version = IT8888_BATCH_VERSION;
  h->Count = n;
  for (i = 0; i < n; ++i) {
    memset(&o[i], 0, sizeof(o[i]));
    o[i].Port = ops[i].port;
    o[i].Width = ops[i].width;
    o[i].Flags = IT8888_BATCH_OP_WRITE;
    o[i].Value = ops[i].value;
  }
  return dev_ioctl(c, IOCTL_IT8888_PORT_BATCH, h,
                   (DWORD)(sizeof(*h) + n * sizeof(*o)), NULL, 0) ? 0 : -1;
}

static int w_port_read(void *ctx, uint16_t port, uint8_t *val) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_PORT_ACCESS in, out;
  memset(&in, 0, sizeof(in));
  memset(&out, 0, sizeof(out));
  in.Port = port;
  in.Width = 1;
  if (!dev_ioctl(c, IOCTL_IT8888_PORT_READ, &in, sizeof(in), &out, sizeof(out)))
    return -1;
  *val = (uint8_t)out.Value;
  return 0;
}

static int w_port_write(void *ctx, uint16_t port, uint8_t val) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_PORT_ACCESS in;
  memset(&in, 0, sizeof(in));
  in.Port = port;
  in.Width = 1;
  in.Value = val;
  return dev_ioctl(c, IOCTL_IT8888_PORT_WRITE, &in, sizeof(in), NULL, 0) ? 0
                                                                          : -1;
}

static int w_port_read16(void *ctx, uint16_t port, uint16_t *val) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_PORT_ACCESS in, out;
  memset(&in, 0, sizeof(in));
  memset(&out, 0, sizeof(out));
  in.Port = port;
  in.Width = 2;
  if (!dev_ioctl(c, IOCTL_IT8888_PORT_READ, &in, sizeof(in), &out, sizeof(out)))
    return -1;
  *val = (uint16_t)out.Value;
  return 0;
}

static int w_port_write16(void *ctx, uint16_t port, uint16_t val) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_PORT_ACCESS in;
  memset(&in, 0, sizeof(in));
  in.Port = port;
  in.Width = 2;
  in.Value = val;
  return dev_ioctl(c, IOCTL_IT8888_PORT_WRITE, &in, sizeof(in), NULL, 0) ? 0
                                                                          : -1;
}

static int w_port_write32(void *ctx, uint16_t port, uint32_t val) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_PORT_ACCESS in;
  memset(&in, 0, sizeof(in));
  in.Port = port;
  in.Width = 4;
  in.Value = val;
  return dev_ioctl(c, IOCTL_IT8888_PORT_WRITE, &in, sizeof(in), NULL, 0) ? 0
                                                                          : -1;
}

/* The IT8888 can only reach the first 16 MB (24-bit ISA DMA addresses). */
static uint32_t w_dma_buf_size(void *ctx) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_DMA_INFO info;
  if (c->buf_size)
    return c->buf_size;
  memset(&info, 0, sizeof(info));
  if (!dev_ioctl(c, IOCTL_IT8888_DMA_INFO, NULL, 0, &info, sizeof(info)) ||
      info.Size < ISA8888_DMA_MAX || info.LogicalAddress == 0 ||
      info.LogicalAddress + info.Size > 0x01000000ull) {
    IT8888_DMA_ALLOC_REQUEST req;
    /* Same as `it8888ctl dma-free` + `dma-alloc-low 65536`. */
    dev_ioctl(c, IOCTL_IT8888_DMA_FREE, NULL, 0, NULL, 0);
    req.Size = ISA8888_DMA_MAX;
    req.Reserved = IT8888_DMA_ALLOC_FLAG_BELOW_16M;
    memset(&info, 0, sizeof(info));
    if (!dev_ioctl(c, IOCTL_IT8888_DMA_ALLOC, &req, sizeof(req), &info,
                   sizeof(info)))
      return 0;
  }
  if (info.LogicalAddress == 0 ||
      info.LogicalAddress + info.Size > 0x01000000ull)
    return 0;
  c->buf_size = info.Size;
  return c->buf_size;
}

static int w_dma_write(void *ctx, uint32_t off, const uint8_t *data,
                       uint32_t n) {
  win32_ctx *c = (win32_ctx *)ctx;
  if (n == 0 || n > IT8888_DMA_WRITE_MAX)
    return -1;
  c->wr->Offset = off;
  c->wr->Count = n;
  memcpy(c->wr->Data, data, n);
  return dev_ioctl(c, IOCTL_IT8888_DMA_WRITE, c->wr, sizeof(*c->wr), NULL, 0)
             ? 0
             : -1;
}

static int finish_locked(win32_ctx *c, int *gone) {
  IT8888_DDMA_FINISH_RESULT res;
  memset(&res, 0, sizeof(res));
  c->armed = 0;
  /* The IOCTL always completes with a filled result; cfg04 == FFFFFFFF after
     the driver's retries means the IT8888 is still not answering. */
  if (!dev_ioctl(c, IOCTL_IT8888_DDMA_FINISH, NULL, 0, &res, sizeof(res))) {
    if (gone)
      *gone = 1;
    return -1;
  }
  c->last_finish = res;
  if (gone)
    *gone = (res.CfgCmdStatus == 0xFFFFFFFFu);
  return 0;
}

static int w_ddma_arm_start(void *ctx, unsigned ch, uint32_t count,
                            uint64_t deadline_us) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_DDMA_REQUEST q;
  IT8888_DDMA_STATUS st;
  int rc = -1;

  /* Belt and braces for the channel-0 freeze: nothing drives DREQ0/2. */
  if (ch != 1 && ch != 3)
    return -1;
  memset(&q, 0, sizeof(q));
  q.Channel = (uint8_t)ch;
  q.Direction = IT8888_DIR_RAM_TO_ISA;
  q.BufferOffset = 0;
  q.Count = count;
  q.Flags = IT8888_DDMA_FLAG_MASTER_CLEAR | IT8888_DDMA_FLAG_UNMASK |
            IT8888_DDMA_FLAG_NO_CFG_INIT;

  EnterCriticalSection(&c->lock);
  if (dev_ioctl(c, IOCTL_IT8888_DDMA_ARM, &q, sizeof(q), &st, sizeof(st))) {
    c->armed = 1;
    c->deadline_us = deadline_us;
    if (dev_ioctl(c, IOCTL_IT8888_DDMA_START, NULL, 0, &st, sizeof(st)))
      rc = 0;
    else
      finish_locked(c, NULL);
  }
  LeaveCriticalSection(&c->lock);
  return rc;
}

/* 8237 auto-init ring (sb ring).  Only when asked (sb arm via driver = true,
   2026-12-14) and the driver has the auto-init flag (feature 08h) does
   DDMA_ARM program mode bit 4 itself.  Otherwise (the default, proven), as
   `sb-step-test 7 mode=autoinit via=port`: DDMA_ARM leaves the channel
   masked, one throw-away config read settles the bus, one write of the 8237
   mode register (+0Bh) adds bit 4, and DDMA_START unmasks.  No deadline. */
static int w_ddma_arm_ring(void *ctx, unsigned ch, uint32_t count) {
  win32_ctx *c = (win32_ctx *)ctx;
  IT8888_DDMA_REQUEST q;
  IT8888_DDMA_STATUS st;
  ULONG f = 0;
  int via_driver, rc = -1;

  if (ch != 1 && ch != 3)
    return -1;
  via_driver = c->ring_via_driver &&
               dev_ioctl(c, IOCTL_IT8888_GET_FEATURES, NULL, 0, &f, sizeof(f)) &&
               (f & IT8888_FEATURE_DDMA_AUTOINIT);
  c->ring_last = via_driver ? 2 : 1;
  if (!via_driver && (c->ddma_base[ch] < 0x8380 || c->ddma_base[ch] > 0x83F0))
    return -1;
  memset(&q, 0, sizeof(q));
  q.Channel = (uint8_t)ch;
  q.Direction = IT8888_DIR_RAM_TO_ISA;
  q.BufferOffset = 0;
  q.Count = count;
  q.Flags = IT8888_DDMA_FLAG_MASTER_CLEAR | IT8888_DDMA_FLAG_NO_CFG_INIT |
            (via_driver ? IT8888_DDMA_FLAG_AUTOINIT : 0u);

  EnterCriticalSection(&c->lock);
  if (dev_ioctl(c, IOCTL_IT8888_DDMA_ARM, &q, sizeof(q), &st, sizeof(st))) {
    int ok = 1;
    c->armed = 1;
    c->deadline_us = 0;
    if (!via_driver) {
      IT8888_CFG_ACCESS ca;
      IT8888_PORT_ACCESS pa;
      uint64_t t0 = w_now_us(c);
      memset(&ca, 0, sizeof(ca));
      ca.Offset = 0;
      ca.Width = 4;
      ca.Reserved = IT8888_CFG_FLAG_RAW;
      ok = dev_ioctl(c, IOCTL_IT8888_CFG_READ, &ca, sizeof(ca), &ca, sizeof(ca)) &&
           w_now_us(c) - t0 < 20000u;
      if (ok) {
        memset(&pa, 0, sizeof(pa));
        pa.Port = (uint16_t)(c->ddma_base[ch] + 0x0B);
        pa.Width = 1;
        pa.Value = 0x40u | 0x10u | 0x08u | (ch & 3u); /* single, auto-init, read */
        ok = dev_ioctl(c, IOCTL_IT8888_PORT_WRITE, &pa, sizeof(pa), NULL, 0);
      }
    }
    if (ok && dev_ioctl(c, IOCTL_IT8888_DDMA_START, NULL, 0, &st, sizeof(st)))
      rc = 0;
    else
      finish_locked(c, NULL);
  }
  LeaveCriticalSection(&c->lock);
  return rc;
}

/* For the bridge's "SB ring: armed" line. */
static const char *w_ring_path(void *ctx) {
  const win32_ctx *c = (const win32_ctx *)ctx;
  if (c->ring_last == 2)
    return "arm path: the driver's auto-init flag (feature 08h, mode 59h in DDMA_ARM; sb arm via driver = true)";
  if (c->ring_last == 1)
    return "arm path: proven (DDMA_ARM masked, config read, mode 59h at base+0Bh, DDMA_START)";
  return "arm path: none yet";
}

static int w_ddma_finish(void *ctx, int *gone) {
  win32_ctx *c = (win32_ctx *)ctx;
  int rc;
  EnterCriticalSection(&c->lock);
  rc = finish_locked(c, gone);
  LeaveCriticalSection(&c->lock);
  return rc;
}

static void w_finish_info(void *ctx, uint32_t *retries, uint32_t *cfg54,
                          uint32_t *cmdstat) {
  win32_ctx *c = (win32_ctx *)ctx;
  *retries = c->last_finish.ReadRetries;
  *cfg54 = c->last_finish.Cfg54Before;
  *cmdstat = c->last_finish.CfgCmdStatus;
}

static DWORD WINAPI watchdog_main(LPVOID arg) {
  win32_ctx *c = (win32_ctx *)arg;
  while (WaitForSingleObject(c->wd_stop, 5) == WAIT_TIMEOUT) {
    EnterCriticalSection(&c->lock);
    if (c->armed && c->deadline_us && w_now_us(c) > c->deadline_us) {
      finish_locked(c, NULL);
      InterlockedIncrement(&c->wd_fired);
    }
    LeaveCriticalSection(&c->lock);
  }
  return 0;
}

static void w_stop_all(void *ctx);

static int open_impl(isa8888_backend *be, char *err, size_t errlen, int no_config);

int isa8888_win32_open(isa8888_backend *be, char *err, size_t errlen) {
  return open_impl(be, err, errlen, 0);
}

/* NE2000 (2026-12-14): two whole-PC freezes, each at the first IT8888 config
   cycle (GET_INFO in this open) after NE2000 port I/O, though the last card
   access was a read; 14 minutes of NE2000 I/O with no config cycle were
   clean.  This open does no config cycle (no GET_INFO, no DDMA, cfg reads
   refused); the boot's setup is checked by the launcher's marker instead. */
int isa8888_win32_open_no_config(isa8888_backend *be, char *err, size_t errlen) {
  return open_impl(be, err, errlen, 1);
}

static int open_impl(isa8888_backend *be, char *err, size_t errlen, int no_config) {
  win32_ctx *c;
  IT8888_INFO info;

  memset(be, 0, sizeof(*be));
  c = (win32_ctx *)calloc(1, sizeof(*c));
  if (!c)
    return -1;
  c->wr = (IT8888_DMA_WRITE *)calloc(1, sizeof(*c->wr));
  c->dev = CreateFileA(IT8888_DEVICE_DOS_NAME, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
  if (!c->wr || c->dev == INVALID_HANDLE_VALUE) {
    if (err)
      snprintf(err, errlen,
               "cannot open %s (error %lu). Is it8888vdma installed, and is "
               "it8888ctl closed?",
               IT8888_DEVICE_DOS_NAME, (unsigned long)GetLastError());
    free(c->wr);
    free(c);
    return -1;
  }
  /* 2026-12-14: the one-owner driver (feature 10h).  GET_STATE has no bus
     cycle: say who has the driver, or that an armed channel was abandoned,
     before the first hardware call.  Older drivers fail GET_STATE: skipped. */
  {
    IT8888_STATE st;
    DWORD r = 0;
    memset(&st, 0, sizeof(st));
    if (DeviceIoControl(c->dev, IOCTL_IT8888_GET_STATE, NULL, 0, &st, sizeof(st), &r, NULL) &&
        r >= sizeof(st) && st.Version == IT8888_STATE_VERSION) {
      const char *why = NULL;
      char tmp[400];
      if ((st.Flags & IT8888_STATE_OWNED) && !(st.Flags & IT8888_STATE_CALLER_IS_OWNER)) {
        snprintf(tmp, sizeof(tmp), "the it8888vdma driver is in use by another program (pid %u): close it "
                 "(another DOSBox-X, it8888ctl, or driver_safety_check.ps1 hold) and start again. Nothing was "
                 "sent to the bus; this is not a wedge", (unsigned)st.OwnerProcessId);
        why = tmp;
      } else if (st.Flags & IT8888_STATE_SLOW_LATCHED) {
        snprintf(tmp, sizeof(tmp), "the it8888vdma driver measured a slow card access earlier and has stopped all "
                 "card access (driver feature 1000h, slow stop latched). Nothing was sent. Treat it as a wedge: power "
                 "off at the wall before using the card again (`it8888ctl safety` shows what was slow)");
        why = tmp;
      } else if (st.Flags & IT8888_STATE_ABANDONED) {
        snprintf(tmp, sizeof(tmp), "process %u exited with DMA channel %u still armed (flags %08X): the card may "
                 "still be on it. Nothing was sent. Power off at the wall before using the card again",
                 (unsigned)st.AbandonedProcessId, (unsigned)st.AbandonedChannel, (unsigned)st.AbandonedFlags);
        why = tmp;
      }
      if (why) {
        if (err)
          snprintf(err, errlen, "%s", why);
        CloseHandle(c->dev);
        free(c->wr);
        free(c);
        return -1;
      }
    }
  }
  memset(&info, 0, sizeof(info));
  c->no_config = no_config;
  if (!no_config && (!dev_ioctl(c, IOCTL_IT8888_GET_INFO, NULL, 0, &info, sizeof(info)) ||
      !info.Started)) {
    if (err)
      snprintf(err, errlen, GetLastError() == ERROR_SHARING_VIOLATION ?
               "the it8888vdma driver is in use by another program (error 32): close it and start again; not a wedge" :
               GetLastError() == ERROR_SEM_TIMEOUT ?
               "the it8888vdma driver stopped all card access after a slow access (error 121): power off at the wall before using the card again" :
               GetLastError() == ERROR_RETRY ?
               "the it8888vdma driver refused the first call under rule 6 (error 1237: a card write with no card read before it); nothing was sent. A program left the card mid-write: power off before the next run" :
               "it8888vdma answered but the IT8888 is not started");
    CloseHandle(c->dev);
    free(c->wr);
    free(c);
    return -1;
  }
  {
    int i;
    for (i = 0; i < 8; ++i)
      c->ddma_base[i] = (uint16_t)info.DdmaBase[i];
  }
  QueryPerformanceFrequency(&c->qpf);
  InitializeCriticalSection(&c->lock);
  InitializeCriticalSection(&c->io_lock);
  c->wd_stop = CreateEventA(NULL, TRUE, FALSE, NULL);
  c->wd_thread = CreateThread(NULL, 0, watchdog_main, c, 0, NULL);

  be->ctx = c;
  be->port_read = w_port_read;
  be->port_write = w_port_write;
  be->port_read16 = w_port_read16;
  be->port_write16 = w_port_write16;
  be->port_write32 = w_port_write32;
  be->spin_us = w_spin_us;
  /* Batched port writes, if this driver build has them: a batch of 0 ops is
     a harmless probe (an older driver answers invalid-function). */
  c->batch = (uint8_t *)calloc(1, sizeof(IT8888_PORT_BATCH_HEADER) +
                                      IT8888_BATCH_MAX_OPS * sizeof(IT8888_PORT_BATCH_OP));
  if (c->batch && w_port_batch(c, NULL, 0) == 0)
    be->port_batch = w_port_batch;
  be->dma_buf_size = w_dma_buf_size;
  be->dma_write = w_dma_write;
  be->stop_all = w_stop_all;
  be->ddma_ring_path = w_ring_path;
  /* DDMA uploads only with a driver that does a config read before every
     DDMA-window burst (IOCTL_IT8888_GET_FEATURES bit 2, 2026-12-12): after
     a GUS port access the window does not answer until a bus-3 config cycle
     has run, and that froze every older driver.  Without it the core falls
     back to PIO uploads. */
  {
    ULONG f = 0;
    if (!no_config && dev_ioctl(c, IOCTL_IT8888_GET_FEATURES, NULL, 0, &f, sizeof(f)) &&
        (f & IT8888_FEATURE_DDMA_CFG_SETTLE)) {
      be->ddma_arm_start = w_ddma_arm_start;
      be->ddma_arm_ring = w_ddma_arm_ring; /* used only with sb ring = true */
    }
  }
  be->ddma_finish = w_ddma_finish;
  be->finish_info = w_finish_info;
  be->now_us = w_now_us;
  be->sleep_ms = w_sleep_ms;
  return 0;
}

/* The bridge saw a slow card access: from now on no call reaches the driver
   (the watchdog and the close's finish and guard read included). */
static void w_stop_all(void *ctx) {
  win32_ctx *c = (win32_ctx *)ctx;
  EnterCriticalSection(&c->lock);
  EnterCriticalSection(&c->io_lock);
  c->g_block = 1;
  c->armed = 0;
  c->deadline_us = 0;
  LeaveCriticalSection(&c->io_lock);
  LeaveCriticalSection(&c->lock);
}

void isa8888_win32_close(isa8888_backend *be) {
  win32_ctx *c = (win32_ctx *)be->ctx;
  if (!c)
    return;
  if (c->wd_thread) {
    SetEvent(c->wd_stop);
    WaitForSingleObject(c->wd_thread, 2000);
    CloseHandle(c->wd_thread);
  }
  if (c->wd_stop)
    CloseHandle(c->wd_stop);
  EnterCriticalSection(&c->lock);
  if (c->armed)
    finish_locked(c, NULL);
  LeaveCriticalSection(&c->lock);
  /* Rule 6: the next process's first config read must not follow a card write. */
  if (c->g_port && c->g_wpend && !c->g_block) {
    IT8888_PORT_ACCESS a;
    memset(&a, 0, sizeof(a));
    a.Port = c->g_port;
    a.Width = 1;
    if (raw_ioctl(c, IOCTL_IT8888_PORT_READ, &a, sizeof(a), &a, sizeof(a)))
      c->g_wpend = 0;
    InterlockedIncrement(&c->g_reads);
  }
  DeleteCriticalSection(&c->lock);
  DeleteCriticalSection(&c->io_lock);
  CloseHandle(c->dev);
  free(c->wr);
  free(c->batch);
  free(c);
  memset(be, 0, sizeof(*be));
}

uint32_t isa8888_win32_watchdog_count(const isa8888_backend *be) {
  const win32_ctx *c = (const win32_ctx *)be->ctx;
  return c ? (uint32_t)c->wd_fired : 0;
}

void isa8888_win32_set_guard(isa8888_backend *be, uint16_t host_port) {
  win32_ctx *c = (win32_ctx *)be->ctx;
  if (c)
    c->g_port = host_port;
}

void isa8888_win32_set_ring_via_driver(isa8888_backend *be, int on) {
  win32_ctx *c = (win32_ctx *)be->ctx;
  if (c)
    c->ring_via_driver = on ? 1 : 0;
}

/* Part E (FIX_PLACEMENT_AUDIT.md): the driver's own rule 6 and timing
   counters, for the exit lines.  GET_SAFETY has no bus cycle; it goes past
   dev_ioctl so no guard read can come before it.  0 = filled, -1 = an older
   driver (no feature 800h/1000h). */
int isa8888_win32_driver_safety(const isa8888_backend *be, char *buf, size_t n) {
  const win32_ctx *c = (const win32_ctx *)be->ctx;
  static const char *const kinds[] = {"-", "port read", "port write", "config read", "config write"};
  static const char *const r6m[] = {"off", "count", "refuse"};
  IT8888_SAFETY s;
  DWORD r = 0;
  if (!c || !buf || !n)
    return -1;
  memset(&s, 0, sizeof(s));
  if (!DeviceIoControl(c->dev, IOCTL_IT8888_GET_SAFETY, NULL, 0, &s, sizeof(s), &r, NULL) ||
      r < sizeof(s) || s.Version != IT8888_SAFETY_VERSION)
    return -1;
  snprintf(buf, n, "rule 6 %s: checked %u, no read %u, short gap %u, refused %u, finish with a write pending %u; "
           "timing %s (slow at %u ms): %u accesses, slowest %u us (%s %04X), slow %u, slow gate %u%s",
           s.Rule6Mode < 3 ? r6m[s.Rule6Mode] : "?", (unsigned)s.Rule6Checks, (unsigned)s.Rule6NoRead,
           (unsigned)s.Rule6ShortGap, (unsigned)s.Rule6Refused, (unsigned)s.Rule6FinishPending,
           s.SlowMode == IT8888_SLOW_LATCH ? "latch" : "record", (unsigned)(s.SlowUs / 1000u),
           (unsigned)s.Accesses, (unsigned)s.MaxUs, s.MaxKind < 5 ? kinds[s.MaxKind] : "?",
           (unsigned)s.MaxWhere, (unsigned)s.SlowCount, (unsigned)s.GateStops,
           (s.Flags & IT8888_SAFETY_F_LATCHED) ? "; STOPPED (power off before the next card use)" : "");
  return 0;
}

uint32_t isa8888_win32_guard_count(const isa8888_backend *be, uint32_t *blocks) {
  const win32_ctx *c = (const win32_ctx *)be->ctx;
  if (blocks)
    *blocks = c ? (uint32_t)c->g_blocks : 0;
  return c ? (uint32_t)c->g_reads : 0;
}

int isa8888_win32_cfg_read(const isa8888_backend *be, uint16_t off, uint32_t *val) {
  win32_ctx *c = (win32_ctx *)be->ctx;
  IT8888_CFG_ACCESS a;
  if (!c || c->no_config)
    return -1;
  memset(&a, 0, sizeof(a));
  a.Offset = off;
  a.Width = 4;
  if (!dev_ioctl(c, IOCTL_IT8888_CFG_READ, &a, sizeof(a), &a, sizeof(a)))
    return -1;
  *val = (uint32_t)a.Value;
  return 0;
}

#else /* !_WIN32 or ISA8888_NO_DRIVER */

#include <stdio.h>
#include <string.h>

int isa8888_win32_open(isa8888_backend *be, char *err, size_t errlen) {
  memset(be, 0, sizeof(*be));
  if (err)
    snprintf(err, errlen, "no driver code in this build (simulator-only, or not Windows)");
  return -1;
}
int isa8888_win32_open_no_config(isa8888_backend *be, char *err, size_t errlen) {
  return isa8888_win32_open(be, err, errlen);
}
void isa8888_win32_close(isa8888_backend *be) { (void)be; }
uint32_t isa8888_win32_watchdog_count(const isa8888_backend *be) {
  (void)be;
  return 0;
}
int isa8888_win32_cfg_read(const isa8888_backend *be, uint16_t off, uint32_t *val) {
  (void)be; (void)off; (void)val;
  return -1;
}
void isa8888_win32_set_guard(isa8888_backend *be, uint16_t host_port) { (void)be; (void)host_port; }
void isa8888_win32_set_ring_via_driver(isa8888_backend *be, int on) { (void)be; (void)on; }
int isa8888_win32_driver_safety(const isa8888_backend *be, char *buf, size_t n) { (void)be; (void)buf; (void)n; return -1; }
uint32_t isa8888_win32_guard_count(const isa8888_backend *be, uint32_t *blocks) {
  (void)be;
  if (blocks)
    *blocks = 0;
  return 0;
}

#endif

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

#ifdef _WIN32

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
} win32_ctx;

static BOOL dev_ioctl(win32_ctx *c, DWORD code, void *in, DWORD inb, void *out,
                      DWORD outb) {
  DWORD r = 0;
  return DeviceIoControl(c->dev, code, in, inb, out, outb, &r, NULL);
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

int isa8888_win32_open(isa8888_backend *be, char *err, size_t errlen) {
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
  memset(&info, 0, sizeof(info));
  if (!dev_ioctl(c, IOCTL_IT8888_GET_INFO, NULL, 0, &info, sizeof(info)) ||
      !info.Started) {
    if (err)
      snprintf(err, errlen, "it8888vdma answered but the IT8888 is not started");
    CloseHandle(c->dev);
    free(c->wr);
    free(c);
    return -1;
  }
  QueryPerformanceFrequency(&c->qpf);
  InitializeCriticalSection(&c->lock);
  c->wd_stop = CreateEventA(NULL, TRUE, FALSE, NULL);
  c->wd_thread = CreateThread(NULL, 0, watchdog_main, c, 0, NULL);

  be->ctx = c;
  be->port_read = w_port_read;
  be->port_write = w_port_write;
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
  /* DDMA uploads only with a driver that does a config read before every
     DDMA-window burst (IOCTL_IT8888_GET_FEATURES bit 2, 2026-12-12): after
     a GUS port access the window does not answer until a bus-3 config cycle
     has run, and that froze every older driver.  Without it the core falls
     back to PIO uploads. */
  {
    ULONG f = 0;
    if (dev_ioctl(c, IOCTL_IT8888_GET_FEATURES, NULL, 0, &f, sizeof(f)) &&
        (f & IT8888_FEATURE_DDMA_CFG_SETTLE))
      be->ddma_arm_start = w_ddma_arm_start;
  }
  be->ddma_finish = w_ddma_finish;
  be->finish_info = w_finish_info;
  be->now_us = w_now_us;
  be->sleep_ms = w_sleep_ms;
  return 0;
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
  DeleteCriticalSection(&c->lock);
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

#else /* !_WIN32 */

#include <stdio.h>
#include <string.h>

int isa8888_win32_open(isa8888_backend *be, char *err, size_t errlen) {
  memset(be, 0, sizeof(*be));
  if (err)
    snprintf(err, errlen, "the ISA8888 bridge needs Windows and it8888vdma.sys");
  return -1;
}
void isa8888_win32_close(isa8888_backend *be) { (void)be; }
uint32_t isa8888_win32_watchdog_count(const isa8888_backend *be) {
  (void)be;
  return 0;
}

#endif

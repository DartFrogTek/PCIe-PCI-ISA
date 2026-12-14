#include "it8888.h"

static BOOLEAN It8888PortAllowed(USHORT port, UCHAR width)
{
    if (!(width == 1 || width == 2 || width == 4))
        return FALSE;

    /*
        Diagnostic allowlist. Keep narrow, but include the whole high alias
        bridge test window.
    */

    if (port >= 0x8000 && port <= 0x8FFF) return TRUE; /* high alias / bridge window */
    if (port >= 0x8380 && port <= 0x83FF) return TRUE; /* IT8888 DDMA windows */

    if (port >= 0x220 && port <= 0x22F) return TRUE;   /* SB 220 */
    if (port >= 0x240 && port <= 0x24F) return TRUE;   /* SB alt */
    if (port >= 0x260 && port <= 0x26F) return TRUE;   /* SB alt */
    if (port >= 0x280 && port <= 0x28F) return TRUE;   /* SB alt */

    if (port >= 0x300 && port <= 0x31F) return TRUE;   /* GUS-ish */
    if (port >= 0x330 && port <= 0x337) return TRUE;   /* MPU-401 */
    if (port >= 0x388 && port <= 0x38B) return TRUE;   /* OPL */

    return FALSE;
}

/* ---- Part E (FIX_PLACEMENT_AUDIT.md): rule 6 and access timing ---- */

/* The IT8888's own DDMA registers are not the card: a write there (the ring
   arm's 839Bh mode write) is not a card write, and a read there is not a
   guard read.  Same split as the three user-mode copies of rule 6. */
static BOOLEAN It8888IsCardPort(USHORT port)
{
  return !(port >= 0x8380 && port <= 0x83FF);
}

/* No bus cycle and no hardware state: host memory, driver state, the shadow
   8237.  Never refused by the slow latch, never checked by rule 6. */
BOOLEAN It8888IoctlIsHostOnly(ULONG code)
{
  switch (code) {
  case IOCTL_IT8888_GET_FEATURES: case IOCTL_IT8888_GET_STATE:
  case IOCTL_IT8888_GET_SAFETY: case IOCTL_IT8888_SET_SAFETY:
  case IOCTL_IT8888_IRQ_STATUS: case IOCTL_IT8888_IRQ_ACK: case IOCTL_IT8888_WAIT_IRQ:
  case IOCTL_IT8888_TRACE_GET: case IOCTL_IT8888_TRACE_CLEAR:
  case IOCTL_IT8888_DMA_ALLOC: case IOCTL_IT8888_DMA_FREE: case IOCTL_IT8888_DMA_INFO:
  case IOCTL_IT8888_DMA_FILL: case IOCTL_IT8888_DMA_WRITE: case IOCTL_IT8888_DMA_DUMP:
  case IOCTL_IT8888_DMA_CHECK:
  case IOCTL_IT8888_8237_RESET: case IOCTL_IT8888_8237_OUT: case IOCTL_IT8888_8237_IN:
  case IOCTL_IT8888_8237_SNAPSHOT: case IOCTL_IT8888_8237_PREPARE:
    return TRUE;
  default:
    return FALSE;
  }
}

VOID It8888SafetyInit(PDEVICE_CONTEXT ctx)
{
  LARGE_INTEGER f;
  RtlZeroMemory(&ctx->Safety, sizeof(ctx->Safety));
  ctx->Safety.Version = IT8888_SAFETY_VERSION;
  ctx->Safety.Rule6Mode = IT8888_RULE6_COUNT;
  ctx->Safety.Rule6GapUs = IT8888_RULE6_GAP_US_DEFAULT;
  ctx->Safety.SlowMode = IT8888_SLOW_RECORD;
  ctx->Safety.SlowUs = IT8888_SLOW_US_DEFAULT;
  (VOID)KeQueryPerformanceCounter(&f);
  ctx->QpcFreq = f.QuadPart ? f.QuadPart : 1;
  ctx->SlowLatched = FALSE;
  ctx->R6Pending = FALSE;
  ctx->R6LastWritePort = 0;
  ctx->R6GapUntil = 0;
  ctx->LastAccessUs = 0;
}

BOOLEAN It8888IsSlowLatched(PDEVICE_CONTEXT ctx)
{
#if IT8888_SAFE_SLOW_LATCH
  return ctx->SlowLatched;
#else
  UNREFERENCED_PARAMETER(ctx);
  return FALSE;
#endif
}

/* One timed access: IRQL goes to DISPATCH_LEVEL for that access only, so the
   thread cannot be rescheduled between the two counter reads (ISRs on this
   CPU still can add a few microseconds).  A wedged read stalls the CPU either
   way; the raise adds no stall.  Callable at <= DISPATCH_LEVEL. */
LONGLONG It8888AccBegin(PKIRQL old)
{
#if IT8888_SAFE_SLOW_LATCH
  KeRaiseIrql(DISPATCH_LEVEL, old);
  return KeQueryPerformanceCounter(NULL).QuadPart;
#else
  *old = PASSIVE_LEVEL;
  return 0;
#endif
}

ULONG It8888AccEnd(PDEVICE_CONTEXT ctx, LONGLONG t0, KIRQL old, UCHAR kind, USHORT where)
{
#if IT8888_SAFE_SLOW_LATCH
  LONGLONG t1 = KeQueryPerformanceCounter(NULL).QuadPart;
  LONGLONG d;
  ULONG us;
  KeLowerIrql(old);
  d = (t1 - t0) * 1000000LL / ctx->QpcFreq;
  us = (d < 0) ? 0u : (d > 0xFFFFFFFFLL ? 0xFFFFFFFFu : (ULONG)d);
  ctx->Safety.Accesses++;
  ctx->LastAccessUs = us;
  if (us > ctx->Safety.MaxUs) {
    ctx->Safety.MaxUs = us;
    ctx->Safety.MaxWhere = where;
    ctx->Safety.MaxKind = kind;
  }
  if (us >= ctx->Safety.SlowUs) {
    ctx->Safety.SlowCount++;
    ctx->Safety.SlowLastUs = us;
    ctx->Safety.SlowLastWhere = where;
    ctx->Safety.SlowLastKind = kind;
    if (ctx->Safety.SlowMode == IT8888_SLOW_LATCH && !ctx->SlowLatched) {
      ctx->SlowLatched = TRUE;
      ctx->Safety.LatchCount++;
    }
    It8888Trace(ctx, IT8888_TRACE_INFO, 0x51070000u | kind, where,
                ((ULONGLONG)ctx->SlowLatched << 32) | us);
  }
  return us;
#else
  UNREFERENCED_PARAMETER(ctx);
  UNREFERENCED_PARAMETER(t0);
  UNREFERENCED_PARAMETER(old);
  UNREFERENCED_PARAMETER(kind);
  UNREFERENCED_PARAMETER(where);
  return 0;
#endif
}

/* After each port access: a card write sets "write pending"; a card read with
   a write pending clears it and starts the gap clock.  Bookkeeping only. */
VOID It8888Rule6Note(PDEVICE_CONTEXT ctx, USHORT port, BOOLEAN write)
{
#if IT8888_SAFE_RULE6
  if (!It8888IsCardPort(port))
    return;
  if (write) {
    ctx->R6Pending = TRUE;
    ctx->R6LastWritePort = port;
  } else if (ctx->R6Pending) {
    ctx->R6Pending = FALSE;
    ctx->R6GapUntil = KeQueryPerformanceCounter(NULL).QuadPart +
                      (LONGLONG)ctx->Safety.Rule6GapUs * ctx->QpcFreq / 1000000LL;
  }
#else
  UNREFERENCED_PARAMETER(ctx);
  UNREFERENCED_PARAMETER(port);
  UNREFERENCED_PARAMETER(write);
#endif
}

/* Before a guarded IOCTL (anything but a port access, host-only work, or a
   FINISH).  Never waits and never touches the bus: it compares times.  The
   client keeps the gap; its interval is never longer than the driver's (the
   driver's read ends before the client's read IOCTL returns, and the check
   runs after the next IOCTL arrives).  FALSE = refuse (mode REFUSE). */
BOOLEAN It8888Rule6Check(PDEVICE_CONTEXT ctx, ULONG code)
{
#if IT8888_SAFE_RULE6
  BOOLEAN noRead, shortGap;
  if (ctx->Safety.Rule6Mode == IT8888_RULE6_OFF)
    return TRUE;
  if (code == IOCTL_IT8888_DDMA_FINISH ||
      (code == IOCTL_IT8888_CFG_READ && ctx->Ddma.Armed)) {
    /* Rule 2 before rule 6: nothing between a block end and its finish.
       A config read while a channel is armed is the finish gate (the
       backend's and the tool's timed throw-away read just before FINISH)
       or the proven ring arm's read between ARM and START: both are part of
       the arm/finish sequence the user-mode copies exempt too. */
    if (ctx->R6Pending)
      ctx->Safety.Rule6FinishPending++;
    return TRUE;
  }
  if (code == IOCTL_IT8888_PORT_READ || code == IOCTL_IT8888_PORT_WRITE ||
      code == IOCTL_IT8888_PORT_BATCH || It8888IoctlIsHostOnly(code))
    return TRUE;
  ctx->Safety.Rule6Checks++;
  noRead = ctx->R6Pending;
  shortGap = !noRead && ctx->R6GapUntil &&
             KeQueryPerformanceCounter(NULL).QuadPart < ctx->R6GapUntil;
  if (!noRead && !shortGap)
    return TRUE;
  if (noRead)
    ctx->Safety.Rule6NoRead++;
  else
    ctx->Safety.Rule6ShortGap++;
  ctx->Safety.Rule6LastPort = ctx->R6LastWritePort;
  ctx->Safety.Rule6LastFunction = (USHORT)((code >> 2) & 0xFFFu);
  It8888Trace(ctx, IT8888_TRACE_INFO, 0x5E600000u | ((code >> 2) & 0xFFFu),
              ctx->R6LastWritePort, noRead ? 1u : 2u);
  if (ctx->Safety.Rule6Mode == IT8888_RULE6_REFUSE) {
    ctx->Safety.Rule6Refused++;
    return FALSE;   /* state kept: the client must do the read (and the gap) */
  }
  /* COUNT: counted once per missing guard, not again for every later call. */
  ctx->R6Pending = FALSE;
  ctx->R6GapUntil = 0;
  return TRUE;
#else
  UNREFERENCED_PARAMETER(ctx);
  UNREFERENCED_PARAMETER(code);
  return TRUE;
#endif
}

/* A FINISH that answered (cfg04 not all ones) ends the write-pending state,
   as in the user-mode copies. */
VOID It8888Rule6FinishDone(PDEVICE_CONTEXT ctx, BOOLEAN answered)
{
#if IT8888_SAFE_RULE6
  if (answered) {
    ctx->R6Pending = FALSE;
    ctx->R6GapUntil = 0;
  }
#else
  UNREFERENCED_PARAMETER(ctx);
  UNREFERENCED_PARAMETER(answered);
#endif
}

VOID It8888GetSafety(PDEVICE_CONTEXT ctx, PIT8888_SAFETY out)
{
  *out = ctx->Safety;
  out->Version = IT8888_SAFETY_VERSION;
  out->Flags = (It8888IsSlowLatched(ctx) ? IT8888_SAFETY_F_LATCHED : 0u) |
               (ctx->R6Pending ? IT8888_SAFETY_F_RULE6_PENDING : 0u);
}

NTSTATUS It8888SetSafety(PDEVICE_CONTEXT ctx, PIT8888_SAFETY io)
{
  ULONG f = io->Flags;
  if (io->Version != IT8888_SAFETY_VERSION || (f & ~0x3Fu))
    return STATUS_INVALID_PARAMETER;
#if !IT8888_SAFE_RULE6
  if (f & (IT8888_SAFETY_SET_RULE6_MODE | IT8888_SAFETY_SET_RULE6_GAP))
    return STATUS_NOT_SUPPORTED;
#endif
#if !IT8888_SAFE_SLOW_LATCH
  if (f & (IT8888_SAFETY_SET_SLOW_MODE | IT8888_SAFETY_SET_SLOW_US | IT8888_SAFETY_CLEAR_LATCH))
    return STATUS_NOT_SUPPORTED;
#endif
  if (((f & IT8888_SAFETY_SET_RULE6_MODE) && io->Rule6Mode > IT8888_RULE6_REFUSE) ||
      ((f & IT8888_SAFETY_SET_RULE6_GAP) && io->Rule6GapUs > IT8888_RULE6_GAP_US_MAX) ||
      ((f & IT8888_SAFETY_SET_SLOW_MODE) && io->SlowMode > IT8888_SLOW_LATCH) ||
      ((f & IT8888_SAFETY_SET_SLOW_US) &&
       (io->SlowUs < IT8888_SLOW_US_MIN || io->SlowUs > IT8888_SLOW_US_MAX)))
    return STATUS_INVALID_PARAMETER;
  if (f & IT8888_SAFETY_CLEAR_COUNTS) {
    SIZE_T off = FIELD_OFFSET(IT8888_SAFETY, Rule6Checks);
    RtlZeroMemory((PUCHAR)&ctx->Safety + off, sizeof(ctx->Safety) - off);
  }
  if (f & IT8888_SAFETY_SET_RULE6_MODE) {
    ctx->Safety.Rule6Mode = io->Rule6Mode;
    ctx->R6Pending = FALSE;     /* start clean in the new mode */
    ctx->R6GapUntil = 0;
  }
  if (f & IT8888_SAFETY_SET_RULE6_GAP)
    ctx->Safety.Rule6GapUs = io->Rule6GapUs;
  if (f & IT8888_SAFETY_SET_SLOW_MODE)
    ctx->Safety.SlowMode = io->SlowMode;
  if (f & IT8888_SAFETY_SET_SLOW_US)
    ctx->Safety.SlowUs = io->SlowUs;
  if (f & IT8888_SAFETY_CLEAR_LATCH)
    ctx->SlowLatched = FALSE;
  It8888Trace(ctx, IT8888_TRACE_INFO, 0x5AFE0000u | f,
              ((ULONGLONG)ctx->Safety.Rule6Mode << 32) | ctx->Safety.SlowMode,
              ((ULONGLONG)ctx->Safety.Rule6GapUs << 32) | ctx->Safety.SlowUs);
  It8888GetSafety(ctx, io);
  return STATUS_SUCCESS;
}

NTSTATUS It8888PortRead(PDEVICE_CONTEXT ctx, USHORT port, UCHAR width,
                        PULONG value)
{
  KIRQL old;
  LONGLONG t0;
  if (!It8888PortAllowed(port, width))
    return STATUS_ACCESS_DENIED;
  if (It8888IsSlowLatched(ctx))
    return STATUS_IO_TIMEOUT;
  ULONG v;
  t0 = It8888AccBegin(&old);
  if (width == 1)
    v = READ_PORT_UCHAR((PUCHAR)(ULONG_PTR)port);
  else if (width == 2)
    v = READ_PORT_USHORT((PUSHORT)(ULONG_PTR)port);
  else
    v = READ_PORT_ULONG((PULONG)(ULONG_PTR)port);
  (VOID)It8888AccEnd(ctx, t0, old, IT8888_ACC_PORT_READ, port);
  It8888Rule6Note(ctx, port, FALSE);
  *value = v;
  It8888Trace(ctx, IT8888_TRACE_PORT_READ, port | ((ULONG)width << 16), v, 0);
  return STATUS_SUCCESS;
}

NTSTATUS It8888PortWrite(PDEVICE_CONTEXT ctx, USHORT port, UCHAR width,
                         ULONG value)
{
  KIRQL old;
  LONGLONG t0;
  if (!It8888PortAllowed(port, width))
    return STATUS_ACCESS_DENIED;
  if (It8888IsSlowLatched(ctx))
    return STATUS_IO_TIMEOUT;
  t0 = It8888AccBegin(&old);
  if (width == 1)
    WRITE_PORT_UCHAR((PUCHAR)(ULONG_PTR)port, (UCHAR)value);
  else if (width == 2)
    WRITE_PORT_USHORT((PUSHORT)(ULONG_PTR)port, (USHORT)value);
  else
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)port, value);
  (VOID)It8888AccEnd(ctx, t0, old, IT8888_ACC_PORT_WRITE, port);
  It8888Rule6Note(ctx, port, TRUE);
  It8888Trace(ctx, IT8888_TRACE_PORT_WRITE, port | ((ULONG)width << 16), value,
              0);
  return STATUS_SUCCESS;
}


/* IOCTL_IT8888_PORT_BATCH (added 2026-12-11).  'buf' is the METHOD_BUFFERED
   system buffer: the header and ops come in it, and out[i] (one ULONG per op)
   goes back in the same buffer.  out[i] sits at byte 4*i, below op i (at
   16 + 12*i), so writing it never overwrites an op not yet run.  Every op is
   checked first; nothing touches a port unless all pass.  Each op uses the
   same allowlist and port access as It8888PortRead/Write, without a trace
   entry per op (one summary entry per batch instead). */
NTSTATUS It8888PortBatch(PDEVICE_CONTEXT ctx, PVOID buf, size_t inLen,
                         size_t outLen, size_t *outBytes)
{
  PIT8888_PORT_BATCH_HEADER hdr = (PIT8888_PORT_BATCH_HEADER)buf;
  PIT8888_PORT_BATCH_OP ops;
  ULONG count, i, totalDelay = 0, reads = 0;
  ULONG *out = (ULONG *)buf;
  BOOLEAN giveValues;

  *outBytes = 0;
  if (!buf || inLen < sizeof(*hdr))
    return STATUS_INVALID_PARAMETER;
  if (hdr->Version != IT8888_BATCH_VERSION || hdr->Flags || hdr->Reserved)
    return STATUS_INVALID_PARAMETER;
  count = hdr->Count;
  if (count > IT8888_BATCH_MAX_OPS ||
      inLen != sizeof(*hdr) + (size_t)count * sizeof(IT8888_PORT_BATCH_OP))
    return STATUS_INVALID_PARAMETER;
  ops = (PIT8888_PORT_BATCH_OP)(hdr + 1);

  for (i = 0; i < count; ++i) {
    if (ops[i].Flags & ~IT8888_BATCH_OP_WRITE || ops[i].Reserved ||
        ops[i].DelayUs > IT8888_BATCH_MAX_DELAY_US ||
        !It8888PortAllowed(ops[i].Port, ops[i].Width))
      return STATUS_INVALID_PARAMETER;
    totalDelay += ops[i].DelayUs;
    if (!(ops[i].Flags & IT8888_BATCH_OP_WRITE))
      reads++;
  }
  if (totalDelay > IT8888_BATCH_MAX_TOTAL_DELAY_US)
    return STATUS_INVALID_PARAMETER;
  giveValues = outLen >= (size_t)count * sizeof(ULONG);
  if (reads && !giveValues)
    return STATUS_BUFFER_TOO_SMALL;

  for (i = 0; i < count; ++i) {
    IT8888_PORT_BATCH_OP op = ops[i]; /* copy: out[i] may share its bytes */
    ULONG v = op.Value;
    PUCHAR p = (PUCHAR)(ULONG_PTR)op.Port;
    KIRQL old;
    LONGLONG t0;
    if (It8888IsSlowLatched(ctx)) {
      /* Part E: the stop latched (maybe on an earlier op): nothing more. */
      It8888Trace(ctx, IT8888_TRACE_INFO, 0xBA7C5100u | (i & 0xFFu), count, 0);
      return STATUS_IO_TIMEOUT;
    }
    t0 = It8888AccBegin(&old);
    if (op.Flags & IT8888_BATCH_OP_WRITE) {
      if (op.Width == 1)
        WRITE_PORT_UCHAR(p, (UCHAR)v);
      else if (op.Width == 2)
        WRITE_PORT_USHORT((PUSHORT)p, (USHORT)v);
      else
        WRITE_PORT_ULONG((PULONG)p, v);
    } else {
      if (op.Width == 1)
        v = READ_PORT_UCHAR(p);
      else if (op.Width == 2)
        v = READ_PORT_USHORT((PUSHORT)p);
      else
        v = READ_PORT_ULONG((PULONG)p);
    }
    (VOID)It8888AccEnd(ctx, t0, old,
                       (op.Flags & IT8888_BATCH_OP_WRITE) ? IT8888_ACC_PORT_WRITE : IT8888_ACC_PORT_READ,
                       op.Port);
    It8888Rule6Note(ctx, op.Port, (op.Flags & IT8888_BATCH_OP_WRITE) != 0);
    if (op.DelayUs)
      KeStallExecutionProcessor(op.DelayUs);
    if (giveValues)
      out[i] = v;
  }
  It8888Trace(ctx, IT8888_TRACE_INFO, 0xBA7C0000u | (count & 0xFFFFu), reads,
              totalDelay);
  if (giveValues)
    *outBytes = (size_t)count * sizeof(ULONG);
  return STATUS_SUCCESS;
}

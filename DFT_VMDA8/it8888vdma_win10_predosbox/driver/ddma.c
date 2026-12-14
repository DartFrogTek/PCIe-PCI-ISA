#include "it8888.h"

static NTSTATUS DdmaBase(PDEVICE_CONTEXT ctx, UCHAR ch, PUSHORT base)
{
  if (ch > 7 || ch == 4)
    return STATUS_INVALID_PARAMETER;
  *base = ctx->DdmaBase[ch];
  if (*base == 0)
    return STATUS_DEVICE_CONFIGURATION_ERROR;
  return STATUS_SUCCESS;
}
static UCHAR BuildCommand(UCHAR dir)
{
  switch (dir)
  {
  case IT8888_DIR_ISA_TO_RAM:
    /* 2026-12-14: was 04h.  8237 command bit 2 is "controller disable"; the
       first floppy DDMA read (ISA->RAM) moved 1-2 bytes and stopped.  The
       Dec 1 FDC driver, which read whole sectors, wrote 00h. */
    return 0x00;
  case IT8888_DIR_RAM_TO_ISA:
    return 0x08; // 8237 read/memory->device-ish
  default:
    return 0x00;
  }
}
static UCHAR BuildMode(UCHAR channel, UCHAR dir)
{
  UCHAR mode = channel & 3;
  if (dir == IT8888_DIR_ISA_TO_RAM)
    mode |= DMA_TRANSFER_WRITE;
  else if (dir == IT8888_DIR_RAM_TO_ISA)
    mode |= DMA_TRANSFER_READ;
  mode |= 0x40; // single transfer as conservative default
  return mode;
}
/*
 * 2026-12-12, two switches (source only; neither proven on hardware yet):
 *
 * IT8888_DDMA_CFG_SETTLE: one throw-away config read of the IT8888 (00h) before
 *   every burst of DDMA-window accesses.  Stage 11 (ddma-step-test) saw the
 *   window answer in microseconds after config cycles and time out (~50 ms,
 *   FF) after an ISA I/O cycle; a bus-3 config cycle is known to clear the
 *   lost-first-config state that an I/O cycle leaves.  Set to 0 to turn off.
 *
 * IT8888_DDMA_MASK_FIX: IT8888G datasheet p.39: a write to +Fh goes to the
 *   8237 single-channel mask register "w/ shifting data bit<0> to bit<2>", so
 *   bit 0 is the mask bit.  The finish used to write 04h (bit 0 clear), which
 *   UNMASKS the finished channel until the master clear after it.  1 = write
 *   01h (mask), 0 = the old 04h.
 */
#ifndef IT8888_DDMA_CFG_SETTLE
#define IT8888_DDMA_CFG_SETTLE 1
#endif
#ifndef IT8888_DDMA_MASK_FIX
#define IT8888_DDMA_MASK_FIX 0
#endif
#if IT8888_DDMA_MASK_FIX
#define IT8888_DDMA_MASK_SET 0x01
#else
#define IT8888_DDMA_MASK_SET 0x04
#endif
ULONG It8888DdmaFeatures(VOID)
{
  return IT8888_FEATURE_CFG_SETTLE
#if IT8888_DDMA_CFG_SETTLE
         | IT8888_FEATURE_DDMA_CFG_SETTLE
#endif
#if IT8888_DDMA_MASK_FIX
         | IT8888_FEATURE_DDMA_MASK_FIX
#endif
         | IT8888_FEATURE_DDMA_AUTOINIT
         | It8888SafeFeatures()   /* 2026-12-14 switches (device.c) */
      ;
}

/* IT8888_SAFE_CHANNEL_ALLOW (2026-12-14): may this channel be unmasked?  Only
   channels whose DREQ has a source on the board (rev 00: 1 and 3, rule 3).
   Unmasking a channel with a floating DREQ froze the bus. */
static BOOLEAN DdmaUnmaskAllowed(PDEVICE_CONTEXT ctx, UCHAR ch)
{
#if IT8888_SAFE_CHANNEL_ALLOW
  if (ch < 8 && (ctx->ChannelAllowMask & (1u << ch)))
    return TRUE;
  ctx->RefusedChannel++;
  It8888Trace(ctx, IT8888_TRACE_ERROR, 0xDD0000C0u | ch, ctx->ChannelAllowMask, 0);
  return FALSE;
#else
  UNREFERENCED_PARAMETER(ctx);
  UNREFERENCED_PARAMETER(ch);
  return TRUE;
#endif
}
/* Callable at <= DISPATCH_LEVEL (the interrupt DPC's auto-finish uses it):
   BUS_INTERFACE_STANDARD GetBusData may be called at IRQL <= DISPATCH_LEVEL,
   and It8888Trace is already used from the DPC. */
/* Part E (IT8888_SAFE_SLOW_LATCH): the settle read is also the gate before a
   DDMA-window burst.  FALSE = stop before the window: the stop was already
   latched (no access made), or this read itself was slow in mode LATCH (it
   latched it).  In mode RECORD a slow settle is counted and the burst goes on
   as before. */
static BOOLEAN DdmaSettle(PDEVICE_CONTEXT ctx)
{
#if IT8888_DDMA_CFG_SETTLE
  ULONG v = 0;
  NTSTATUS st = It8888PciReadRaw(ctx, 0x00, 4, &v);
#if IT8888_SAFE_SLOW_LATCH
  if (st == STATUS_IO_TIMEOUT)
    return FALSE;
  if (st != STATUS_DEVICE_NOT_READY && ctx->LastAccessUs >= ctx->Safety.SlowUs) {
    ctx->Safety.GateStops++;
    It8888Trace(ctx, IT8888_TRACE_ERROR, 0x6A7E0000u | ctx->Ddma.Channel,
                ctx->LastAccessUs, v);
    if (ctx->Safety.SlowMode == IT8888_SLOW_LATCH)
      return FALSE;
  }
#else
  UNREFERENCED_PARAMETER(st);
#endif
  return TRUE;
#else
  return !It8888IsSlowLatched(ctx);
#endif
}
static NTSTATUS WriteDdma8(PDEVICE_CONTEXT ctx, USHORT base, UCHAR off,
                           UCHAR val)
{
  return It8888PortWrite(ctx, (USHORT)(base + off), 1, val);
}
static NTSTATUS ReadDdma8(PDEVICE_CONTEXT ctx, USHORT base, UCHAR off,
                          PUCHAR val)
{
  ULONG v;
  NTSTATUS st = It8888PortRead(ctx, (USHORT)(base + off), 1, &v);
  *val = (UCHAR)v;
  return st;
}

VOID It8888DdmaStatus(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS s)
{
  RtlZeroMemory(s, sizeof(*s));
  s->Armed = ctx->Ddma.Armed;
  s->Channel = ctx->Ddma.Channel;
  s->Direction = ctx->Ddma.Direction;
  s->LastCommand = ctx->Ddma.LastCommand;
  s->Count = ctx->Ddma.Count;
  s->Flags = ctx->Ddma.Flags;
  s->LogicalAddress = ctx->Ddma.Logical.QuadPart;
  s->Base = ctx->Ddma.Base;
  s->StatusReg = ctx->Ddma.StatusReg;
  s->ModeReg = ctx->Ddma.ModeReg;
  s->CompletionCount = ctx->Ddma.CompletionCount;
  s->ErrorCount = ctx->Ddma.ErrorCount;
  ULONG cs = 0;
  if (NT_SUCCESS(It8888PciRead(ctx, 0x04, 4, &cs)))
    s->LastPciStatus = cs >> 16;
}


static VOID DdmaFillCachedStatus(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS status)
{
    RtlZeroMemory(status, sizeof(*status));
    status->Armed = ctx->Ddma.Armed;
    status->Channel = ctx->Ddma.Channel;
    status->Direction = ctx->Ddma.Direction;
    status->LastCommand = ctx->Ddma.LastCommand;
    status->Count = ctx->Ddma.Count;
    status->Flags = ctx->Ddma.Flags;
    status->LogicalAddress = ctx->Ddma.Logical.QuadPart;
    status->Base = ctx->Ddma.Base;
    status->StatusReg = ctx->Ddma.StatusReg;
    status->ModeReg = ctx->Ddma.ModeReg;
    status->CompletionCount = ctx->Ddma.CompletionCount;
    status->ErrorCount = ctx->Ddma.ErrorCount;
    status->LastPciStatus = 0; /* cached-only path: no post-arm PCI config read */
}
NTSTATUS It8888DdmaArm(PDEVICE_CONTEXT ctx, PIT8888_DDMA_REQUEST req, PIT8888_DDMA_STATUS status)
{
    NTSTATUS st = STATUS_SUCCESS;
    PHYSICAL_ADDRESS addr;
    ULONG countMinus1;
    USHORT base = 0;
    UCHAR cmd = 0x00;
    UCHAR mode;

#define TRY_DDMA(x) do { st = (x); if (!NT_SUCCESS(st)) goto out_unlock; } while (0)

    /*
       Accept both allocation backends:
         - WDF common buffer: CommonBuffer != NULL, Va != NULL
         - low ISA/8237 bring-up buffer: CommonBuffer == NULL, Va != NULL
       The DDMA programming path only needs the bus/logical physical address,
       size, and CPU VA for fill/dump helpers.
    */
    if (!ctx->Dma.Va || ctx->Dma.Size == 0)
        return STATUS_DEVICE_NOT_READY;

    if (!req || !status)
        return STATUS_INVALID_PARAMETER;

    if (req->Channel > 7 || req->Channel == 4)
        return STATUS_INVALID_PARAMETER;

    if (req->Direction > 2)
        return STATUS_INVALID_PARAMETER;

    if (req->Count == 0 || req->Count > 0x10000)
        return STATUS_INVALID_PARAMETER;

    if (req->BufferOffset > ctx->Dma.Size)
        return STATUS_INVALID_PARAMETER;

    if (req->Count > (ctx->Dma.Size - req->BufferOffset))
        return STATUS_INVALID_PARAMETER;

    addr.QuadPart = ctx->Dma.Logical.QuadPart + req->BufferOffset;
    countMinus1 = req->Count - 1;
    mode = BuildMode(req->Channel, req->Direction);
    if (req->Flags & IT8888_DDMA_FLAG_AUTOINIT)
        mode |= 0x10; /* 8237 mode bit 4: auto-initialize at TC */

    /* Refused before any hardware access (dry runs touch no hardware). */
    if ((req->Flags & IT8888_DDMA_FLAG_UNMASK) && !(req->Flags & IT8888_DDMA_FLAG_DRY_RUN) &&
        !DdmaUnmaskAllowed(ctx, req->Channel))
        return STATUS_ACCESS_DENIED;

    if (req->Flags & IT8888_DDMA_FLAG_DRY_RUN) {
        RtlZeroMemory(&ctx->Ddma, sizeof(ctx->Ddma));
        ctx->Ddma.Armed = 1;
        ctx->Ddma.Channel = req->Channel;
        ctx->Ddma.Direction = req->Direction;
        ctx->Ddma.Count = req->Count;
        ctx->Ddma.Flags = req->Flags;
        ctx->Ddma.Logical = addr;
        ctx->Ddma.Base = ctx->DdmaBase[req->Channel];
        ctx->Ddma.LastCommand = cmd;
        ctx->Ddma.ModeReg = mode;
        ctx->Ddma.StatusReg = 0;
        It8888Trace(ctx, IT8888_TRACE_DDMA,
                    0xD0000000u | req->Channel | ((ULONG)req->Direction << 8),
                    addr.QuadPart, req->Count);
        DdmaFillCachedStatus(ctx, status);
        return STATUS_SUCCESS;
    }

    if (addr.QuadPart > 0xffffffffULL)
        return STATUS_INVALID_PARAMETER;

    if (!(req->Flags & IT8888_DDMA_FLAG_ALLOW_32BIT) &&
        addr.QuadPart >= 0x01000000ULL)
        return STATUS_INVALID_PARAMETER;

    if (!(req->Flags & IT8888_DDMA_FLAG_NO_CFG_INIT)) {
        st = It8888ApplyDefaultInit(ctx);
        if (!NT_SUCCESS(st))
            return st;
    }

    st = DdmaBase(ctx, req->Channel, &base);
    if (!NT_SUCCESS(st))
        return st;

    WdfWaitLockAcquire(ctx->HwLock, NULL);

    if (!DdmaSettle(ctx)) {          /* Part E gate: nothing armed */
        st = STATUS_IO_TIMEOUT;
        goto out_unlock;
    }
    if (req->Flags & IT8888_DDMA_FLAG_MASTER_CLEAR)
        TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_MASTERCLR, 0x00));

    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_ADDR0,  (UCHAR)(addr.QuadPart)));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_ADDR1,  (UCHAR)(addr.QuadPart >> 8)));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_ADDR2,  (UCHAR)(addr.QuadPart >> 16)));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_ADDR3,  (UCHAR)(addr.QuadPart >> 24)));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_COUNT0, (UCHAR)(countMinus1)));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_COUNT1, (UCHAR)(countMinus1 >> 8)));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_COMMAND, cmd));
    TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_MODE, mode));

    if (req->Flags & IT8888_DDMA_FLAG_UNMASK)
        TRY_DDMA(WriteDdma8(ctx, base, IT8888_DDMA_REG_MASK, 0x00));

    RtlZeroMemory(&ctx->Ddma, sizeof(ctx->Ddma));
    ctx->Ddma.Armed = 1;
    ctx->Ddma.Channel = req->Channel;
    ctx->Ddma.Direction = req->Direction;
    ctx->Ddma.Count = req->Count;
    ctx->Ddma.Flags = req->Flags;
    ctx->Ddma.Logical = addr;
    ctx->Ddma.Base = base;
    ctx->Ddma.LastCommand = cmd;
    ctx->Ddma.ModeReg = mode;
    ctx->Ddma.StatusReg = 0;

    It8888Trace(ctx, IT8888_TRACE_DDMA,
                req->Channel | ((ULONG)req->Direction << 8),
                addr.QuadPart, req->Count);

out_unlock:
    if (!NT_SUCCESS(st)) {
        ctx->Ddma.ErrorCount++;
        It8888Trace(ctx, IT8888_TRACE_ERROR, 0xDD000001u | req->Channel, (ULONGLONG)st, 0);
    }
    DdmaFillCachedStatus(ctx, status);
    WdfWaitLockRelease(ctx->HwLock);
#undef TRY_DDMA
    return st;
}

NTSTATUS It8888DdmaStart(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS status)
{
    NTSTATUS st = STATUS_SUCCESS;

    if (!status)
        return STATUS_INVALID_PARAMETER;

    WdfWaitLockAcquire(ctx->HwLock, NULL);

    if (!ctx->Ddma.Armed || ctx->Ddma.Base == 0) {
        st = STATUS_DEVICE_NOT_READY;
        goto out_unlock;
    }
    if (!DdmaUnmaskAllowed(ctx, ctx->Ddma.Channel)) {
        st = STATUS_ACCESS_DENIED;
        goto out_unlock;
    }

    if (!DdmaSettle(ctx)) {          /* Part E gate: not started */
        st = STATUS_IO_TIMEOUT;
        goto out_unlock;
    }
    st = WriteDdma8(ctx, ctx->Ddma.Base, IT8888_DDMA_REG_MASK, 0x00);
    if (!NT_SUCCESS(st)) {
        ctx->Ddma.ErrorCount++;
        It8888Trace(ctx, IT8888_TRACE_ERROR, 0xDD000002u | ctx->Ddma.Channel, (ULONGLONG)st, 0);
        goto out_unlock;
    }

    It8888Trace(ctx, IT8888_TRACE_DDMA,
                0x51000000u | ctx->Ddma.Channel | ((ULONG)ctx->Ddma.Direction << 8),
                ctx->Ddma.Logical.QuadPart, ctx->Ddma.Count);

out_unlock:
    DdmaFillCachedStatus(ctx, status);
    WdfWaitLockRelease(ctx->HwLock);
    return st;
}

/*
 * 2026-12-01 finding (PicoGUS ch1 RAM->ISA, 4096 bytes, verified a5 pattern in
 * GUS DRAM): after the transfer reaches TC the IT8888 stops claiming its DDMA
 * slave window AND its config space.  A read of +0..+5 then returns FF and the
 * next access hard-freezes the box.  Posted writes still get through, and a
 * MASTER CLEAR brings the device back.  Rules implemented here:
 *   - It8888DdmaFinishRaw(): mask (+F) then master clear (+D), nothing else.
 *     Callable from the interrupt DPC (no waitlock).
 *   - It8888DdmaFinish(): the IOCTL version; takes the lock, runs the raw
 *     sequence, then does ONE config read to prove the device answers again.
 *   - DDMA_R8 / DDMA_PROBE / DDMA_POLL refuse with STATUS_DEVICE_BUSY while a
 *     channel is armed and not yet finished.  Use device-side completion
 *     (GF1 reg 41h bit 6, SB DSP IRQ) instead of reading the slave window.
 */
BOOLEAN It8888DdmaFinishRaw(PDEVICE_CONTEXT ctx)
{
    /* Part E: latched, or the settle (gate) was slow in mode LATCH: no window
       write, the channel is left as it is (the 19:51 freeze was this chain
       run on a slow IT8888).  Recovery is a power-off. */
    if (It8888IsSlowLatched(ctx) || (ctx->Ddma.Base != 0 && !DdmaSettle(ctx))) {
        It8888Trace(ctx, IT8888_TRACE_ERROR, 0xF1510000u | ctx->Ddma.Channel, ctx->Ddma.Base, 0);
        return FALSE;
    }
    if (ctx->Ddma.Base != 0) {
        (VOID)WriteDdma8(ctx, ctx->Ddma.Base, IT8888_DDMA_REG_MASK, IT8888_DDMA_MASK_SET); /* mask this channel (see IT8888_DDMA_MASK_FIX) */
        (VOID)WriteDdma8(ctx, ctx->Ddma.Base, IT8888_DDMA_REG_MASTERCLR, 0x00); /* clear state/flip-flop */
    }
    ctx->Ddma.Armed = 0;
    ctx->Ddma.CompletionCount++;
    It8888Trace(ctx, IT8888_TRACE_DDMA, 0xF1000000u | ctx->Ddma.Channel, ctx->Ddma.Base, 0);
    return TRUE;
}

NTSTATUS It8888DdmaFinish(PDEVICE_CONTEXT ctx, PIT8888_DDMA_FINISH_RESULT res)
{
    ULONG cs = 0xFFFFFFFFul;

    if (!res)
        return STATUS_INVALID_PARAMETER;

    WdfWaitLockAcquire(ctx->HwLock, NULL);
    RtlZeroMemory(res, sizeof(*res));
    res->WasArmed = ctx->Ddma.Armed;
    res->Channel = ctx->Ddma.Channel;
    res->Base = ctx->Ddma.Base;

    if (!It8888DdmaFinishRaw(ctx)) {
        res->AutoFinishCount = ctx->Ddma.AutoFinishCount;
        WdfWaitLockRelease(ctx->HwLock);
        return STATUS_IO_TIMEOUT;   /* Part E: stopped before the window */
    }

    /*
     * 2026-12-01, chunk 12 of a 28-chunk stream: TC seen, finish written, the
     * immediate config read returned FF, and the device was fine afterwards.
     * The GF1 reports TC when it sees the pulse on ISA; the IT8888 is still
     * completing the PCI side and retrying cycles aimed at it for a short
     * window.  So: wait, and retry the read instead of declaring it dead.
     */
    {
        ULONG tries;
        LARGE_INTEGER d;
        d.QuadPart = -10 * 10000ll;   /* 10 ms */
        for (tries = 0; tries < 20; tries++) {
            if (It8888IsSlowLatched(ctx))
                break;              /* Part E: no more config reads */
            cs = 0xFFFFFFFFul;
            (VOID)It8888PciRead(ctx, 0x04, 4, &cs);
            if (cs != 0xFFFFFFFFul)
                break;
            KeDelayExecutionThread(KernelMode, FALSE, &d);
        }
        res->ReadRetries = tries;
    }
    res->CfgCmdStatus = cs;

    /* Retry/discard overflow are write-1-to-clear status bits in 0x54; clear them
       so a retry storm during the transfer does not leave sticky state. */
    if (cs != 0xFFFFFFFFul) {
        ULONG v54 = 0;
        if (NT_SUCCESS(It8888PciRead(ctx, IT8888_CFG_54, 4, &v54))) {
            res->Cfg54Before = v54;
            if (v54 & 0x00004040ul) {
                (VOID)It8888PciWrite(ctx, IT8888_CFG_54, 4, v54 | 0x00004040ul);
            }
        }
    }
    res->AutoFinishCount = ctx->Ddma.AutoFinishCount;
    WdfWaitLockRelease(ctx->HwLock);

    /* Always succeed so the result (and cfg04) reaches user mode. */
    return STATUS_SUCCESS;
}

NTSTATUS It8888DdmaPoll(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS status)
{
    NTSTATUS st = STATUS_SUCCESS;
    UCHAR s = 0;

    if (!status)
        return STATUS_INVALID_PARAMETER;

    WdfWaitLockAcquire(ctx->HwLock, NULL);

    if (ctx->Ddma.Armed && ctx->Ddma.Base != 0) {
        /*
           Reading the slave window of a live channel is what froze the machine
           on 2026-12-01.  Return the cached status; use ddma-finish first.
        */
        DdmaFillCachedStatus(ctx, status);
        WdfWaitLockRelease(ctx->HwLock);
        return STATUS_DEVICE_BUSY;
    }

    /* Not armed: a single +08 status read is harmless and useful after finish. */
    if (ctx->Ddma.Base != 0) {
        DdmaSettle(ctx);
        st = ReadDdma8(ctx, ctx->Ddma.Base, IT8888_DDMA_REG_COMMAND, &s);
        if (NT_SUCCESS(st)) {
            ctx->Ddma.StatusReg = s;
        } else {
            ctx->Ddma.ErrorCount++;
            It8888Trace(ctx, IT8888_TRACE_ERROR, 0xDD000003u | ctx->Ddma.Channel, (ULONGLONG)st, 0);
        }
    }

    DdmaFillCachedStatus(ctx, status);

    WdfWaitLockRelease(ctx->HwLock);
    return st;
}

VOID It8888DdmaClear(PDEVICE_CONTEXT ctx)
{
  if (ctx->Ddma.Base) {
    DdmaSettle(ctx);
    WriteDdma8(ctx, ctx->Ddma.Base, IT8888_DDMA_REG_MASTERCLR, 0x00);
  }
  RtlZeroMemory(&ctx->Ddma, sizeof(ctx->Ddma));
  It8888Trace(ctx, IT8888_TRACE_DDMA, 0xFFFF0001, 0, 0);
}

NTSTATUS It8888PanicReset(PDEVICE_CONTEXT ctx)
{
  DdmaSettle(ctx);
  for (int i = 0; i < 8; i++)
    if (ctx->DdmaBase[i])
      WriteDdma8(ctx, ctx->DdmaBase[i], IT8888_DDMA_REG_MASTERCLR, 0x00);
  It8888DdmaClear(ctx);
  Vdma8237Reset(ctx);
  It8888ClearErrors(ctx);
  return STATUS_SUCCESS;
}

NTSTATUS It8888DdmaRead8Raw(PDEVICE_CONTEXT ctx, PIT8888_DDMA_REG8 op)
{
    if (op->Offset > 0x0F)
        return STATUS_INVALID_PARAMETER;

    /* No reads of a live channel's window: ddma-finish first. */
    if (ctx->Ddma.Armed && op->Channel == ctx->Ddma.Channel)
        return STATUS_DEVICE_BUSY;

    USHORT base;
    NTSTATUS st = DdmaBase(ctx, op->Channel, &base);
    if (!NT_SUCCESS(st))
        return st;

    UCHAR value = 0;
    WdfWaitLockAcquire(ctx->HwLock, NULL);
    DdmaSettle(ctx);
    st = ReadDdma8(ctx, base, op->Offset, &value);
    WdfWaitLockRelease(ctx->HwLock);

    if (!NT_SUCCESS(st))
        return st;

    op->Value = value;
    op->Base = base;
    op->Port = (USHORT)(base + op->Offset);

    It8888Trace(ctx, IT8888_TRACE_DDMA, 0x52000000u | op->Channel | ((ULONG)op->Offset << 8), value, op->Port);
    return STATUS_SUCCESS;
}

NTSTATUS It8888DdmaWrite8Raw(PDEVICE_CONTEXT ctx, PIT8888_DDMA_REG8 op)
{
    if (op->Offset > 0x0F)
        return STATUS_INVALID_PARAMETER;

    USHORT base;
    NTSTATUS st = DdmaBase(ctx, op->Channel, &base);
    if (!NT_SUCCESS(st))
        return st;

    WdfWaitLockAcquire(ctx->HwLock, NULL);
    DdmaSettle(ctx);
    st = WriteDdma8(ctx, base, op->Offset, op->Value);
    WdfWaitLockRelease(ctx->HwLock);

    if (!NT_SUCCESS(st))
        return st;

    op->Base = base;
    op->Port = (USHORT)(base + op->Offset);

    It8888Trace(ctx, IT8888_TRACE_DDMA, 0x57000000u | op->Channel | ((ULONG)op->Offset << 8), op->Value, op->Port);
    return STATUS_SUCCESS;
}

NTSTATUS It8888DdmaProbe(PDEVICE_CONTEXT ctx, PIT8888_DDMA_PROBE probe)
{
    USHORT base;
    NTSTATUS st;

    if (ctx->Ddma.Armed && probe->Channel == ctx->Ddma.Channel)
        return STATUS_DEVICE_BUSY;

    st = DdmaBase(ctx, probe->Channel, &base);
    if (!NT_SUCCESS(st))
        return st;

    probe->Base = base;
    probe->FirstPort = base;

    UCHAR count = probe->Count;
    if (count == 0 || count > 16)
        count = 16;
    probe->Count = count;

    WdfWaitLockAcquire(ctx->HwLock, NULL);
    DdmaSettle(ctx);
    for (UCHAR i = 0; i < count; ++i) {
        UCHAR v = 0;
        st = ReadDdma8(ctx, base, i, &v);
        if (!NT_SUCCESS(st)) {
            WdfWaitLockRelease(ctx->HwLock);
            return st;
        }
        probe->Values[i] = v;
    }
    WdfWaitLockRelease(ctx->HwLock);

    It8888Trace(ctx, IT8888_TRACE_DDMA, 0x50524F42u, base, count);
    return STATUS_SUCCESS;
}





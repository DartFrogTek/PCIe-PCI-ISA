#include "it8888.h"

#define GET_IN(type, name)                                        \
  type *name = NULL;                                              \
  size_t inLen = 0;                                               \
  status = WdfRequestRetrieveInputBuffer(Request, sizeof(type),   \
                                         (PVOID *)&name, &inLen); \
  if (!NT_SUCCESS(status))                                        \
  break
#define GET_OUT(type, name)                                         \
  type *name = NULL;                                                \
  size_t outLen = 0;                                                \
  status = WdfRequestRetrieveOutputBuffer(Request, sizeof(type),    \
                                          (PVOID *)&name, &outLen); \
  if (!NT_SUCCESS(status))                                          \
  break
#define COMPLETE(sz) \
  do                 \
  {                  \
    info = (sz);     \
  } while (0)

/* 2026-12-14: IOCTLs that touch no hardware (no config or port cycle) and
   change no hardware state.  Any handle may call them, owner or not
   (IT8888_SAFE_SINGLE_OWNER).  Everything else claims ownership. */
static BOOLEAN It8888IoctlIsHardwareFree(ULONG code)
{
  switch (code) {
  case IOCTL_IT8888_GET_FEATURES:
  case IOCTL_IT8888_GET_STATE:
  case IOCTL_IT8888_GET_SAFETY:   /* Part E; SET_SAFETY claims ownership */
  case IOCTL_IT8888_IRQ_STATUS:
  case IOCTL_IT8888_TRACE_GET:
  case IOCTL_IT8888_DMA_INFO:
  case IOCTL_IT8888_8237_SNAPSHOT:
  case IOCTL_IT8888_WAIT_IRQ:
    return TRUE;
  default:
    return FALSE;
  }
}

#if IT8888_SAFE_NO_FREE_ARMED
/* A live (not dry-run) arm, or one a closed owner left behind. */
static BOOLEAN It8888ArmLiveOrAbandoned(PDEVICE_CONTEXT ctx)
{
  return (ctx->Ddma.Armed && !(ctx->Ddma.Flags & IT8888_DDMA_FLAG_DRY_RUN)) || ctx->Abandoned;
}
#endif

#if IT8888_SAFE_WAITIRQ_PARALLEL
/* WAIT_IRQ, forwarded from the sequential queue to the parallel WaitQueue. */
VOID It8888EvtIoWaitIrq(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength,
                        size_t InputBufferLength, ULONG IoControlCode)
{
  PDEVICE_CONTEXT ctx = DeviceGetContext(WdfIoQueueGetDevice(Queue));
  PIT8888_WAIT_IRQ_REQUEST in = NULL;
  size_t inLen = 0;
  NTSTATUS status;
  UNREFERENCED_PARAMETER(OutputBufferLength);
  UNREFERENCED_PARAMETER(InputBufferLength);
  UNREFERENCED_PARAMETER(IoControlCode);
  status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, &inLen);
  if (NT_SUCCESS(status)) {
    LARGE_INTEGER timeout;
    timeout.QuadPart = -((LONGLONG)in->TimeoutMs * 10000LL);
    status = KeWaitForSingleObject(&ctx->IrqEvent, Executive, KernelMode,
                                   FALSE, in->TimeoutMs ? &timeout : NULL);
  }
  WdfRequestComplete(Request, status);
}
#endif

VOID It8888EvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request,
                              size_t OutputBufferLength,
                              size_t InputBufferLength, ULONG IoControlCode)
{
  UNREFERENCED_PARAMETER(OutputBufferLength);
  UNREFERENCED_PARAMETER(InputBufferLength);
  PDEVICE_CONTEXT ctx = DeviceGetContext(WdfIoQueueGetDevice(Queue));
  NTSTATUS status = STATUS_SUCCESS;
  size_t info = 0;
  WDFFILEOBJECT file = WdfRequestGetFileObject(Request);

  do
  {
    /* IT8888_SAFE_SINGLE_OWNER (2026-12-14): one handle at a time owns the
       hardware IOCTLs; another gets ERROR_SHARING_VIOLATION (32). */
    if (!It8888IoctlIsHardwareFree(IoControlCode) && !It8888ClaimOwner(ctx, file)) {
      status = STATUS_SHARING_VIOLATION;
      break;
    }
    /* Part E (IT8888_SAFE_SLOW_LATCH): once a slow access latched the stop,
       every IOCTL that would reach the bus fails before it does, for every
       handle, until SET_SAFETY clears it or the driver restarts. */
    if (It8888IsSlowLatched(ctx) && !It8888IoctlIsHostOnly(IoControlCode)) {
      ctx->Safety.SlowRefused++;
      status = STATUS_IO_TIMEOUT;
      break;
    }
    /* Part E (IT8888_SAFE_RULE6): counts; refuses only in mode REFUSE. */
    if (!It8888Rule6Check(ctx, IoControlCode)) {
      status = STATUS_RETRY;
      break;
    }
    switch (IoControlCode)
    {
    case IOCTL_IT8888_GET_SAFETY:
    {
      GET_OUT(IT8888_SAFETY, out);
      It8888GetSafety(ctx, out);
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_SET_SAFETY:
    {
      GET_IN(IT8888_SAFETY, in);
      GET_OUT(IT8888_SAFETY, out);
      if (out != in)
        *out = *in;        /* METHOD_BUFFERED: the same system buffer */
      status = It8888SetSafety(ctx, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_GET_STATE:
    {
      GET_OUT(IT8888_STATE, out);
      It8888GetState(ctx, file, out);
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_PCI_CFGRW: {
    GET_IN(IT8888_PCI_CFG_RW, in);
    GET_OUT(IT8888_PCI_CFG_RW, out);
    *out = *in;
    status = It8888PciCfgRwBdf(out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
}
case IOCTL_IT8888_BRIDGE_IOWIN: {
    GET_IN(IT8888_BRIDGE_IOWIN, in);
    GET_OUT(IT8888_BRIDGE_IOWIN, out);
    *out = *in;
    status = It8888BridgeSetIoWindow(out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
} case IOCTL_IT8888_PCI_DUMPCFG: {
    GET_IN(IT8888_PCI_CFG_DUMP, in);
    GET_OUT(IT8888_PCI_CFG_DUMP, out);
    *out = *in;
    status = It8888PciDumpCfgBdf(out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
} case IOCTL_IT8888_GET_INFO:
    {
      GET_OUT(IT8888_INFO, o);
      status = It8888GetInfo(ctx, o);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*o));
      break;
    }
    case IOCTL_IT8888_CFG_READ:
    {
      GET_IN(IT8888_CFG_ACCESS, in);
      GET_OUT(IT8888_CFG_ACCESS, out);
      *out = *in;
      status = (in->Reserved & IT8888_CFG_FLAG_RAW)
                   ? It8888PciReadRaw(ctx, in->Offset, in->Width, &out->Value)
                   : It8888PciRead(ctx, in->Offset, in->Width, &out->Value);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      /* Part E: a gate read that answered (armed) ends the pending write, as
         the backend's gate does. */
      if (NT_SUCCESS(status) && ctx->Ddma.Armed)
        It8888Rule6FinishDone(ctx, out->Value != 0xFFFFFFFFul);
      break;
    }
    case IOCTL_IT8888_CFG_WRITE:
    {
      GET_IN(IT8888_CFG_ACCESS, in);
      status = (in->Reserved & IT8888_CFG_FLAG_RAW)
                   ? It8888PciWriteRaw(ctx, in->Offset, in->Width, in->Value)
                   : It8888PciWrite(ctx, in->Offset, in->Width, in->Value);
      break;
    }
    case IOCTL_IT8888_PORT_READ:
    {
      GET_IN(IT8888_PORT_ACCESS, in);
      GET_OUT(IT8888_PORT_ACCESS, out);
      *out = *in;
      status = It8888PortRead(ctx, in->Port, in->Width, &out->Value);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_PORT_WRITE:
    {
      GET_IN(IT8888_PORT_ACCESS, in);
      status = It8888PortWrite(ctx, in->Port, in->Width, in->Value);
      break;
    }
    case IOCTL_IT8888_GET_FEATURES:
    {
      GET_OUT(ULONG, f);
      *f = It8888DdmaFeatures();
      COMPLETE(sizeof(*f));
      break;
    }
    case IOCTL_IT8888_PORT_BATCH:
    {
      /* METHOD_BUFFERED: in and out share one system buffer. */
      PVOID buf = NULL;
      size_t inLen = 0, done = 0;
      status = WdfRequestRetrieveInputBuffer(Request, sizeof(IT8888_PORT_BATCH_HEADER),
                                             &buf, &inLen);
      if (!NT_SUCCESS(status))
        break;
      status = It8888PortBatch(ctx, buf, InputBufferLength, OutputBufferLength, &done);
      if (NT_SUCCESS(status))
        COMPLETE(done);
      break;
    }
    case IOCTL_IT8888_INIT_DEFAULT:
    {
      status = It8888ApplyDefaultInit(ctx);
      break;
    }
    case IOCTL_IT8888_DMA_ALLOC:
    {
#if IT8888_SAFE_NO_FREE_ARMED
      /* An allocation replaces (frees) the buffer a live channel reads. */
      if (It8888ArmLiveOrAbandoned(ctx)) {
        ctx->RefusedFreeArmed++;
        status = STATUS_DEVICE_BUSY;
        break;
      }
#endif
      GET_IN(IT8888_DMA_ALLOC_REQUEST, in);
      GET_OUT(IT8888_DMA_INFO, out);
      status = It8888DmaAllocate(ctx, in->Size, in->Reserved, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_DMA_FILL: {
    GET_IN(IT8888_DMA_MEMOP, in);
    status = It8888DmaFill(ctx, in);
    break;
}
case IOCTL_IT8888_DMA_WRITE: {
    GET_IN(IT8888_DMA_WRITE, in);
    status = It8888DmaWrite(ctx, in);
    break;
}case IOCTL_IT8888_DMA_DUMP: {
    GET_IN(IT8888_DMA_DUMP, in);
    GET_OUT(IT8888_DMA_DUMP, out);
    *out = *in;
    status = It8888DmaDump(ctx, out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
}
case IOCTL_IT8888_DMA_CHECK: {
    GET_IN(IT8888_DMA_CHECK, in);
    GET_OUT(IT8888_DMA_CHECK, out);
    *out = *in;
    status = It8888DmaCheck(ctx, out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
} case IOCTL_IT8888_DMA_FREE:
    {
#if IT8888_SAFE_NO_FREE_ARMED
      if (It8888ArmLiveOrAbandoned(ctx)) {
        ctx->RefusedFreeArmed++;
        status = STATUS_DEVICE_BUSY;
        break;
      }
#endif
      It8888DmaFree(ctx);
      break;
    }
    case IOCTL_IT8888_DMA_INFO:
    {
      GET_OUT(IT8888_DMA_INFO, out);
      status = It8888DmaInfo(ctx, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_8237_RESET:
    {
      Vdma8237Reset(ctx);
      break;
    }
    case IOCTL_IT8888_8237_OUT:
    {
      GET_IN(IT8888_8237_PORT_OP, in);
      status = Vdma8237Out(ctx, in->Port, in->Value);
      break;
    }
    case IOCTL_IT8888_8237_IN:
    {
      GET_IN(IT8888_8237_PORT_OP, in);
      GET_OUT(IT8888_8237_PORT_OP, out);
      *out = *in;
      status = Vdma8237In(ctx, in->Port, &out->Value);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_8237_SNAPSHOT:
    {
      GET_OUT(IT8888_8237_SNAPSHOT, out);
      Vdma8237Snapshot(ctx, out);
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_8237_PREPARE:
    {
      GET_IN(IT8888_8237_PREPARE, in);
      GET_OUT(IT8888_8237_PREPARE, out);
      status = Vdma8237Prepare(ctx, in->Channel, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_DDMA_ARM:
    {
      GET_IN(IT8888_DDMA_REQUEST, in);
      GET_OUT(IT8888_DDMA_STATUS, out);
#if IT8888_SAFE_CLOSE
      /* A closed owner left a channel armed: the card may still be on it.
         No new arm until DDMA_FINISH / DDMA_CLEAR / PANIC_RESET (a deliberate
         recovery step) or a driver restart (power-off). */
      if (ctx->Abandoned && !(in->Flags & IT8888_DDMA_FLAG_DRY_RUN)) {
        status = STATUS_DEVICE_BUSY;
        break;
      }
#endif
      status = It8888DdmaArm(ctx, in, out);
      if (NT_SUCCESS(status)) {
        WdfSpinLockAcquire(ctx->OwnerLock);
        ctx->ArmedBy = file;
        WdfSpinLockRelease(ctx->OwnerLock);
        COMPLETE(sizeof(*out));
      }
      break;
    }
    case IOCTL_IT8888_DDMA_START:
    {
      GET_OUT(IT8888_DDMA_STATUS, out);
      status = It8888DdmaStart(ctx, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_DDMA_POLL:
    {
      GET_OUT(IT8888_DDMA_STATUS, out);
      status = It8888DdmaPoll(ctx, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_DDMA_R8: {
    GET_IN(IT8888_DDMA_REG8, in);
    GET_OUT(IT8888_DDMA_REG8, out);
    *out = *in;
    status = It8888DdmaRead8Raw(ctx, out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
}
case IOCTL_IT8888_DDMA_W8: {
    GET_IN(IT8888_DDMA_REG8, in);
    GET_OUT(IT8888_DDMA_REG8, out);
    *out = *in;
    status = It8888DdmaWrite8Raw(ctx, out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
}
case IOCTL_IT8888_DDMA_PROBE: {
    GET_IN(IT8888_DDMA_PROBE, in);
    GET_OUT(IT8888_DDMA_PROBE, out);
    *out = *in;
    status = It8888DdmaProbe(ctx, out);
    if (NT_SUCCESS(status)) COMPLETE(sizeof(*out));
    break;
} case IOCTL_IT8888_DDMA_STATUS:
    {
      GET_OUT(IT8888_DDMA_STATUS, out);
      It8888DdmaStatus(ctx, out);
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_DDMA_CLEAR:
    {
      It8888DdmaClear(ctx);
      ctx->Abandoned = FALSE;
      break;
    }
    case IOCTL_IT8888_DDMA_FINISH:
    {
      GET_OUT(IT8888_DDMA_FINISH_RESULT, out);
      status = It8888DdmaFinish(ctx, out);
      if (status == STATUS_IO_TIMEOUT)
        break;             /* Part E gate: nothing written, channel and abandon record kept */
      It8888Rule6FinishDone(ctx, out->CfgCmdStatus != 0xFFFFFFFFul);
      ctx->Abandoned = FALSE;
      /* STATUS_DEVICE_NOT_READY still carries a useful result */
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_IRQ_STATUS:
    {
      GET_OUT(IT8888_IRQ_STATUS, out);
      RtlZeroMemory(out, sizeof(*out));
      out->IrqCount = ctx->IrqCount;
      out->LastVector = ctx->LastIrqVector;
      out->LastStatus = ctx->LastIrqStatus;
      out->Pending = (UCHAR)(ctx->IrqPending != 0);
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_IRQ_ACK:
    {
      InterlockedExchange(&ctx->IrqPending, 0);
      KeClearEvent(&ctx->IrqEvent);
      break;
    }
    case IOCTL_IT8888_WAIT_IRQ:
    {
#if IT8888_SAFE_WAITIRQ_PARALLEL
      status = WdfRequestForwardToIoQueue(Request, ctx->WaitQueue);
      if (NT_SUCCESS(status))
        return;   /* completed by It8888EvtIoWaitIrq */
      break;
#else
      GET_IN(IT8888_WAIT_IRQ_REQUEST, in);
      LARGE_INTEGER timeout;
      timeout.QuadPart = -((LONGLONG)in->TimeoutMs * 10000LL);
      status = KeWaitForSingleObject(&ctx->IrqEvent, Executive, KernelMode,
                                     FALSE, in->TimeoutMs ? &timeout : NULL);
      if (status == STATUS_SUCCESS)
      {
      }
      break;
#endif
    }
    case IOCTL_IT8888_TRACE_GET:
    {
      GET_OUT(IT8888_TRACE_PACKET, out);
      It8888TraceGet(ctx, out);
      COMPLETE(sizeof(*out));
      break;
    }
    case IOCTL_IT8888_TRACE_CLEAR:
    {
      It8888TraceClear(ctx);
      break;
    }
    case IOCTL_IT8888_PANIC_RESET:
    {
      status = It8888PanicReset(ctx);
      ctx->Abandoned = FALSE;
      break;
    }
    case IOCTL_IT8888_CLEAR_ERRORS:
    {
      status = It8888ClearErrors(ctx);
      break;
    }
    default:
      status = STATUS_INVALID_DEVICE_REQUEST;
      break;
    }
  } while (0);

  WdfRequestCompleteWithInformation(Request, status, info);
}







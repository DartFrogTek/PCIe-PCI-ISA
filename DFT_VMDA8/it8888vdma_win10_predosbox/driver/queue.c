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

VOID It8888EvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request,
                              size_t OutputBufferLength,
                              size_t InputBufferLength, ULONG IoControlCode)
{
  UNREFERENCED_PARAMETER(OutputBufferLength);
  UNREFERENCED_PARAMETER(InputBufferLength);
  PDEVICE_CONTEXT ctx = DeviceGetContext(WdfIoQueueGetDevice(Queue));
  NTSTATUS status = STATUS_SUCCESS;
  size_t info = 0;

  do
  {
    switch (IoControlCode)
    {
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
      status = It8888DdmaArm(ctx, in, out);
      if (NT_SUCCESS(status))
        COMPLETE(sizeof(*out));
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
      break;
    }
    case IOCTL_IT8888_DDMA_FINISH:
    {
      GET_OUT(IT8888_DDMA_FINISH_RESULT, out);
      status = It8888DdmaFinish(ctx, out);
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
      GET_IN(IT8888_WAIT_IRQ_REQUEST, in);
      LARGE_INTEGER timeout;
      timeout.QuadPart = -((LONGLONG)in->TimeoutMs * 10000LL);
      status = KeWaitForSingleObject(&ctx->IrqEvent, Executive, KernelMode,
                                     FALSE, in->TimeoutMs ? &timeout : NULL);
      if (status == STATUS_SUCCESS)
      {
      }
      break;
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







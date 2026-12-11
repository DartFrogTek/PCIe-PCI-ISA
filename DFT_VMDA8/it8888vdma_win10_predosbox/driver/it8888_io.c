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

NTSTATUS It8888PortRead(PDEVICE_CONTEXT ctx, USHORT port, UCHAR width,
                        PULONG value)
{
  UNREFERENCED_PARAMETER(ctx);
  if (!It8888PortAllowed(port, width))
    return STATUS_ACCESS_DENIED;
  ULONG v;
  if (width == 1)
    v = READ_PORT_UCHAR((PUCHAR)(ULONG_PTR)port);
  else if (width == 2)
    v = READ_PORT_USHORT((PUSHORT)(ULONG_PTR)port);
  else
    v = READ_PORT_ULONG((PULONG)(ULONG_PTR)port);
  *value = v;
  It8888Trace(ctx, IT8888_TRACE_PORT_READ, port | ((ULONG)width << 16), v, 0);
  return STATUS_SUCCESS;
}

NTSTATUS It8888PortWrite(PDEVICE_CONTEXT ctx, USHORT port, UCHAR width,
                         ULONG value)
{
  UNREFERENCED_PARAMETER(ctx);
  if (!It8888PortAllowed(port, width))
    return STATUS_ACCESS_DENIED;
  if (width == 1)
    WRITE_PORT_UCHAR((PUCHAR)(ULONG_PTR)port, (UCHAR)value);
  else if (width == 2)
    WRITE_PORT_USHORT((PUSHORT)(ULONG_PTR)port, (USHORT)value);
  else
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)port, value);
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

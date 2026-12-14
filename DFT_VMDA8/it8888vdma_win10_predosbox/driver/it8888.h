#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <wdmguid.h>

#ifndef _KERNEL_MODE
#define _KERNEL_MODE 1
#endif

#include "public.h"

#define IT8888_POOL_TAG '8tII'

/*
 * 2026-12-14 safety switches (FIX_PLACEMENT_AUDIT.md).  Each is a separate,
 * revertible change: set it to 0 and rebuild to get the old behaviour back.
 * Each one reports an IT8888_FEATURE_* bit (public.h) only when built in, so
 * the tools and the bridge can tell old drivers from new.
 *
 * IT8888_SAFE_SINGLE_OWNER: the first handle that calls a hardware IOCTL owns
 *   them until it closes; any other handle gets STATUS_SHARING_VIOLATION
 *   (ERROR_SHARING_VIOLATION, 32) for those.  The hardware-free IOCTLs
 *   (GET_FEATURES, GET_STATE, IRQ_STATUS, TRACE_GET, DMA_INFO,
 *   8237_SNAPSHOT, WAIT_IRQ) work on any handle, so a status-only tray app can
 *   watch while DOSBox-X plays.  Today's scripts never open two handles at
 *   once (dev_sb.ps1 runs it8888ctl, then waits for DOSBox-X to exit).
 * IT8888_SAFE_CLOSE: an owner closed with a channel armed (normal exit
 *   without finish, kill, crash): the driver does NOT touch the hardware, keeps
 *   the DMA buffer (the card may still be reading it) and latches the event in
 *   GET_STATE (ABANDONED).  Why no finish here: the proven exits stop the card
 *   on its live channel first (PicoGUS keeps DREQ after D0h/reset, and "never
 *   mask under a live DREQ" is a wedge rule: REV §8-9, rule 5), and only the
 *   card protocol (the bridge) knows how.  A config cycle right after a card
 *   write without the rule 6 guard is also a known wedge.  So the driver records
 *   it and leaves recovery to a power-off, as the card-dirty marker does.
 * IT8888_SAFE_CHANNEL_ALLOW: DDMA unmask (ARM with UNMASK, START) only on
 *   channels in the allow mask (bit n = channel n).  2026-12-14 (floppy):
 *   the mask is read at device add from the DWORD "ChannelAllowMask" in the
 *   device's hardware key (Enum\<instance>\Device Parameters); without it,
 *   IT8888_DDMA_CHANNEL_ALLOW.  A floppy controller needs channel 2 (0x0E);
 *   set it only while a card that drives DREQ2 is fitted.  Old text: only
 *   channels in IT8888_DDMA_CHANNEL_ALLOW.  Rev 00 board:
 *   only DREQ1 and DREQ3 have a source (rule 3); unmasking 0/2/6 froze the
 *   bus.  Arming without unmask (register writes only) stays allowed, as the
 *   tool's probes do it.
 * IT8888_SAFE_VDMA16_FIX: shadow 8237 decode of channels 5/7 and D0h-DEh.
 * IT8888_SAFE_DPC_ONESHOT: the interrupt DPC auto-finish skips AUTOINIT arms
 *   (it would end a looping stream at its first block IRQ).
 * IT8888_SAFE_WAITIRQ_PARALLEL: WAIT_IRQ waits in a parallel queue.
 * IT8888_SAFE_NO_FREE_ARMED: DMA_FREE / DMA_ALLOC refused while armed or
 *   abandoned (STATUS_DEVICE_BUSY).
 * IT8888_SAFE_RULE6 (Part E): track card write -> card read -> gap before
 *   every guarded IOCTL; mode COUNT (default) counts, REFUSE fails the IOCTL
 *   with STATUS_RETRY before any bus cycle.  Never issues a bus cycle itself.
 * IT8888_SAFE_SLOW_LATCH (Part E): time every IT8888 port/config access at
 *   DISPATCH_LEVEL; mode RECORD (default) counts, LATCH stops every handle at
 *   the first slow access and makes the arm/finish settle read a gate.
 */
#ifndef IT8888_SAFE_SINGLE_OWNER
#define IT8888_SAFE_SINGLE_OWNER 1
#endif
#ifndef IT8888_SAFE_CLOSE
#define IT8888_SAFE_CLOSE 1
#endif
#ifndef IT8888_SAFE_CHANNEL_ALLOW
#define IT8888_SAFE_CHANNEL_ALLOW 1
#endif
#ifndef IT8888_DDMA_CHANNEL_ALLOW
#define IT8888_DDMA_CHANNEL_ALLOW 0x0Au   /* channels 1 and 3 (the default; see below) */
#endif
#ifndef IT8888_SAFE_VDMA16_FIX
#define IT8888_SAFE_VDMA16_FIX 1
#endif
#ifndef IT8888_SAFE_DPC_ONESHOT
#define IT8888_SAFE_DPC_ONESHOT 1
#endif
#ifndef IT8888_SAFE_WAITIRQ_PARALLEL
#define IT8888_SAFE_WAITIRQ_PARALLEL 1
#endif
#ifndef IT8888_SAFE_NO_FREE_ARMED
#define IT8888_SAFE_NO_FREE_ARMED 1
#endif
#ifndef IT8888_SAFE_RULE6
#define IT8888_SAFE_RULE6 1
#endif
#ifndef IT8888_SAFE_SLOW_LATCH
#define IT8888_SAFE_SLOW_LATCH 1
#endif
#define IT8888_CFG_CH01 0x40
#define IT8888_CFG_CH23 0x44
#define IT8888_CFG_CH45 0x48
#define IT8888_CFG_CH67 0x4C
#define IT8888_CFG_50 0x50
#define IT8888_CFG_54 0x54

#define PCI_COMMAND_IO_SPACE 0x0001
#define PCI_COMMAND_MEMORY_SPACE 0x0002
#define PCI_COMMAND_BUS_MASTER 0x0004

#define DMA_MODE_CHANNEL_MASK 0x03
#define DMA_MODE_TRANSFER_MASK 0x0C
#define DMA_MODE_AUTO_INIT 0x10
#define DMA_MODE_ADDRESS_DEC 0x20
#define DMA_MODE_TYPE_MASK 0xC0
#define DMA_TRANSFER_VERIFY 0x00
#define DMA_TRANSFER_WRITE 0x04
#define DMA_TRANSFER_READ 0x08

#define IT8888_DDMA_REG_ADDR0 0x0
#define IT8888_DDMA_REG_ADDR1 0x1
#define IT8888_DDMA_REG_ADDR2 0x2
#define IT8888_DDMA_REG_ADDR3 0x3
#define IT8888_DDMA_REG_COUNT0 0x4
#define IT8888_DDMA_REG_COUNT1 0x5
#define IT8888_DDMA_REG_COMMAND 0x8
#define IT8888_DDMA_REG_REQUEST 0x9
#define IT8888_DDMA_REG_MODE 0xB
#define IT8888_DDMA_REG_MASTERCLR 0xD
#define IT8888_DDMA_REG_MASK 0xF

typedef struct _VDMA8237_CHANNEL
{
  USHORT BaseAddr;
  USHORT CurAddr;
  USHORT BaseCount;
  USHORT CurCount;
  UCHAR Page;
  UCHAR Mode;
  UCHAR Masked;
  UCHAR TerminalCount;
} VDMA8237_CHANNEL;

typedef struct _VDMA8237_STATE
{
  VDMA8237_CHANNEL Ch[8];
  UCHAR Command0, Command1;
  UCHAR Status0, Status1;
  UCHAR Mask0, Mask1;
  UCHAR FlipFlop0, FlipFlop1;
} VDMA8237_STATE;

typedef struct _IT8888_DMA_BUFFER
{
  WDFCOMMONBUFFER CommonBuffer;
  PVOID Va;
  PHYSICAL_ADDRESS Logical;
  SIZE_T Size;
        BOOLEAN LowContiguous; /* MmAllocateContiguousMemorySpecifyCache below 16M */
  ULONG BufferId;
} IT8888_DMA_BUFFER;

typedef struct _IT8888_DDMA_STATE
{
  UCHAR Armed;
  UCHAR Channel;
  UCHAR Direction;
  UCHAR LastCommand;
  ULONG Count;
  ULONG Flags;
  PHYSICAL_ADDRESS Logical;
  USHORT Base;
  UCHAR StatusReg;
  UCHAR ModeReg;
  ULONG CompletionCount;
  ULONG ErrorCount;
  ULONG AutoFinishCount;   /* finished from the interrupt DPC */
} IT8888_DDMA_STATE;

typedef struct _IT8888_TRACE_RING
{
  IT8888_TRACE_ENTRY Entries[IT8888_TRACE_RING_SIZE];
  ULONG Head;
  ULONG Count;
  ULONG Dropped;
  ULONGLONG Seq;
  WDFSPINLOCK Lock;
} IT8888_TRACE_RING;

typedef struct _DEVICE_CONTEXT
{
  WDFDEVICE Device;
  WDFQUEUE Queue;
  WDFINTERRUPT Interrupt;
  WDFDMAENABLER DmaEnabler;
  BUS_INTERFACE_STANDARD BusInterface;
  BOOLEAN BusInterfaceValid;
  BOOLEAN Started;
  BOOLEAN ResourcesMapped;
  USHORT VendorId;
  USHORT DeviceId;
  UCHAR RevisionId;
  UCHAR BusNumber;
  UCHAR DeviceNumber;
  UCHAR FunctionNumber;
  USHORT DdmaBase[8];
  IT8888_DMA_BUFFER Dma;
  VDMA8237_STATE Vdma;
  IT8888_DDMA_STATE Ddma;
  IT8888_TRACE_RING Trace;
  KEVENT IrqEvent;
  volatile LONG IrqPending;
  ULONG IrqCount;
  ULONG LastIrqVector;
  ULONG LastIrqStatus;
  WDFWAITLOCK HwLock;
  /* 2026-12-14 safety state (all touched at PASSIVE_LEVEL from the
     sequential queue or the file callbacks, under OwnerLock). */
  WDFSPINLOCK OwnerLock;
  WDFFILEOBJECT Owner;          /* the handle that owns the hardware IOCTLs, or NULL */
  ULONG OwnerPid;
  WDFFILEOBJECT ArmedBy;        /* the handle whose ARM is live */
  BOOLEAN Abandoned;
  UCHAR AbandonedChannel;
  ULONG AbandonedFlags;
  ULONG AbandonedPid;
  ULONG AbandonCount;
  ULONG RefusedNotOwner;
  ULONG RefusedChannel;
  ULONG ChannelAllowMask;       /* IT8888_SAFE_CHANNEL_ALLOW: read once at device add (registry
                                   "ChannelAllowMask" in Device Parameters, default
                                   IT8888_DDMA_CHANNEL_ALLOW); channel 4 is never allowed */
  ULONG RefusedFreeArmed;
  WDFQUEUE WaitQueue;           /* IT8888_SAFE_WAITIRQ_PARALLEL */
  /* Part E (IT8888_SAFE_RULE6 / IT8888_SAFE_SLOW_LATCH).  Modes and counters
     in GET_SAFETY's layout.  Written from the sequential queue (PASSIVE) and,
     for the timing counters only, from the interrupt DPC: the counters are
     statistics, a lost increment between the two is acceptable; the latch is
     a single volatile flag. */
  IT8888_SAFETY Safety;
  LONGLONG QpcFreq;
  volatile BOOLEAN SlowLatched;
  BOOLEAN R6Pending;            /* card write, no card read since */
  USHORT R6LastWritePort;
  LONGLONG R6GapUntil;          /* QPC: no guarded IOCTL before this */
  ULONG LastAccessUs;           /* the last timed access (settle gate) */
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, DeviceGetContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DEVICE_FILE_CREATE It8888EvtFileCreate;
EVT_WDF_FILE_CLEANUP It8888EvtFileCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL It8888EvtIoWaitIrq;
ULONG It8888SafeFeatures(VOID);
VOID It8888GetState(PDEVICE_CONTEXT ctx, WDFFILEOBJECT caller, PIT8888_STATE st);
BOOLEAN It8888ClaimOwner(PDEVICE_CONTEXT ctx, WDFFILEOBJECT f);
/* Part E (it8888_io.c) */
VOID It8888SafetyInit(PDEVICE_CONTEXT ctx);
LONGLONG It8888AccBegin(PKIRQL old);
ULONG It8888AccEnd(PDEVICE_CONTEXT ctx, LONGLONG t0, KIRQL old, UCHAR kind, USHORT where);
BOOLEAN It8888Rule6Check(PDEVICE_CONTEXT ctx, ULONG code);
VOID It8888Rule6FinishDone(PDEVICE_CONTEXT ctx, BOOLEAN answered);
VOID It8888GetSafety(PDEVICE_CONTEXT ctx, PIT8888_SAFETY out);
NTSTATUS It8888SetSafety(PDEVICE_CONTEXT ctx, PIT8888_SAFETY io);
BOOLEAN It8888IsSlowLatched(PDEVICE_CONTEXT ctx);
VOID It8888Rule6Note(PDEVICE_CONTEXT ctx, USHORT port, BOOLEAN write);
BOOLEAN It8888IoctlIsHostOnly(ULONG code);
EVT_WDF_DRIVER_DEVICE_ADD It8888EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE It8888EvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE It8888EvtReleaseHardware;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL It8888EvtIoDeviceControl;
EVT_WDF_INTERRUPT_ISR It8888EvtInterruptIsr;
EVT_WDF_INTERRUPT_DPC It8888EvtInterruptDpc;

NTSTATUS It8888PciRead(PDEVICE_CONTEXT ctx, USHORT offset, UCHAR width,
                       PULONG value);
NTSTATUS It8888PciWrite(PDEVICE_CONTEXT ctx, USHORT offset, UCHAR width,
                        ULONG value);
NTSTATUS It8888PciReadRaw(PDEVICE_CONTEXT ctx, USHORT offset, UCHAR width,
                          PULONG value);
NTSTATUS It8888PciWriteRaw(PDEVICE_CONTEXT ctx, USHORT offset, UCHAR width,
                           ULONG value);
NTSTATUS It8888EnableCommandBits(PDEVICE_CONTEXT ctx);
NTSTATUS It8888ApplyDefaultInit(PDEVICE_CONTEXT ctx);
VOID It8888RefreshDdmaBases(PDEVICE_CONTEXT ctx);
NTSTATUS It8888GetInfo(PDEVICE_CONTEXT ctx, PIT8888_INFO info);
NTSTATUS It8888PortRead(PDEVICE_CONTEXT ctx, USHORT port, UCHAR width,
                        PULONG value);
NTSTATUS It8888PortWrite(PDEVICE_CONTEXT ctx, USHORT port, UCHAR width,
                         ULONG value);
NTSTATUS It8888PortBatch(PDEVICE_CONTEXT ctx, PVOID buf, size_t inLen,
                         size_t outLen, size_t *outBytes);
NTSTATUS It8888DmaAllocate(PDEVICE_CONTEXT ctx, ULONG size, ULONG flags, PIT8888_DMA_INFO outInfo);
VOID It8888DmaFree(PDEVICE_CONTEXT ctx);
NTSTATUS It8888DmaInfo(PDEVICE_CONTEXT ctx, PIT8888_DMA_INFO outInfo); NTSTATUS It8888DmaFill(PDEVICE_CONTEXT ctx, PIT8888_DMA_MEMOP op);
NTSTATUS It8888DmaWrite(PDEVICE_CONTEXT ctx, PIT8888_DMA_WRITE wr);
NTSTATUS It8888DmaDump(PDEVICE_CONTEXT ctx, PIT8888_DMA_DUMP dump);
NTSTATUS It8888DmaCheck(PDEVICE_CONTEXT ctx, PIT8888_DMA_CHECK chk);

VOID Vdma8237Reset(PDEVICE_CONTEXT ctx);
NTSTATUS Vdma8237Out(PDEVICE_CONTEXT ctx, USHORT port, UCHAR value);
NTSTATUS Vdma8237In(PDEVICE_CONTEXT ctx, USHORT port, PUCHAR value);
VOID Vdma8237Snapshot(PDEVICE_CONTEXT ctx, PIT8888_8237_SNAPSHOT snap);
NTSTATUS Vdma8237Prepare(PDEVICE_CONTEXT ctx, UCHAR channel,
                         PIT8888_8237_PREPARE prep);

NTSTATUS It8888DdmaArm(PDEVICE_CONTEXT ctx, PIT8888_DDMA_REQUEST req,
                       PIT8888_DDMA_STATUS status);
NTSTATUS It8888DdmaStart(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS status);
NTSTATUS It8888DdmaPoll(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS status);
VOID It8888DdmaClear(PDEVICE_CONTEXT ctx);
ULONG It8888DdmaFeatures(VOID);
BOOLEAN It8888DdmaFinishRaw(PDEVICE_CONTEXT ctx);             /* no lock: DPC-safe, posted writes only; FALSE = stopped by the slow gate */
NTSTATUS It8888DdmaFinish(PDEVICE_CONTEXT ctx, PIT8888_DDMA_FINISH_RESULT res);
VOID It8888DdmaStatus(PDEVICE_CONTEXT ctx, PIT8888_DDMA_STATUS status); NTSTATUS It8888DdmaRead8Raw(PDEVICE_CONTEXT ctx, PIT8888_DDMA_REG8 op);
NTSTATUS It8888DdmaWrite8Raw(PDEVICE_CONTEXT ctx, PIT8888_DDMA_REG8 op);
NTSTATUS It8888DdmaProbe(PDEVICE_CONTEXT ctx, PIT8888_DDMA_PROBE probe);
NTSTATUS It8888PanicReset(PDEVICE_CONTEXT ctx);
NTSTATUS It8888ClearErrors(PDEVICE_CONTEXT ctx);

VOID It8888TraceInit(PDEVICE_CONTEXT ctx);
VOID It8888Trace(PDEVICE_CONTEXT ctx, ULONG type, ULONG a, ULONGLONG b,
                 ULONGLONG c);
VOID It8888TraceClear(PDEVICE_CONTEXT ctx);
VOID It8888TraceGet(PDEVICE_CONTEXT ctx, PIT8888_TRACE_PACKET pkt);



NTSTATUS It8888PciCfgRwBdf(PIT8888_PCI_CFG_RW rw);
NTSTATUS It8888BridgeSetIoWindow(PIT8888_BRIDGE_IOWIN win); NTSTATUS It8888PciDumpCfgBdf(PIT8888_PCI_CFG_DUMP dump);






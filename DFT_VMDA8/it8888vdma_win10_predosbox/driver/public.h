#pragma once
#ifndef IT8888_TRACE_MAX_USER
#define IT8888_TRACE_MAX_USER 256u
#endif
#ifndef IT8888VDMA_PUBLIC_H
#define IT8888VDMA_PUBLIC_H

/*
   Shared user/kernel IOCTL contract.

   IMPORTANT:
   - Kernel-mode builds must NOT include the user-mode header winioctl.h.
     It pulls in UM-only typedefs such as DWORD and causes cascades of syntax
     errors when compiled after ntddk.h/wdf.h.
   - In kernel mode, ntddk.h/wdm.h already define CTL_CODE, METHOD_BUFFERED,
     FILE_ANY_ACCESS, etc. it8888.h includes ntddk.h before this header.
   - In user mode, include Windows.h/winioctl.h and stdint.h.
*/

#if defined(_KERNEL_MODE) || defined(_NTDDK_) || defined(_WDMDDK_) || \
    defined(_NTDDK_INCLUDED_) || defined(_WDF_H_)
/* Kernel mode: fixed-width aliases backed by WDK types. */
typedef UINT8 uint8_t;
typedef UINT16 uint16_t;
typedef UINT32 uint32_t;
typedef UINT64 uint64_t;
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <stdint.h>
#include <windows.h>
#include <winioctl.h>
#endif

#define IT8888_DEVICE_DOS_NAME "\\\\.\\IT8888VDMA"
#define IT8888_NT_DEVICE_NAME L"\\Device\\IT8888VDMA"
#define IT8888_DOS_DEVICE_NAME L"\\DosDevices\\IT8888VDMA"

#define IT8888_VENDOR_ID_DEFAULT 0x1283
#define IT8888_DEVICE_ID_DEFAULT 0x8888

#define FILE_DEVICE_IT8888VDMA 0x8888

#define IT8888_IOCTL(index, method, access) \
  CTL_CODE(FILE_DEVICE_IT8888VDMA, (index), (method), (access))

#define IOCTL_IT8888_GET_INFO \
  IT8888_IOCTL(0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_CFG_READ \
  IT8888_IOCTL(0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_CFG_WRITE \
  IT8888_IOCTL(0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_PORT_READ \
  IT8888_IOCTL(0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_PORT_WRITE \
  IT8888_IOCTL(0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_INIT_DEFAULT \
  IT8888_IOCTL(0x805, METHOD_BUFFERED, FILE_ANY_ACCESS)
#ifndef IT8888_DMA_ALLOC_FLAG_BELOW_16M
#define IT8888_DMA_ALLOC_FLAG_BELOW_16M 0x00000001u
#endif

#define IOCTL_IT8888_DMA_ALLOC \
  IT8888_IOCTL(0x806, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DMA_FREE \
  IT8888_IOCTL(0x807, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DMA_INFO \
  IT8888_IOCTL(0x808, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DMA_FILL \
    IT8888_IOCTL(0x80A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DMA_DUMP \
    IT8888_IOCTL(0x80B, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DMA_WRITE \
    IT8888_IOCTL(0x80D, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DMA_CHECK \
    IT8888_IOCTL(0x80C, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_R8 \
    IT8888_IOCTL(0x810, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_W8 \
    IT8888_IOCTL(0x811, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_PROBE \
    IT8888_IOCTL(0x812, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_PCI_CFGRW \
    IT8888_IOCTL(0x8F1, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_BRIDGE_IOWIN \
    IT8888_IOCTL(0x8F2, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_PCI_DUMPCFG \
    IT8888_IOCTL(0x8F0, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DEBUG_DUMP \
  IT8888_IOCTL(0x809, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_IT8888_8237_RESET \
  IT8888_IOCTL(0x820, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_8237_OUT \
  IT8888_IOCTL(0x821, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_8237_IN \
  IT8888_IOCTL(0x822, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_8237_SNAPSHOT \
  IT8888_IOCTL(0x823, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_8237_PREPARE \
  IT8888_IOCTL(0x824, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_IT8888_DDMA_ARM \
  IT8888_IOCTL(0x840, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_START \
  IT8888_IOCTL(0x841, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_POLL \
  IT8888_IOCTL(0x842, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_STATUS \
  IT8888_IOCTL(0x843, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_DDMA_CLEAR \
  IT8888_IOCTL(0x844, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Pass 2026-12-01: tear a completed channel down with posted writes only. */
#define IOCTL_IT8888_DDMA_FINISH \
  IT8888_IOCTL(0x845, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_IT8888_IRQ_STATUS \
  IT8888_IOCTL(0x860, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_IRQ_ACK \
  IT8888_IOCTL(0x861, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_WAIT_IRQ \
  IT8888_IOCTL(0x862, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_IT8888_TRACE_GET \
  IT8888_IOCTL(0x880, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_TRACE_CLEAR \
  IT8888_IOCTL(0x881, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_PANIC_RESET \
  IT8888_IOCTL(0x882, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_CLEAR_ERRORS \
  IT8888_IOCTL(0x883, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Added 2026-12-11: a list of port reads/writes in one call (the DOSBox-X
   bridge's GUS uploads).  Same port allowlist and port access as
   PORT_READ/PORT_WRITE.  Input: IT8888_PORT_BATCH_HEADER then Count ops,
   exact length.  Output (optional unless an op reads): one uint32_t per op,
   the value read (writes: the value written).  All ops are checked before
   any runs; a bad op fails the whole call with nothing done.  Drivers
   older than this answer STATUS_INVALID_DEVICE_REQUEST (Win32
   ERROR_INVALID_FUNCTION); a batch with Count 0 is a harmless probe. */
#define IOCTL_IT8888_PORT_BATCH \
  IT8888_IOCTL(0x830, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IT8888_BATCH_VERSION 1u
#define IT8888_BATCH_MAX_OPS 4096u
#define IT8888_BATCH_MAX_DELAY_US 500u          /* per op, after it */
#define IT8888_BATCH_MAX_TOTAL_DELAY_US 50000u  /* all delays in one call */
#define IT8888_BATCH_OP_WRITE 0x01u             /* else a read */

#define IT8888_DDMA_FLAG_DRY_RUN 0x00000001u
#define IT8888_DDMA_FLAG_MASTER_CLEAR 0x00000040u
#define IT8888_DDMA_FLAG_UNMASK 0x00000080u
#define IT8888_DDMA_FLAG_SOFT_REQUEST 0x00000100u
#define IT8888_DDMA_FLAG_NO_CFG_INIT 0x00000200u
#define IT8888_DDMA_FLAG_POLL_AFTER 0x00000400u
#ifndef IT8888_DDMA_FLAG_ALLOW_32BIT
#define IT8888_DDMA_FLAG_ALLOW_32BIT      0x00001000u
#endif
/* 2026-12-12 (build only, unproven): program the 8237 mode register with
   auto-initialize (bit 4).  At terminal count the channel reloads its base
   address/count and stays live, so a looping RAM->ISA stream needs no re-arm.
   Drivers without IT8888_FEATURE_DDMA_AUTOINIT ignore this bit. */
#ifndef IT8888_DDMA_FLAG_AUTOINIT
#define IT8888_DDMA_FLAG_AUTOINIT         0x00004000u
#endif
#ifndef IT8888_DDMA_FLAG_NO_READBACK_ARM
#define IT8888_DDMA_FLAG_NO_READBACK_ARM  0x00002000u
#endif


#define IT8888_DIR_VERIFY 0u
#define IT8888_DIR_ISA_TO_RAM 1u
#define IT8888_DIR_RAM_TO_ISA 2u

#define IT8888_DMA_DUMP_MAX 256

#ifndef IT8888_DMA_WRITE_MAX
#define IT8888_DMA_WRITE_MAX 65536
#endif#define IT8888_TRACE_MAX_USER 128
#define IT8888_TRACE_RING_SIZE 512

#pragma pack(push, 1)

typedef struct IT8888_PCI_CFG_RW {
    uint8_t Bus;
    uint8_t Device;
    uint8_t Function;
    uint8_t Offset;
    uint8_t Width;
    uint8_t Write;
    uint8_t Reserved[2];
    uint32_t Value;
    uint32_t Bytes;
    uint32_t Status;
} IT8888_PCI_CFG_RW, *PIT8888_PCI_CFG_RW;

typedef struct IT8888_BRIDGE_IOWIN {
    uint8_t Bus;
    uint8_t Device;
    uint8_t Function;
    uint8_t Reserved;
    uint32_t Base;
    uint32_t Limit;
    uint16_t OldCommand;
    uint16_t NewCommand;
    uint8_t OldIoBase;
    uint8_t OldIoLimit;
    uint8_t NewIoBase;
    uint8_t NewIoLimit;
    uint16_t OldIoBaseUpper;
    uint16_t OldIoLimitUpper;
    uint16_t NewIoBaseUpper;
    uint16_t NewIoLimitUpper;
    uint32_t Status;
} IT8888_BRIDGE_IOWIN, *PIT8888_BRIDGE_IOWIN;
typedef struct IT8888_PCI_CFG_DUMP {
    uint8_t Bus;
    uint8_t Device;
    uint8_t Function;
    uint8_t Reserved;
    uint32_t BytesRead;
    uint32_t Status;
    uint8_t Data[256];
} IT8888_PCI_CFG_DUMP, *PIT8888_PCI_CFG_DUMP;
typedef struct IT8888_INFO
{
  uint16_t VendorId;
  uint16_t DeviceId;
  uint8_t RevisionId;
  uint8_t Bus;
  uint8_t Device;
  uint8_t Function;
  uint8_t Started;
  uint32_t PciCommandStatus;
  uint32_t Cfg40;
  uint32_t Cfg44;
  uint32_t Cfg48;
  uint32_t Cfg4C;
  uint32_t Cfg50;
  uint32_t Cfg54;
  uint16_t DdmaBase[8];
  uint64_t DmaLogicalAddress;
  uint32_t DmaSize;
  uint32_t IrqCount;
  uint32_t LastPciStatus;
} IT8888_INFO, *PIT8888_INFO;

/* IT8888_CFG_ACCESS.Reserved / IT8888_PCI_CFG_RW.Reserved[0]: do not do the
   throw-away config read first (drivers from 2026-12-12 do one before every
   config access, because the first config cycle after I/O is lost; older
   drivers ignore this byte).  For diagnostics only. */
#define IT8888_CFG_FLAG_RAW 0x01u

/* IOCTL_IT8888_GET_FEATURES (added 2026-12-12): out = one uint32_t of
   IT8888_FEATURE_* bits, so a tool can tell which driver build is loaded.
   Older drivers fail it (ERROR_INVALID_FUNCTION): none of these. */
#define IOCTL_IT8888_GET_FEATURES \
  IT8888_IOCTL(0x890, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IT8888_FEATURE_CFG_SETTLE      0x00000001u /* It8888PciRead/Write do a throw-away config read first */
#define IT8888_FEATURE_DDMA_CFG_SETTLE 0x00000002u /* a throw-away config read before every DDMA-window burst */
#define IT8888_FEATURE_DDMA_MASK_FIX   0x00000004u /* finish masks with +F = 01h (else the old 04h) */
#define IT8888_FEATURE_DDMA_AUTOINIT   0x00000008u /* DDMA_ARM honours IT8888_DDMA_FLAG_AUTOINIT */
/* 2026-12-14 (source only, unproven until the person builds and runs the test
   plan in FIX_PLACEMENT_AUDIT.md).  Each one is a compile switch in the driver
   (IT8888_SAFE_* in it8888.h) and reports its bit only when built in. */
#define IT8888_FEATURE_SINGLE_OWNER    0x00000010u /* one handle owns the hardware IOCTLs at a time; others get ERROR_SHARING_VIOLATION (observers may use the hardware-free IOCTLs) */
#define IT8888_FEATURE_CLOSE_SAFE      0x00000020u /* a handle closed with a channel armed: no hardware access, the DMA buffer is kept, the event is latched in GET_STATE */
#define IT8888_FEATURE_CHANNEL_ALLOW   0x00000040u /* DDMA unmask/START only on channels in the allow mask (GET_STATE.ChannelAllowMask) */
#define IT8888_FEATURE_VDMA16_FIX      0x00000080u /* shadow 8237: channels 5/7 address/count and D0h-DEh control ports decoded */
#define IT8888_FEATURE_DPC_ONESHOT     0x00000100u /* the interrupt DPC auto-finishes single-cycle arms only (not AUTOINIT) */
#define IT8888_FEATURE_WAITIRQ_PARALLEL 0x00000200u /* WAIT_IRQ waits in its own queue, not in front of every other IOCTL */
#define IT8888_FEATURE_NO_FREE_ARMED   0x00000400u /* DMA_FREE / DMA_ALLOC refused while a channel is armed (the card would DMA from freed memory) */
#define IT8888_FEATURE_RULE6_WATCH     0x00000800u /* rule 6 checked in the driver (card write -> card read -> gap -> config/DDMA); counts, refuses only in IT8888_RULE6_REFUSE (GET_SAFETY/SET_SAFETY) */
#define IT8888_FEATURE_SLOW_LATCH      0x00001000u /* every IT8888 port/config access timed; the arm/finish settle read is a gate; IT8888_SLOW_LATCH mode latches a stop for every handle */

/* IOCTL_IT8888_GET_STATE (added 2026-12-14): cached driver state, NO hardware
   access (no config or port cycle), so any handle may call it at any time,
   including a status-only "observer" (e.g. a tray app) while another program
   owns the card.  Older drivers fail it (ERROR_INVALID_FUNCTION). */
#define IOCTL_IT8888_GET_STATE \
  IT8888_IOCTL(0x891, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IT8888_STATE_VERSION 1u
#define IT8888_STATE_OWNED             0x00000001u /* a handle owns the hardware IOCTLs now */
#define IT8888_STATE_CALLER_IS_OWNER   0x00000002u /* ... and it is the caller */
#define IT8888_STATE_ARMED             0x00000004u /* Ddma.Armed */
#define IT8888_STATE_ABANDONED         0x00000008u /* an owner closed (exit, kill or crash) with a channel armed; cleared by DDMA_FINISH, DDMA_CLEAR or PANIC_RESET */
#define IT8888_STATE_SLOW_LATCHED      0x00000010u /* IT8888_FEATURE_SLOW_LATCH: a slow access latched the stop: every hardware IOCTL fails (ERROR_SEM_TIMEOUT, 121) until SET_SAFETY clears it or the driver restarts */
#define IT8888_STATE_RULE6_PENDING     0x00000020u /* IT8888_FEATURE_RULE6_WATCH: a card write not yet followed by a card read */
typedef struct IT8888_STATE
{
  uint32_t Version;            /* IT8888_STATE_VERSION */
  uint32_t Features;           /* as GET_FEATURES */
  uint32_t Flags;              /* IT8888_STATE_* */
  uint32_t OwnerProcessId;     /* 0 when not owned */
  uint32_t ChannelAllowMask;   /* bit n = channel n may be unmasked/started */
  uint8_t  ArmedChannel;       /* valid with ARMED */
  uint8_t  AbandonedChannel;   /* valid with ABANDONED */
  uint16_t Reserved0;
  uint32_t ArmedFlags;         /* IT8888_DDMA_FLAG_* of the live arm */
  uint32_t AbandonedFlags;     /* IT8888_DDMA_FLAG_* of the abandoned arm */
  uint32_t AbandonedProcessId; /* the process that closed with the arm live */
  uint32_t AbandonCount;       /* since the driver started */
  uint32_t RefusedNotOwner;    /* hardware IOCTLs refused because another handle owns them */
  uint32_t RefusedChannel;     /* unmask/START refused by the channel allow mask */
  uint32_t RefusedFreeArmed;   /* DMA_FREE/ALLOC refused while armed */
  uint32_t Reserved[4];
} IT8888_STATE, *PIT8888_STATE;

/* IOCTL_IT8888_GET_SAFETY / IOCTL_IT8888_SET_SAFETY (added 2026-12-14,
   FIX_PLACEMENT_AUDIT.md Part E; source only until built and tested).
   Both touch no hardware.  GET: any handle.  SET: the owner only (it claims
   ownership like a hardware IOCTL), and works while the stop is latched.
   SET takes the struct with Flags = IT8888_SAFETY_SET_* (only those fields
   are applied) and returns the result as GET does.  The settings are global
   and last until changed or the driver restarts.  Older drivers fail both
   (ERROR_INVALID_FUNCTION).
   Errors the two features add to the hardware IOCTLs:
     STATUS_RETRY      -> ERROR_RETRY (1237): rule 6 refused the IOCTL (mode
                          REFUSE); nothing was sent to the bus.
     STATUS_IO_TIMEOUT -> ERROR_SEM_TIMEOUT (121): the slow stop is latched
                          (mode LATCH), or this arm/finish's settle read was
                          slow; nothing more was sent. */
#define IOCTL_IT8888_GET_SAFETY \
  IT8888_IOCTL(0x892, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_IT8888_SET_SAFETY \
  IT8888_IOCTL(0x893, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IT8888_SAFETY_VERSION 1u
#define IT8888_RULE6_OFF    0u
#define IT8888_RULE6_COUNT  1u /* default: count violations, refuse nothing */
#define IT8888_RULE6_REFUSE 2u
#define IT8888_SLOW_RECORD  0u /* default: time and count, refuse nothing */
#define IT8888_SLOW_LATCH   1u
#define IT8888_RULE6_GAP_US_DEFAULT  10000u
#define IT8888_RULE6_GAP_US_MAX     100000u
#define IT8888_SLOW_US_DEFAULT       20000u
#define IT8888_SLOW_US_MIN            1000u
#define IT8888_SLOW_US_MAX          100000u
/* Flags in (SET) */
#define IT8888_SAFETY_SET_RULE6_MODE  0x00000001u
#define IT8888_SAFETY_SET_RULE6_GAP   0x00000002u
#define IT8888_SAFETY_SET_SLOW_MODE   0x00000004u
#define IT8888_SAFETY_SET_SLOW_US     0x00000008u
#define IT8888_SAFETY_CLEAR_LATCH     0x00000010u
#define IT8888_SAFETY_CLEAR_COUNTS    0x00000020u
/* Flags out */
#define IT8888_SAFETY_F_LATCHED       0x00000001u
#define IT8888_SAFETY_F_RULE6_PENDING 0x00000002u
/* Access kinds (MaxKind, SlowLastKind) */
#define IT8888_ACC_PORT_READ   1u
#define IT8888_ACC_PORT_WRITE  2u
#define IT8888_ACC_CFG_READ    3u
#define IT8888_ACC_CFG_WRITE   4u
typedef struct IT8888_SAFETY
{
  uint32_t Version;            /* IT8888_SAFETY_VERSION */
  uint32_t Flags;              /* in: IT8888_SAFETY_SET_*; out: IT8888_SAFETY_F_* */
  uint32_t Rule6Mode;          /* IT8888_RULE6_* */
  uint32_t Rule6GapUs;         /* card read -> guarded IOCTL, at least */
  uint32_t SlowMode;           /* IT8888_SLOW_* */
  uint32_t SlowUs;             /* one access at or over this is slow */
  /* out only (zero them on SET) */
  uint32_t Rule6Checks;        /* guarded IOCTLs checked */
  uint32_t Rule6NoRead;        /* ... with a card write not followed by a card read */
  uint32_t Rule6ShortGap;      /* ... with the read less than Rule6GapUs before */
  uint32_t Rule6Refused;       /* ... refused (mode REFUSE) */
  uint32_t Rule6FinishPending; /* DDMA_FINISH with a write pending (rule 2: allowed) */
  uint16_t Rule6LastPort;      /* the card write of the last violation */
  uint16_t Rule6LastFunction;  /* (IOCTL code >> 2) & 0xFFF of the last violation */
  uint32_t Accesses;           /* timed accesses */
  uint32_t MaxUs;              /* the slowest */
  uint16_t MaxWhere;           /* its port or config offset */
  uint8_t  MaxKind;            /* IT8888_ACC_* */
  uint8_t  Reserved0;
  uint32_t SlowCount;          /* accesses at or over SlowUs */
  uint32_t SlowLastUs;
  uint16_t SlowLastWhere;
  uint8_t  SlowLastKind;
  uint8_t  Reserved1;
  uint32_t GateStops;          /* arm/finish settle reads that were slow (stopped in LATCH, counted in RECORD) */
  uint32_t SlowRefused;        /* hardware IOCTLs refused while latched */
  uint32_t LatchCount;         /* times latched since the driver started */
  uint32_t Reserved[4];
} IT8888_SAFETY, *PIT8888_SAFETY;
typedef struct IT8888_CFG_ACCESS
{
  uint16_t Offset;
  uint8_t Width;
  uint8_t Reserved;
  uint32_t Value;
} IT8888_CFG_ACCESS, *PIT8888_CFG_ACCESS;

typedef struct IT8888_PORT_ACCESS
{
  uint16_t Port;
  uint8_t Width;
  uint8_t Reserved;
  uint32_t Value;
} IT8888_PORT_ACCESS, *PIT8888_PORT_ACCESS;

typedef struct IT8888_DMA_ALLOC_REQUEST
{
  uint32_t Size;
  uint32_t Reserved;
} IT8888_DMA_ALLOC_REQUEST, *PIT8888_DMA_ALLOC_REQUEST;

typedef struct IT8888_DMA_INFO
{
  uint32_t BufferId;
  uint32_t Size;
  uint64_t LogicalAddress;
  uint64_t KernelVaForDebug;
} IT8888_DMA_INFO, *PIT8888_DMA_INFO;

typedef struct IT8888_DMA_MEMOP {
    uint32_t Offset;
    uint32_t Count;
    uint8_t Value;
    uint8_t Reserved[3];
} IT8888_DMA_MEMOP, *PIT8888_DMA_MEMOP;

typedef struct IT8888_DMA_WRITE {
    uint32_t Offset;
    uint32_t Count;
    uint8_t Data[IT8888_DMA_WRITE_MAX];
} IT8888_DMA_WRITE, *PIT8888_DMA_WRITE;
typedef struct IT8888_DMA_DUMP {
    uint32_t Offset;
    uint32_t Count;
    uint8_t Data[IT8888_DMA_DUMP_MAX];
} IT8888_DMA_DUMP, *PIT8888_DMA_DUMP;

typedef struct IT8888_DMA_CHECK {
    uint32_t Offset;
    uint32_t Count;
    uint8_t Expected;
    uint8_t Reserved[3];
    uint32_t MismatchCount;
    uint32_t FirstMismatchOffset;
    uint8_t FirstActual;
    uint8_t Reserved2[3];
} IT8888_DMA_CHECK, *PIT8888_DMA_CHECK;
typedef struct IT8888_8237_PORT_OP
{
  uint16_t Port;
  uint8_t Value;
  uint8_t Reserved;
} IT8888_8237_PORT_OP, *PIT8888_8237_PORT_OP;

typedef struct IT8888_8237_CHANNEL_SNAPSHOT
{
  uint16_t BaseAddr;
  uint16_t CurAddr;
  uint16_t BaseCount;
  uint16_t CurCount;
  uint8_t Page;
  uint8_t Mode;
  uint8_t Masked;
  uint8_t TerminalCount;
  uint32_t LegacyAddress;
  uint32_t ByteCount;
  uint8_t Direction;
  uint8_t Is16Bit;
  uint16_t Reserved;
} IT8888_8237_CHANNEL_SNAPSHOT, *PIT8888_8237_CHANNEL_SNAPSHOT;

typedef struct IT8888_8237_SNAPSHOT
{
  IT8888_8237_CHANNEL_SNAPSHOT Ch[8];
  uint8_t Command0;
  uint8_t Command1;
  uint8_t Status0;
  uint8_t Status1;
  uint8_t Mask0;
  uint8_t Mask1;
  uint8_t FlipFlop0;
  uint8_t FlipFlop1;
} IT8888_8237_SNAPSHOT, *PIT8888_8237_SNAPSHOT;

typedef struct IT8888_8237_PREPARE
{
  uint8_t Channel;
  uint8_t Direction;
  uint8_t Is16Bit;
  uint8_t Masked;
  uint32_t LegacyAddress;
  uint32_t ByteCount;
  uint8_t Mode;
  uint8_t Reserved[3];
} IT8888_8237_PREPARE, *PIT8888_8237_PREPARE;

typedef struct IT8888_DDMA_FINISH_RESULT
{
  uint8_t  WasArmed;          /* 1 if a channel was armed when finish ran */
  uint8_t  Channel;
  uint16_t Base;              /* DDMA slave base that was masked/cleared */
  uint32_t CfgCmdStatus;      /* PCI cmd/status dword read AFTER the clear; 0xFFFFFFFF = device still not responding */
  uint32_t AutoFinishCount;   /* times the IRQ DPC finished a channel on its own */
  uint32_t ReadRetries;       /* config reads that returned FF before one succeeded (0 = first try) */
  uint32_t Cfg54Before;       /* retry/discard overflow status as found (bits 6 / 14) */
} IT8888_DDMA_FINISH_RESULT, *PIT8888_DDMA_FINISH_RESULT;

typedef struct IT8888_DDMA_REQUEST
{
  uint8_t Channel;
  uint8_t Direction;
  uint16_t Reserved0;
  uint32_t BufferOffset;
  uint32_t Count;
  uint32_t Flags;
} IT8888_DDMA_REQUEST, *PIT8888_DDMA_REQUEST;

typedef struct IT8888_DDMA_REG8 {
    uint8_t Channel;
    uint8_t Offset;
    uint8_t Value;
    uint8_t Reserved;
    uint16_t Base;
    uint16_t Port;
} IT8888_DDMA_REG8, *PIT8888_DDMA_REG8;

typedef struct IT8888_DDMA_PROBE {
    uint8_t Channel;
    uint8_t Count;
    uint8_t Reserved[2];
    uint16_t Base;
    uint16_t FirstPort;
    uint8_t Values[16];
} IT8888_DDMA_PROBE, *PIT8888_DDMA_PROBE;
typedef struct IT8888_DDMA_STATUS
{
  uint8_t Armed;
  uint8_t Channel;
  uint8_t Direction;
  uint8_t StatusReg;
  uint8_t ModeReg;
  uint8_t LastCommand;
  uint16_t Base;
  uint32_t Count;
  uint32_t Flags;
  uint64_t LogicalAddress;
  uint32_t CompletionCount;
  uint32_t ErrorCount;
  uint32_t LastPciStatus;
} IT8888_DDMA_STATUS, *PIT8888_DDMA_STATUS;

typedef struct IT8888_IRQ_STATUS
{
  uint32_t IrqCount;
  uint32_t Pending;
  uint32_t LastVector;
  uint32_t LastStatus;
} IT8888_IRQ_STATUS, *PIT8888_IRQ_STATUS;

typedef struct IT8888_WAIT_IRQ_REQUEST
{
  uint32_t TimeoutMs;
  uint32_t Reserved;
} IT8888_WAIT_IRQ_REQUEST, *PIT8888_WAIT_IRQ_REQUEST;

typedef struct IT8888_TRACE_ENTRY
{
  uint64_t Sequence;
  uint32_t Type;
  uint32_t A;
  uint64_t B;
  uint64_t C;
  uint64_t Qpc;
} IT8888_TRACE_ENTRY, *PIT8888_TRACE_ENTRY;

typedef struct IT8888_TRACE_PACKET
{
  uint32_t Count;
  uint32_t Dropped;
  IT8888_TRACE_ENTRY Entries[IT8888_TRACE_MAX_USER];
} IT8888_TRACE_PACKET, *PIT8888_TRACE_PACKET;

typedef struct IT8888_PORT_BATCH_HEADER
{
  uint32_t Version;   /* IT8888_BATCH_VERSION */
  uint32_t Count;     /* ops that follow, <= IT8888_BATCH_MAX_OPS */
  uint32_t Flags;     /* 0 */
  uint32_t Reserved;  /* 0 */
} IT8888_PORT_BATCH_HEADER, *PIT8888_PORT_BATCH_HEADER;

typedef struct IT8888_PORT_BATCH_OP
{
  uint16_t Port;
  uint8_t Width;      /* 1, 2 or 4 */
  uint8_t Flags;      /* IT8888_BATCH_OP_WRITE or 0 (read) */
  uint16_t DelayUs;   /* busy wait after the op, <= IT8888_BATCH_MAX_DELAY_US */
  uint16_t Reserved;  /* 0 */
  uint32_t Value;     /* written value (writes) */
} IT8888_PORT_BATCH_OP, *PIT8888_PORT_BATCH_OP;

#pragma pack(pop)

#define IT8888_TRACE_INFO 0u
#define IT8888_TRACE_CFG_READ 1u
#define IT8888_TRACE_CFG_WRITE 2u
#define IT8888_TRACE_IO_READ 3u
#define IT8888_TRACE_IO_WRITE 4u
#define IT8888_TRACE_DMA 5u
#define IT8888_TRACE_VDMA 6u
#define IT8888_TRACE_DDMA 7u
#define IT8888_TRACE_IRQ 8u
#define IT8888_TRACE_ERROR 9u

/* Backward-compatible aliases used by the driver implementation. */
#define IT8888_TRACE_PORT_READ IT8888_TRACE_IO_READ
#define IT8888_TRACE_PORT_WRITE IT8888_TRACE_IO_WRITE

#endif /* IT8888VDMA_PUBLIC_H */














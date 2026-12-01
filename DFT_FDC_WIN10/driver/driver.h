#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <ntdddisk.h>
#include <ntddstor.h>
#include "public.h"
#include "trace.h"
#include "fdc_regs.h"

#define DFTFDC_NT_DEVICE_PREFIX   L"\\Device\\DftFdc"
#define DFTFDC_DOS_DEVICE_PREFIX  L"\\DosDevices\\DftFdc"
#define DFTFDC_MAX_DEVICE_NAME_CHARS 64u

#define DFTFDC_DEFAULT_FDC_BASE FDC_PRIMARY_BASE
#define DFTFDC_DEFAULT_DRIVE    0u
#define DFTFDC_DMA_BUFFER_BYTES 4096u

typedef struct _DFTFDC_FDC_COMMAND_RESULT {
    ULONG Length;
    UCHAR Bytes[DFTFDC_MAX_FDC_RESULT_BYTES];
} DFTFDC_FDC_COMMAND_RESULT, *PDFTFDC_FDC_COMMAND_RESULT;

typedef struct _DEVICE_CONTEXT {
    WDFDEVICE Device;
    ULONG InstanceId;
    WCHAR NtDeviceName[DFTFDC_MAX_DEVICE_NAME_CHARS];
    WCHAR DosDeviceName[DFTFDC_MAX_DEVICE_NAME_CHARS];
    WDFQUEUE Queue;
    WDFWAITLOCK FdcLock;

    WDFINTERRUPT Interrupt;
    BOOLEAN InterruptCreated;
    KEVENT IrqEvent;
    volatile LONG IrqCount;

    BUS_INTERFACE_STANDARD BusInterface;
    BOOLEAN BusInterfaceValid;

    /* pass 1.17: PCI location from PnP properties (0xFFFFFFFF = unknown) */
    ULONG PciBusNumber;
    ULONG PciDevice;
    ULONG PciFunction;

    USHORT FdcBase;
    UCHAR Drive;
    UCHAR TransferMode;
    UCHAR LastDor;
    BOOLEAN CurrentCylinderValid;
    ULONG CurrentCylinder;
    DFTFDC_MEDIA_GEOMETRY_INFO Geometry;

    PVOID DmaBuffer;
    PHYSICAL_ADDRESS DmaPhysical;
    SIZE_T DmaBufferSize;
    BOOLEAN DmaBufferValid;

    ULONG LastHwStatus;
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, DftFdcGetContext)

extern volatile LONG g_DftFdcNextInstance;

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD DftFdcEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE DftFdcEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE DftFdcEvtDeviceReleaseHardware;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL DftFdcEvtIoDeviceControl;
EVT_WDF_INTERRUPT_ISR DftFdcEvtInterruptIsr;
EVT_WDF_INTERRUPT_DPC DftFdcEvtInterruptDpc;

NTSTATUS DftFdcCreateDevice(_Inout_ PWDFDEVICE_INIT DeviceInit);
NTSTATUS DftFdcCreateQueue(_In_ WDFDEVICE Device);
NTSTATUS DftFdcCreateInterrupt(_In_ WDFDEVICE Device);

NTSTATUS It8888QueryBusInterface(_In_ WDFDEVICE Device, _Inout_ PDEVICE_CONTEXT Ctx);
NTSTATUS It8888ReadPciConfig(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Offset, _Out_writes_bytes_(Length) PVOID Buffer, _In_ ULONG Length);
NTSTATUS It8888WritePciConfig(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Offset, _In_reads_bytes_(Length) const VOID* Buffer, _In_ ULONG Length);
NTSTATUS It8888ReadPciConfigU32(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Offset, _Out_ PULONG Value);
NTSTATUS It8888WritePciConfigU32(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Offset, _In_ ULONG Value);
NTSTATUS It8888ReadPciConfigValue(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Offset, _In_ ULONG Width, _Out_ PULONG Value);
NTSTATUS It8888WritePciConfigValue(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Offset, _In_ ULONG Width, _In_ ULONG Value, _Out_opt_ PULONG Before, _Out_opt_ PULONG After);
NTSTATUS It8888ProgramBridgeIoWindow(_In_ ULONG Bus, _In_ ULONG Device, _In_ ULONG Function, _In_ ULONG IoStart, _In_ ULONG IoEnd, _Out_ PDFTFDC_BRIDGE_IOWIN_RESULT Result);
NTSTATUS It8888ProbeBridge(_In_ PDEVICE_CONTEXT Ctx, _Out_ PDFTFDC_BRIDGE_INFO Info);
NTSTATUS It8888ConfigureFdcPath(_In_ PDEVICE_CONTEXT Ctx);
NTSTATUS It8888EnableFdcDecode(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG DecodeTarget, _Out_ PDFTFDC_ENABLE_FDC_DECODE_RESULT Result);
NTSTATUS It8888ProgramDmaChannel2(_In_ PDEVICE_CONTEXT Ctx, _In_ BOOLEAN DeviceToMemory, _In_ PHYSICAL_ADDRESS BufferPhysical, _In_ ULONG Length, _Out_opt_ PBOOLEAN CfgMismatch);
VOID It8888ReadDmaChannel2Completion(_Out_ PUCHAR Status, _Out_ PUSHORT CurrentCount, _Out_ PBOOLEAN TerminalCountReached);
VOID It8888ClearDmaChannel2(_In_ PDEVICE_CONTEXT Ctx);

UCHAR FdcReadPort(_In_ PDEVICE_CONTEXT Ctx, _In_ USHORT Offset);
VOID FdcWritePort(_In_ PDEVICE_CONTEXT Ctx, _In_ USHORT Offset, _In_ UCHAR Value);
UCHAR FdcReadAbsolutePort(_In_ USHORT Port);
VOID FdcWriteAbsolutePort(_In_ USHORT Port, _In_ UCHAR Value);
VOID FdcReadAbsoluteRange(_In_ USHORT BasePort, _In_ USHORT Length, _Out_writes_(Length) PUCHAR Values);
UCHAR FdcReadMsr(_In_ PDEVICE_CONTEXT Ctx);
UCHAR FdcReadDir(_In_ PDEVICE_CONTEXT Ctx);
VOID FdcWriteDor(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Value);
VOID FdcWriteCcr(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Value);
NTSTATUS FdcWaitRqm(_In_ PDEVICE_CONTEXT Ctx, _In_ BOOLEAN WantDio, _In_ ULONG TimeoutMs);
NTSTATUS FdcWriteFifo(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Value);
NTSTATUS FdcReadFifo(_In_ PDEVICE_CONTEXT Ctx, _Out_ PUCHAR Value);
NTSTATUS FdcDrainResult(_In_ PDEVICE_CONTEXT Ctx, _Out_ PDFTFDC_FDC_COMMAND_RESULT Result, _In_ ULONG TimeoutMs);
VOID FdcFlushResultPhase(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG TimeoutMs);
NTSTATUS FdcWaitForIrq(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG TimeoutMs);

NTSTATUS FdcSetGeometry(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG GeometryId);
NTSTATUS FdcGetGeometryById(_In_ ULONG GeometryId, _Out_ PDFTFDC_MEDIA_GEOMETRY_INFO Geometry);
NTSTATUS FdcLbaToChs(_In_ const DFTFDC_MEDIA_GEOMETRY_INFO* Geometry, _In_ ULONG Lba, _Out_ PULONG Cylinder, _Out_ PULONG Head, _Out_ PULONG Sector);

NTSTATUS FdcSpecify(_In_ PDEVICE_CONTEXT Ctx, _In_ BOOLEAN NonDmaMode);
NTSTATUS FdcSenseInterrupt(_In_ PDEVICE_CONTEXT Ctx, _Out_ PUCHAR St0, _Out_ PUCHAR Pcn);
NTSTATUS FdcReset(_In_ PDEVICE_CONTEXT Ctx);
NTSTATUS FdcMotorOn(_In_ PDEVICE_CONTEXT Ctx);
VOID FdcMotorOff(_In_ PDEVICE_CONTEXT Ctx);
NTSTATUS FdcRecalibrate(_In_ PDEVICE_CONTEXT Ctx, _Out_opt_ PDFTFDC_FDC_COMMAND_RESULT Result);
NTSTATUS FdcSeek(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Cylinder, _In_ ULONG Head, _Out_opt_ PDFTFDC_FDC_COMMAND_RESULT Result);
NTSTATUS FdcReadId(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Head, _Out_ PDFTFDC_FDC_COMMAND_RESULT Result);
NTSTATUS FdcReadSector(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Lba, _In_ ULONG UseChs, _In_ ULONG Cylinder, _In_ ULONG Head, _In_ ULONG Sector, _Out_ PDFTFDC_READ_SECTOR_RESULT Result);
NTSTATUS FdcReadSectorPio(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Cylinder, _In_ ULONG Head, _In_ ULONG Sector, _Out_writes_bytes_(DFTFDC_SECTOR_BYTES) PUCHAR Data, _Out_ PDFTFDC_FDC_COMMAND_RESULT FdcResult, _Out_opt_ PULONG DataBytesRead, _Out_opt_ PUCHAR LastMsr, _Out_opt_ PBOOLEAN NdmEarlyEnd, _Out_opt_ PBOOLEAN EndOfCylinderAccepted);
NTSTATUS FdcReadSectorDdma(_In_ PDEVICE_CONTEXT Ctx, _In_ ULONG Cylinder, _In_ ULONG Head, _In_ ULONG Sector, _Out_writes_bytes_(DFTFDC_SECTOR_BYTES) PUCHAR Data, _Out_ PDFTFDC_FDC_COMMAND_RESULT FdcResult, _Out_ PULONG DebugFlags);

/* Pass 1.16: shared result-phase helpers (fdc_rw.c) */
#define FDC_RESULT_CLASS_SHORT      0u  /* fewer than 7 result bytes */
#define FDC_RESULT_CLASS_NORMAL     1u  /* ST0 IC=00, ST1=00, ST2=00 (TC termination) */
#define FDC_RESULT_CLASS_EOC_ONLY   2u  /* ST0 IC=01, ST1=80, ST2=00 (no-TC termination) */
#define FDC_RESULT_CLASS_ERROR      3u  /* anything else */
ULONG FdcClassifyReadResult(_In_ const DFTFDC_FDC_COMMAND_RESULT* FdcResult);
VOID FdcComputeAdvancedChrn(_In_ ULONG Cylinder, _In_ ULONG Head, _In_ ULONG Sector, _In_ ULONG Eot, _Out_ PUCHAR AdvC, _Out_ PUCHAR AdvH, _Out_ PUCHAR AdvR);
BOOLEAN FdcResultChrnIsPlausible(_In_ ULONG Cylinder, _In_ ULONG Head, _In_ ULONG Sector, _In_ const DFTFDC_FDC_COMMAND_RESULT* FdcResult);

/*
 * PIO data-phase timeouts (microseconds).  First byte may take a full
 * rotation (167 ms @360 RPM) plus head load; subsequent bytes arrive one
 * byte-time apart (16-27 us), so 50 ms is already very generous.  The
 * per-byte wait runs at DISPATCH_LEVEL, so keep it short.
 */
#define FDC_PIO_FIRST_BYTE_TIMEOUT_US  1000000u
#define FDC_PIO_BYTE_TIMEOUT_US        50000u

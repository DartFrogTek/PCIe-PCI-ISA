#include "driver.h"


static
NTSTATUS
DftFdcMakeIndexedName(
    _Out_writes_(CchBuffer) PWCHAR Buffer,
    _In_ ULONG CchBuffer,
    _In_ PCWSTR Prefix,
    _In_ ULONG InstanceId
    )
{
    ULONG i = 0;
    ULONG n = InstanceId;
    ULONG digits = 0;
    WCHAR tmp[16];

    if (Buffer == NULL || Prefix == NULL || CchBuffer == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    while (Prefix[i] != L'\0') {
        if (i + 1 >= CchBuffer) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        Buffer[i] = Prefix[i];
        i++;
    }

    do {
        if (digits >= RTL_NUMBER_OF(tmp)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        tmp[digits++] = (WCHAR)(L'0' + (n % 10));
        n /= 10;
    } while (n != 0);

    if (i + digits >= CchBuffer) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    while (digits != 0) {
        Buffer[i++] = tmp[--digits];
    }
    Buffer[i] = L'\0';
    return STATUS_SUCCESS;
}

static
NTSTATUS
DftFdcAllocateDmaBuffer(
    _Inout_ PDEVICE_CONTEXT Ctx
    )
{
    PHYSICAL_ADDRESS low;
    PHYSICAL_ADDRESS high;
    PHYSICAL_ADDRESS boundary;

    low.QuadPart = 0;
    boundary.QuadPart = 0x10000ull;   /* never cross a 64 KB ISA DMA page */

    /*
     * Pass 1.16: try below 16 MB first so the classic 24-bit ISA DMA address
     * (+0/+1/+2) is sufficient and the IT8888 "extended A[31:24]" mode
     * (Cfg_44h bit 3, whose +3 register semantics are not yet confirmed) is
     * never exercised.  Fall back to below 4 GB with EXTADDR if the low
     * region is exhausted.
     *
     * Pass 2 note: replace this with WdfDmaEnablerCreate + WdfCommonBufferCreate
     * so the buffer is reachable through an IOMMU (VT-d / Kernel DMA
     * Protection).  A raw MmGetPhysicalAddress is only valid while the IOMMU
     * is off or identity-mapped; with it on, IT8888 master writes are faulted
     * and the only symptom is "DMA never completes".
     */
    high.QuadPart = 0x00FFFFFFull;
    Ctx->DmaBuffer = MmAllocateContiguousMemorySpecifyCache(DFTFDC_DMA_BUFFER_BYTES,
                                                            low,
                                                            high,
                                                            boundary,
                                                            MmCached);
    if (Ctx->DmaBuffer == NULL) {
        DftFdcTrace("DMA bounce buffer below 16MB unavailable, retrying below 4GB\n");
        high.QuadPart = 0xFFFFFFFFull;
        Ctx->DmaBuffer = MmAllocateContiguousMemorySpecifyCache(DFTFDC_DMA_BUFFER_BYTES,
                                                                low,
                                                                high,
                                                                boundary,
                                                                MmCached);
    }
    if (Ctx->DmaBuffer == NULL) {
        DftFdcTrace("DMA bounce buffer allocation failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Ctx->DmaBuffer, DFTFDC_DMA_BUFFER_BYTES);
    Ctx->DmaPhysical = MmGetPhysicalAddress(Ctx->DmaBuffer);
    Ctx->DmaBufferSize = DFTFDC_DMA_BUFFER_BYTES;
    Ctx->DmaBufferValid = TRUE;

    DftFdcTrace("DMA bounce buffer VA=%p PA=%I64x bytes=%Iu\n",
                Ctx->DmaBuffer,
                Ctx->DmaPhysical.QuadPart,
                Ctx->DmaBufferSize);

    return STATUS_SUCCESS;
}

static
VOID
DftFdcFreeDmaBuffer(
    _Inout_ PDEVICE_CONTEXT Ctx
    )
{
    if (Ctx->DmaBuffer != NULL) {
        MmFreeContiguousMemory(Ctx->DmaBuffer);
        Ctx->DmaBuffer = NULL;
    }
    Ctx->DmaPhysical.QuadPart = 0;
    Ctx->DmaBufferSize = 0;
    Ctx->DmaBufferValid = FALSE;
}

NTSTATUS
DftFdcCreateDevice(
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    NTSTATUS status;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDFDEVICE device;
    PDEVICE_CONTEXT ctx;
    UNICODE_STRING ntName;
    UNICODE_STRING symLink;
    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    ULONG instanceId;
    WCHAR ntNameBuffer[DFTFDC_MAX_DEVICE_NAME_CHARS];
    WCHAR dosNameBuffer[DFTFDC_MAX_DEVICE_NAME_CHARS];

    instanceId = (ULONG)InterlockedIncrement(&g_DftFdcNextInstance);

    status = DftFdcMakeIndexedName(ntNameBuffer,
                                    RTL_NUMBER_OF(ntNameBuffer),
                                    DFTFDC_NT_DEVICE_PREFIX,
                                    instanceId);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = DftFdcMakeIndexedName(dosNameBuffer,
                                    RTL_NUMBER_OF(dosNameBuffer),
                                    DFTFDC_DOS_DEVICE_PREFIX,
                                    instanceId);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_UNKNOWN);
    WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoBuffered);

    /*
       Pass 1 exposes a named diagnostic control device.  Without an explicit
       SDDL, the default security on some Windows installs allows the driver to
       load but returns ERROR_ACCESS_DENIED when dftfdcctl opens \\.\DftFdcN
       from a normal shell.  Keep this permissive for hardware bring-up; Pass 2
       can tighten it if desired.
    */
    {
        DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;WD)");
        status = WdfDeviceInitAssignSDDLString(DeviceInit, &sddl);
        if (!NT_SUCCESS(status)) {
            DftFdcTrace("WdfDeviceInitAssignSDDLString failed %!STATUS!\n", status);
            return status;
        }
    }

    RtlInitUnicodeString(&ntName, ntNameBuffer);
    status = WdfDeviceInitAssignName(DeviceInit, &ntName);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("WdfDeviceInitAssignName %ws failed %!STATUS!\n", ntNameBuffer, status);
        return status;
    }

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = DftFdcEvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = DftFdcEvtDeviceReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DEVICE_CONTEXT);
    attributes.ExecutionLevel = WdfExecutionLevelPassive;

    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("WdfDeviceCreate failed %!STATUS!\n", status);
        return status;
    }

    ctx = DftFdcGetContext(device);
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->Device = device;
    ctx->InstanceId = instanceId;
    RtlCopyMemory(ctx->NtDeviceName, ntNameBuffer, sizeof(ctx->NtDeviceName));
    RtlCopyMemory(ctx->DosDeviceName, dosNameBuffer, sizeof(ctx->DosDeviceName));
    ctx->FdcBase = DFTFDC_DEFAULT_FDC_BASE;
    ctx->Drive = DFTFDC_DEFAULT_DRIVE;
    ctx->TransferMode = DFTFDC_TRANSFER_PIO;
    ctx->PciBusNumber = 0xFFFFFFFFul;
    ctx->PciDevice = 0xFFFFFFFFul;
    ctx->PciFunction = 0xFFFFFFFFul;
    KeInitializeEvent(&ctx->IrqEvent, NotificationEvent, FALSE);

    status = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &ctx->FdcLock);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("WdfWaitLockCreate failed %!STATUS!\n", status);
        return status;
    }

    status = FdcSetGeometry(ctx, DFTFDC_GEOMETRY_360K);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = DftFdcCreateQueue(device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = DftFdcCreateInterrupt(device);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("WdfInterruptCreate failed %!STATUS!; continuing without connected interrupt until PnP resources are available\n", status);
        status = STATUS_SUCCESS;
    }

    RtlInitUnicodeString(&symLink, dosNameBuffer);
    status = WdfDeviceCreateSymbolicLink(device, &symLink);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("WdfDeviceCreateSymbolicLink failed %!STATUS!\n", status);
        return status;
    }

    DftFdcTrace("Device created: %ws -> %ws\n", ntNameBuffer, dosNameBuffer);
    return STATUS_SUCCESS;
}

NTSTATUS
DftFdcEvtDevicePrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PDEVICE_CONTEXT ctx = DftFdcGetContext(Device);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    DftFdcTrace("PrepareHardware\n");

    /*
     * Pass 1.17: record where on PCI this bridge lives so `dftfdcctl list`
     * can tell two IT8888 devices apart.  DevicePropertyAddress for a PCI
     * device is (Device << 16) | Function.
     */
    {
        ULONG busNumber = 0;
        ULONG address = 0;
        ULONG len = 0;
        NTSTATUS qs;

        qs = WdfDeviceQueryProperty(Device, DevicePropertyBusNumber, sizeof(busNumber), &busNumber, &len);
        if (NT_SUCCESS(qs) && len == sizeof(busNumber)) {
            ctx->PciBusNumber = busNumber;
        }
        qs = WdfDeviceQueryProperty(Device, DevicePropertyAddress, sizeof(address), &address, &len);
        if (NT_SUCCESS(qs) && len == sizeof(address)) {
            ctx->PciDevice = (address >> 16) & 0xFFFFul;
            ctx->PciFunction = address & 0xFFFFul;
        }
        DftFdcTrace("PCI location bus=%lu dev=%lu fn=%lu\n", ctx->PciBusNumber, ctx->PciDevice, ctx->PciFunction);
    }

    if (!ctx->DmaBufferValid) {
        status = DftFdcAllocateDmaBuffer(ctx);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    status = It8888QueryBusInterface(Device, ctx);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("IT8888 PCI bus interface query failed %!STATUS!\n", status);
    }

    status = It8888ConfigureFdcPath(ctx);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("It8888ConfigureFdcPath returned %!STATUS!\n", status);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
DftFdcEvtDeviceReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PDEVICE_CONTEXT ctx = DftFdcGetContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    DftFdcTrace("ReleaseHardware\n");
    FdcMotorOff(ctx);

    if (ctx->BusInterfaceValid && ctx->BusInterface.InterfaceDereference != NULL) {
        ctx->BusInterface.InterfaceDereference(ctx->BusInterface.Context);
    }
    ctx->BusInterfaceValid = FALSE;

    DftFdcFreeDmaBuffer(ctx);
    return STATUS_SUCCESS;
}

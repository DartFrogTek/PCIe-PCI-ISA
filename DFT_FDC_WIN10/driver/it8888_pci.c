#include "driver.h"

/*
 * Keep this local instead of depending on wdmguid.h/Wdmguid.lib so the
 * direct WDK build stays self-contained like the IT8888 manual build path.
 * GUID_BUS_INTERFACE_STANDARD = {496B8280-6F25-11D0-BEAF-08002BE2092F}
 */
static const GUID DFTFDC_GUID_BUS_INTERFACE_STANDARD =
    { 0x496B8280, 0x6F25, 0x11D0, { 0xBE, 0xAF, 0x08, 0x00, 0x2B, 0xE2, 0x09, 0x2F } };

NTSTATUS
It8888QueryBusInterface(
    _In_ WDFDEVICE Device,
    _Inout_ PDEVICE_CONTEXT Ctx
    )
{
    NTSTATUS status;

    RtlZeroMemory(&Ctx->BusInterface, sizeof(Ctx->BusInterface));
    Ctx->BusInterfaceValid = FALSE;

    status = WdfFdoQueryForInterface(Device,
                                     &DFTFDC_GUID_BUS_INTERFACE_STANDARD,
                                     (PINTERFACE)&Ctx->BusInterface,
                                     sizeof(BUS_INTERFACE_STANDARD),
                                     1,
                                     NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    Ctx->BusInterfaceValid = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS
It8888ReadPciConfig(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length
    )
{
    ULONG read;

    if (!Ctx->BusInterfaceValid || Ctx->BusInterface.GetBusData == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }

    RtlZeroMemory(Buffer, Length);

    read = Ctx->BusInterface.GetBusData(Ctx->BusInterface.Context,
                                        PCI_WHICHSPACE_CONFIG,
                                        Buffer,
                                        Offset,
                                        Length);
    if (read != Length) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}


NTSTATUS
It8888WritePciConfig(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Offset,
    _In_reads_bytes_(Length) const VOID* Buffer,
    _In_ ULONG Length
    )
{
    ULONG written;

    if (!Ctx->BusInterfaceValid || Ctx->BusInterface.SetBusData == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }

    written = Ctx->BusInterface.SetBusData(Ctx->BusInterface.Context,
                                           PCI_WHICHSPACE_CONFIG,
                                           (PVOID)Buffer,
                                           Offset,
                                           Length);
    if (written != Length) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
It8888ReadPciConfigU32(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Offset,
    _Out_ PULONG Value
    )
{
    return It8888ReadPciConfig(Ctx, Offset, Value, sizeof(*Value));
}

NTSTATUS
It8888WritePciConfigU32(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Offset,
    _In_ ULONG Value
    )
{
    return It8888WritePciConfig(Ctx, Offset, &Value, sizeof(Value));
}

NTSTATUS
It8888ProbeBridge(
    _In_ PDEVICE_CONTEXT Ctx,
    _Out_ PDFTFDC_BRIDGE_INFO Info
    )
{
    NTSTATUS status;
    UCHAR cfg[0x40];

    RtlZeroMemory(Info, sizeof(*Info));
    Info->BusInterfaceValid = Ctx->BusInterfaceValid ? 1u : 0u;

    status = It8888ReadPciConfig(Ctx, 0, cfg, sizeof(cfg));
    Info->Status = (ULONG)status;
    if (!NT_SUCCESS(status)) {
        return status;
    }

    Info->VendorId = (USHORT)(cfg[0] | ((USHORT)cfg[1] << 8));
    Info->DeviceId = (USHORT)(cfg[2] | ((USHORT)cfg[3] << 8));
    Info->CommandStatus = (ULONG)(cfg[4] | ((ULONG)cfg[5] << 8) | ((ULONG)cfg[6] << 16) | ((ULONG)cfg[7] << 24));
    Info->RevisionId = cfg[8];
    Info->ProgIf = cfg[9];
    Info->SubClass = cfg[10];
    Info->ClassCode = cfg[11];
    Info->HeaderType = cfg[0x0E];

    return STATUS_SUCCESS;
}

NTSTATUS
It8888ReadPciConfigValue(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Offset,
    _In_ ULONG Width,
    _Out_ PULONG Value
    )
{
    NTSTATUS status;
    UCHAR v8;
    USHORT v16;
    ULONG v32;

    if (Value == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *Value = 0;

    if (Width == 1) {
        status = It8888ReadPciConfig(Ctx, Offset, &v8, sizeof(v8));
        if (NT_SUCCESS(status)) *Value = v8;
        return status;
    }
    if (Width == 2) {
        if ((Offset & 1u) != 0) return STATUS_INVALID_PARAMETER;
        status = It8888ReadPciConfig(Ctx, Offset, &v16, sizeof(v16));
        if (NT_SUCCESS(status)) *Value = v16;
        return status;
    }
    if (Width == 4) {
        if ((Offset & 3u) != 0) return STATUS_INVALID_PARAMETER;
        status = It8888ReadPciConfig(Ctx, Offset, &v32, sizeof(v32));
        if (NT_SUCCESS(status)) *Value = v32;
        return status;
    }

    return STATUS_INVALID_PARAMETER;
}

NTSTATUS
It8888WritePciConfigValue(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Offset,
    _In_ ULONG Width,
    _In_ ULONG Value,
    _Out_opt_ PULONG Before,
    _Out_opt_ PULONG After
    )
{
    NTSTATUS status;
    UCHAR v8;
    USHORT v16;
    ULONG v32;
    ULONG before;
    ULONG after;

    if (Before != NULL) *Before = 0;
    if (After != NULL) *After = 0;

    status = It8888ReadPciConfigValue(Ctx, Offset, Width, &before);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (Width == 1) {
        v8 = (UCHAR)Value;
        status = It8888WritePciConfig(Ctx, Offset, &v8, sizeof(v8));
    } else if (Width == 2) {
        if ((Offset & 1u) != 0) return STATUS_INVALID_PARAMETER;
        v16 = (USHORT)Value;
        status = It8888WritePciConfig(Ctx, Offset, &v16, sizeof(v16));
    } else if (Width == 4) {
        if ((Offset & 3u) != 0) return STATUS_INVALID_PARAMETER;
        v32 = Value;
        status = It8888WritePciConfig(Ctx, Offset, &v32, sizeof(v32));
    } else {
        return STATUS_INVALID_PARAMETER;
    }

    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = It8888ReadPciConfigValue(Ctx, Offset, Width, &after);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (Before != NULL) *Before = before;
    if (After != NULL) *After = after;
    return STATUS_SUCCESS;
}

/*
 * Pass-1 diagnostic-only raw PCI config access for upstream bridge window
 * programming. This mirrors the old it8888ctl bridge-iowin bring-up path.
 * It uses legacy CF8/CFC config mechanism because the FDO bus interface only
 * exposes this IT8888 device's own config space, not arbitrary parent bridges.
 */
#define DFTFDC_PCI_CFG_ADDR 0x0CF8u
#define DFTFDC_PCI_CFG_DATA 0x0CFCu

static ULONG
DftFdcPciRawAddress(
    _In_ ULONG Bus,
    _In_ ULONG Device,
    _In_ ULONG Function,
    _In_ ULONG Offset
    )
{
    return 0x80000000ul |
           ((Bus & 0xFFul) << 16) |
           ((Device & 0x1Ful) << 11) |
           ((Function & 0x07ul) << 8) |
           (Offset & 0xFCul);
}

static UCHAR
DftFdcPciRawRead8(
    _In_ ULONG Bus,
    _In_ ULONG Device,
    _In_ ULONG Function,
    _In_ ULONG Offset
    )
{
    ULONG value;
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_ADDR,
                     DftFdcPciRawAddress(Bus, Device, Function, Offset));
    value = READ_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_DATA);
    return (UCHAR)((value >> ((Offset & 3u) * 8u)) & 0xFFu);
}

static USHORT
DftFdcPciRawRead16(
    _In_ ULONG Bus,
    _In_ ULONG Device,
    _In_ ULONG Function,
    _In_ ULONG Offset
    )
{
    ULONG value;
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_ADDR,
                     DftFdcPciRawAddress(Bus, Device, Function, Offset));
    value = READ_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_DATA);
    return (USHORT)((value >> ((Offset & 2u) * 8u)) & 0xFFFFu);
}

static VOID
DftFdcPciRawWrite8(
    _In_ ULONG Bus,
    _In_ ULONG Device,
    _In_ ULONG Function,
    _In_ ULONG Offset,
    _In_ UCHAR Value
    )
{
    ULONG aligned;
    ULONG value;
    ULONG shift;

    aligned = Offset & 0xFCu;
    shift = (Offset & 3u) * 8u;
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_ADDR,
                     DftFdcPciRawAddress(Bus, Device, Function, aligned));
    value = READ_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_DATA);
    value = (value & ~(0xFFul << shift)) | (((ULONG)Value) << shift);
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_ADDR,
                     DftFdcPciRawAddress(Bus, Device, Function, aligned));
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_DATA, value);
}

static VOID
DftFdcPciRawWrite16(
    _In_ ULONG Bus,
    _In_ ULONG Device,
    _In_ ULONG Function,
    _In_ ULONG Offset,
    _In_ USHORT Value
    )
{
    ULONG aligned;
    ULONG value;
    ULONG shift;

    aligned = Offset & 0xFCu;
    shift = (Offset & 2u) * 8u;
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_ADDR,
                     DftFdcPciRawAddress(Bus, Device, Function, aligned));
    value = READ_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_DATA);
    value = (value & ~(0xFFFFul << shift)) | (((ULONG)Value) << shift);
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_ADDR,
                     DftFdcPciRawAddress(Bus, Device, Function, aligned));
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)DFTFDC_PCI_CFG_DATA, value);
}

NTSTATUS
It8888ProgramBridgeIoWindow(
    _In_ ULONG Bus,
    _In_ ULONG Device,
    _In_ ULONG Function,
    _In_ ULONG IoStart,
    _In_ ULONG IoEnd,
    _Out_ PDFTFDC_BRIDGE_IOWIN_RESULT Result
    )
{
    USHORT command;
    UCHAR ioBase;
    UCHAR ioLimit;
    USHORT ioBaseUpper;
    USHORT ioLimitUpper;
    UCHAR newBase;
    UCHAR newLimit;
    USHORT newBaseUpper;
    USHORT newLimitUpper;

    if (Result == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Result, sizeof(*Result));
    Result->Bus = Bus;
    Result->Device = Device;
    Result->Function = Function;
    Result->IoStart = IoStart;
    Result->IoEnd = IoEnd;

    if (Bus > 255 || Device > 31 || Function > 7 || IoStart > IoEnd || IoEnd > 0xFFFFul) {
        Result->Status = (ULONG)STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }

    if ((IoStart & 0xFFFu) != 0 || (IoEnd & 0xFFFu) != 0xFFFu) {
        Result->Status = (ULONG)STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }

    command = DftFdcPciRawRead16(Bus, Device, Function, 0x04u);
    ioBase = DftFdcPciRawRead8(Bus, Device, Function, 0x1Cu);
    ioLimit = DftFdcPciRawRead8(Bus, Device, Function, 0x1Du);
    ioBaseUpper = DftFdcPciRawRead16(Bus, Device, Function, 0x30u);
    ioLimitUpper = DftFdcPciRawRead16(Bus, Device, Function, 0x32u);

    Result->CommandBefore = command;
    Result->IoBaseBefore = ioBase;
    Result->IoLimitBefore = ioLimit;
    Result->IoBaseUpperBefore = ioBaseUpper;
    Result->IoLimitUpperBefore = ioLimitUpper;

    newBase = (UCHAR)((IoStart >> 8) & 0xF0u);
    newLimit = (UCHAR)((IoEnd >> 8) & 0xF0u);
    newBaseUpper = (USHORT)((IoStart >> 16) & 0xFFFFu);
    newLimitUpper = (USHORT)((IoEnd >> 16) & 0xFFFFu);

    DftFdcPciRawWrite16(Bus, Device, Function, 0x04u, (USHORT)(command | 0x0001u));
    DftFdcPciRawWrite8(Bus, Device, Function, 0x1Cu, newBase);
    DftFdcPciRawWrite8(Bus, Device, Function, 0x1Du, newLimit);
    DftFdcPciRawWrite16(Bus, Device, Function, 0x30u, newBaseUpper);
    DftFdcPciRawWrite16(Bus, Device, Function, 0x32u, newLimitUpper);

    Result->CommandAfter = DftFdcPciRawRead16(Bus, Device, Function, 0x04u);
    Result->IoBaseAfter = DftFdcPciRawRead8(Bus, Device, Function, 0x1Cu);
    Result->IoLimitAfter = DftFdcPciRawRead8(Bus, Device, Function, 0x1Du);
    Result->IoBaseUpperAfter = DftFdcPciRawRead16(Bus, Device, Function, 0x30u);
    Result->IoLimitUpperAfter = DftFdcPciRawRead16(Bus, Device, Function, 0x32u);

    Result->Status = STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

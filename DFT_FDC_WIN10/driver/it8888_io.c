#include "driver.h"

#define IT8888_CFG_COMMAND        0x04u
#define IT8888_CFG_IO_SPACE_0     0x58u
#define IT8888_CFG_IO_SPACE_1     0x5Cu

#define IT8888_PCI_COMMAND_IO     0x0001u
#define IT8888_PCI_COMMAND_MASTER 0x0004u

#define IT8888_POS_IO_ENABLE      0x80000000ul
#define IT8888_POS_IO_SPEED_FAST  0x60000000ul
#define IT8888_POS_IO_SIZE_8      0x03000000ul
#define IT8888_POS_IO_ALIAS        0x10000000ul

static
ULONG
It8888MakePositiveIoDecode8(
    _In_ USHORT BasePort,
    _In_ BOOLEAN AliasEnable
    )
{
    return IT8888_POS_IO_ENABLE |
           IT8888_POS_IO_SPEED_FAST |
           (AliasEnable ? IT8888_POS_IO_ALIAS : 0ul) |
           IT8888_POS_IO_SIZE_8 |
           ((ULONG)BasePort & 0x0000FFFFul);
}

static
NTSTATUS
It8888EnablePciIoAndMaster(
    _In_ PDEVICE_CONTEXT Ctx,
    _Out_opt_ PULONG Before,
    _Out_opt_ PULONG After
    )
{
    NTSTATUS status;
    USHORT cmd;

    if (Before != NULL) {
        *Before = 0;
    }
    if (After != NULL) {
        *After = 0;
    }

    status = It8888ReadPciConfig(Ctx, IT8888_CFG_COMMAND, &cmd, sizeof(cmd));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (Before != NULL) {
        *Before = cmd;
    }

    cmd = (USHORT)(cmd | IT8888_PCI_COMMAND_IO | IT8888_PCI_COMMAND_MASTER);

    status = It8888WritePciConfig(Ctx, IT8888_CFG_COMMAND, &cmd, sizeof(cmd));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = It8888ReadPciConfig(Ctx, IT8888_CFG_COMMAND, &cmd, sizeof(cmd));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (After != NULL) {
        *After = cmd;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
It8888ConfigureFdcPath(
    _In_ PDEVICE_CONTEXT Ctx
    )
{
    ULONG before;
    ULONG after;
    NTSTATUS status;

    /*
     * Do not automatically claim 0x3F0/0x370 here. The test machine currently
     * has two IT8888 device instances, and auto-enabling the same positive I/O
     * decoder on both would make diagnosis harder. Pass 1 claims FDC decode
     * only when the user runs:
     *
     *   dftfdcctl --index N enable-fdc-decode primary|secondary|both
     *
     * This prepare path only makes sure the PCI command register permits I/O
     * cycles and later bus-master/DDMA work.
     */
    status = It8888EnablePciIoAndMaster(Ctx, &before, &after);
    DftFdcTrace("It8888ConfigureFdcPath: PCI command %04lx -> %04lx status=%!STATUS!\n",
                before,
                after,
                status);
    return status;
}

NTSTATUS
It8888EnableFdcDecode(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG DecodeTarget,
    _Out_ PDFTFDC_ENABLE_FDC_DECODE_RESULT Result
    )
{
    NTSTATUS status;
    ULONG io0;
    ULONG io1;
    ULONG io0New;
    ULONG io1New;
    BOOLEAN aliasEnable;
    USHORT decodeBase;
    USHORT accessBase;

    RtlZeroMemory(Result, sizeof(*Result));
    Result->DecodeTarget = DecodeTarget;

    if (DecodeTarget != DFTFDC_DECODE_PRIMARY &&
        DecodeTarget != DFTFDC_DECODE_SECONDARY &&
        DecodeTarget != DFTFDC_DECODE_BOTH &&
        DecodeTarget != DFTFDC_DECODE_PRIMARY_ALIAS &&
        DecodeTarget != DFTFDC_DECODE_SECONDARY_ALIAS &&
        DecodeTarget != DFTFDC_DECODE_BOTH_ALIAS) {
        Result->Status = (ULONG)STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }

    aliasEnable = (DecodeTarget == DFTFDC_DECODE_PRIMARY_ALIAS ||
                   DecodeTarget == DFTFDC_DECODE_SECONDARY_ALIAS ||
                   DecodeTarget == DFTFDC_DECODE_BOTH_ALIAS) ? TRUE : FALSE;

    status = It8888EnablePciIoAndMaster(Ctx,
                                        &Result->PciCommandBefore,
                                        &Result->PciCommandAfter);
    if (!NT_SUCCESS(status)) {
        Result->Status = (ULONG)status;
        return status;
    }

    status = It8888ReadPciConfigU32(Ctx, IT8888_CFG_IO_SPACE_0, &io0);
    if (!NT_SUCCESS(status)) {
        Result->Status = (ULONG)status;
        return status;
    }

    status = It8888ReadPciConfigU32(Ctx, IT8888_CFG_IO_SPACE_1, &io1);
    if (!NT_SUCCESS(status)) {
        Result->Status = (ULONG)status;
        return status;
    }

    Result->IoSpace0Before = io0;
    Result->IoSpace1Before = io1;

    /*
     * Legacy decode mode:
     *   PCI/CPU access 0x03F0 -> ISA 0x03F0.
     *
     * Alias decode mode:
     *   Program the IT8888 window at the legacy base with Alias Enable set,
     *   then access it through a high PCI I/O alias such as 0x83F0.  This is
     *   useful on modern systems where the upstream PCIe/PCI path may not
     *   forward low legacy I/O cycles like 0x03F0 to the add-in bridge.  The
     *   IT8888 compare ignores A[15:10] when alias is enabled, while many
     *   legacy ISA cards only decode the low 10 I/O address bits.
     */
    if (DecodeTarget == DFTFDC_DECODE_PRIMARY || DecodeTarget == DFTFDC_DECODE_PRIMARY_ALIAS) {
        decodeBase = FDC_PRIMARY_BASE;
        accessBase = aliasEnable ? DFTFDC_FDC_ALIAS_PRIMARY : FDC_PRIMARY_BASE;
        io0New = It8888MakePositiveIoDecode8(decodeBase, aliasEnable);
        io1New = io1;
        Ctx->FdcBase = accessBase;
    } else if (DecodeTarget == DFTFDC_DECODE_SECONDARY || DecodeTarget == DFTFDC_DECODE_SECONDARY_ALIAS) {
        decodeBase = FDC_SECONDARY_BASE;
        accessBase = aliasEnable ? DFTFDC_FDC_ALIAS_SECONDARY : FDC_SECONDARY_BASE;
        io0New = It8888MakePositiveIoDecode8(decodeBase, aliasEnable);
        io1New = io1;
        Ctx->FdcBase = accessBase;
    } else {
        decodeBase = FDC_PRIMARY_BASE;
        accessBase = aliasEnable ? DFTFDC_FDC_ALIAS_PRIMARY : FDC_PRIMARY_BASE;
        io0New = It8888MakePositiveIoDecode8(FDC_PRIMARY_BASE, aliasEnable);
        io1New = It8888MakePositiveIoDecode8(FDC_SECONDARY_BASE, aliasEnable);
        Ctx->FdcBase = accessBase;
    }

    status = It8888WritePciConfigU32(Ctx, IT8888_CFG_IO_SPACE_0, io0New);
    if (!NT_SUCCESS(status)) {
        Result->Status = (ULONG)status;
        return status;
    }

    if (DecodeTarget == DFTFDC_DECODE_BOTH || DecodeTarget == DFTFDC_DECODE_BOTH_ALIAS) {
        status = It8888WritePciConfigU32(Ctx, IT8888_CFG_IO_SPACE_1, io1New);
        if (!NT_SUCCESS(status)) {
            Result->Status = (ULONG)status;
            return status;
        }
    }

    status = It8888ReadPciConfigU32(Ctx, IT8888_CFG_IO_SPACE_0, &Result->IoSpace0After);
    if (!NT_SUCCESS(status)) {
        Result->Status = (ULONG)status;
        return status;
    }

    status = It8888ReadPciConfigU32(Ctx, IT8888_CFG_IO_SPACE_1, &Result->IoSpace1After);
    if (!NT_SUCCESS(status)) {
        Result->Status = (ULONG)status;
        return status;
    }

    Result->ActiveBasePort = Ctx->FdcBase;
    Result->DecodeBasePort = decodeBase;
    Result->Flags = aliasEnable ? (DFTFDC_DECODE_FLAG_ALIAS_ENABLE | DFTFDC_DECODE_FLAG_USE_ALT_ACCESS_BASE) : 0ul;

    /*
     * Pass 1.5 safety change:
     *
     * Do not perform any automatic ISA port reads as a side effect of enabling
     * decode.  After upstream bridge windows are opened, some side-effectful
     * or marginal ISA cards can hold the cycle/IOCHRDY path long enough to
     * freeze the machine.  Keep this IOCTL to config writes only.  Use
     * user-mode raw-in-walk to print the exact port before each single read.
     */

    Result->Status = STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

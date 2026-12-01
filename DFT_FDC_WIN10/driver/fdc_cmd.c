#include "driver.h"

static
VOID
FdcSmallDelayMs(
    _In_ ULONG Ms
    )
{
    LARGE_INTEGER delay;
    delay.QuadPart = -((LONGLONG)Ms) * 10000ll;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
}

NTSTATUS
FdcSpecify(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ BOOLEAN NonDmaMode
    )
{
    NTSTATUS status;
    UCHAR b2;

    /*
     * Byte 1: SRT (high nibble, 16 - value, 1 ms units @500 kbps) | HUT (low
     * nibble, 16 ms units @500 kbps).  0xDF = SRT 3 ms / HUT 240 ms at 500 kbps,
     * scaling to 5 ms / 400 ms at 300 kbps.  FD-55GFR track-to-track is 3 ms.
     *
     * Byte 2: HLT (bits 7:1, 2 ms units @500 kbps) | ND (bit 0).
     * Pass 1.16 fix: the old value 0x02 was only 4 ms @500k / 6.7 ms @300k
     * (the comment claimed 16 ms).  A 5.25" drive wants ~30 ms head-load time,
     * so use HLT = 0x10 (32 ms @500k, ~53 ms @300k).  HLT is only paid when the
     * head is (re)loaded, not per sector.
     */
    b2 = (UCHAR)(FDC_SPECIFY_HLT << 1);
    if (NonDmaMode) {
        b2 |= 0x01u;
    }

    status = FdcWriteFifo(Ctx, FDC_CMD_SPECIFY);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, FDC_SPECIFY_SRT_HUT);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, b2);
    if (!NT_SUCCESS(status)) return status;

    return STATUS_SUCCESS;
}

NTSTATUS
FdcSenseInterrupt(
    _In_ PDEVICE_CONTEXT Ctx,
    _Out_ PUCHAR St0,
    _Out_ PUCHAR Pcn
    )
{
    NTSTATUS status;

    status = FdcWriteFifo(Ctx, FDC_CMD_SENSE_INTERRUPT);
    if (!NT_SUCCESS(status)) return status;
    status = FdcReadFifo(Ctx, St0);
    if (!NT_SUCCESS(status)) return status;
    status = FdcReadFifo(Ctx, Pcn);
    if (!NT_SUCCESS(status)) return status;

    return STATUS_SUCCESS;
}

NTSTATUS
FdcReset(
    _In_ PDEVICE_CONTEXT Ctx
    )
{
    NTSTATUS status;
    ULONG i;

    DftFdcTrace("FDC reset, rate=%lu kbps\n", Ctx->Geometry.DataRateKbps);

    FdcWriteDor(Ctx, 0x00);
    Ctx->CurrentCylinderValid = FALSE;
    FdcSmallDelayMs(20);
    KeClearEvent(&Ctx->IrqEvent);
    FdcWriteCcr(Ctx, Ctx->Geometry.RateSelect);
    /*
     * Pass 1.17: no DSR (base+4) write.  On 82077-class parts DSR is a
     * second rate register; on 765/8272/37C65 boards such as the DTK PII-101
     * base+4 is read-only MSR and a write there has hung the ISA cycle on this
     * card.  CCR alone sets the rate on every controller we care about.
     */
    FdcWriteDor(Ctx, FDC_DOR_RESET | FDC_DOR_DMA_IRQ | (Ctx->Drive & FDC_DOR_DRIVE_MASK));

    /* Reset normally raises an interrupt. Some bridge setups may not route it yet. */
    (VOID)FdcWaitForIrq(Ctx, 1000);

    for (i = 0; i < 4; i++) {
        UCHAR st0 = 0, pcn = 0;
        status = FdcSenseInterrupt(Ctx, &st0, &pcn);
        if (!NT_SUCCESS(status)) {
            break;
        }
        DftFdcTrace("Sense after reset[%lu]: ST0=%02x PCN=%02x\n", i, st0, pcn);
    }

    status = FdcSpecify(Ctx, Ctx->TransferMode == DFTFDC_TRANSFER_PIO ? TRUE : FALSE);
    return status;
}

NTSTATUS
FdcMotorOn(
    _In_ PDEVICE_CONTEXT Ctx
    )
{
    UCHAR motorBit;
    UCHAR dor;

    motorBit = (UCHAR)(FDC_DOR_MOTOR0 << (Ctx->Drive & 0x03));
    dor = (UCHAR)(FDC_DOR_RESET | FDC_DOR_DMA_IRQ | motorBit | (Ctx->Drive & FDC_DOR_DRIVE_MASK));

    /*
     * Pass 1.11 speed fix: do not pay the 500 ms spin-up delay on every
     * sector.  Keep the motor running across a dump and only delay when the
     * motor bit transitions from off to on.
     */
    if ((Ctx->LastDor & motorBit) != 0) {
        FdcWriteDor(Ctx, dor);
        return STATUS_SUCCESS;
    }

    FdcWriteDor(Ctx, dor);
    FdcSmallDelayMs(500);
    return STATUS_SUCCESS;
}

VOID
FdcMotorOff(
    _In_ PDEVICE_CONTEXT Ctx
    )
{
    FdcWriteDor(Ctx, (UCHAR)(FDC_DOR_RESET | FDC_DOR_DMA_IRQ | (Ctx->Drive & FDC_DOR_DRIVE_MASK)));
}

NTSTATUS
FdcRecalibrate(
    _In_ PDEVICE_CONTEXT Ctx,
    _Out_opt_ PDFTFDC_FDC_COMMAND_RESULT Result
    )
{
    NTSTATUS status;
    UCHAR st0 = 0;
    UCHAR pcn = 0;

    if (Result != NULL) {
        RtlZeroMemory(Result, sizeof(*Result));
    }

    KeClearEvent(&Ctx->IrqEvent);
    status = FdcMotorOn(Ctx);
    if (!NT_SUCCESS(status)) goto Done;

    status = FdcWriteFifo(Ctx, FDC_CMD_RECALIBRATE);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, Ctx->Drive & 0x03u);
    if (!NT_SUCCESS(status)) goto Done;

    status = FdcWaitForIrq(Ctx, 3000);
    if (!NT_SUCCESS(status)) {
        /*
         * IRQ routing may not be working yet through the bridge. For seek-like
         * commands the FDC still latches completion status, so fall through and
         * poll SENSE INTERRUPT before declaring failure.
         */
        DftFdcTrace("Recalibrate IRQ wait failed %!STATUS!, trying SENSE anyway\n", status);
    }

    status = FdcSenseInterrupt(Ctx, &st0, &pcn);
    if (!NT_SUCCESS(status)) goto Done;

    if (Result != NULL) {
        RtlZeroMemory(Result, sizeof(*Result));
        Result->Length = 2;
        Result->Bytes[0] = st0;
        Result->Bytes[1] = pcn;
    }

    if ((st0 & FDC_ST0_INTERRUPT_CODE_MASK) != 0 || pcn != 0) {
        status = STATUS_UNSUCCESSFUL;
    } else {
        Ctx->CurrentCylinder = 0;
        Ctx->CurrentCylinderValid = TRUE;
        /* Pass 1.16: head settle before the first read on the new track. */
        FdcSmallDelayMs(FDC_HEAD_SETTLE_MS);
    }

Done:
    return status;
}

NTSTATUS
FdcSeek(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _Out_opt_ PDFTFDC_FDC_COMMAND_RESULT Result
    )
{
    NTSTATUS status;
    UCHAR st0 = 0;
    UCHAR pcn = 0;

    if (Result != NULL) {
        RtlZeroMemory(Result, sizeof(*Result));
    }

    {
        ULONG maxPhysicalCylinder;
        maxPhysicalCylinder = Ctx->Geometry.Cylinders;
        if (Ctx->Geometry.Reserved != 0) {
            maxPhysicalCylinder = Ctx->Geometry.Cylinders * 2;
        }

        if (Cylinder >= maxPhysicalCylinder || Head >= Ctx->Geometry.Heads) {
            return STATUS_INVALID_PARAMETER;
        }
    }

    KeClearEvent(&Ctx->IrqEvent);
    status = FdcMotorOn(Ctx);
    if (!NT_SUCCESS(status)) goto Done;

    status = FdcWriteFifo(Ctx, FDC_CMD_SEEK);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)(((Head & 1u) << 2) | (Ctx->Drive & 0x03u)));
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)Cylinder);
    if (!NT_SUCCESS(status)) goto Done;

    status = FdcWaitForIrq(Ctx, 3000);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("Seek IRQ wait failed %!STATUS!, trying SENSE anyway\n", status);
    }

    status = FdcSenseInterrupt(Ctx, &st0, &pcn);
    if (!NT_SUCCESS(status)) goto Done;

    if (Result != NULL) {
        RtlZeroMemory(Result, sizeof(*Result));
        Result->Length = 2;
        Result->Bytes[0] = st0;
        Result->Bytes[1] = pcn;
    }

    if ((st0 & FDC_ST0_INTERRUPT_CODE_MASK) != 0 || pcn != (UCHAR)Cylinder) {
        status = STATUS_UNSUCCESSFUL;
    } else {
        Ctx->CurrentCylinder = Cylinder;
        Ctx->CurrentCylinderValid = TRUE;
        /*
         * Pass 1.16: SEEK END arrives when stepping stops, not when the head
         * has stopped bouncing.  BIOS and every mainstream driver wait ~15 ms
         * here.  The FDC's HLT covers head *load*, not settle.  Skipping this
         * is the classic cause of "first sector after a track change fails,
         * retry succeeds".
         */
        FdcSmallDelayMs(FDC_HEAD_SETTLE_MS);
    }

Done:
    return status;
}

NTSTATUS
FdcReadId(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Head,
    _Out_ PDFTFDC_FDC_COMMAND_RESULT Result
    )
{
    NTSTATUS status;

    if (Head >= Ctx->Geometry.Heads) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Result, sizeof(*Result));
    KeClearEvent(&Ctx->IrqEvent);

    status = FdcMotorOn(Ctx);
    if (!NT_SUCCESS(status)) goto Done;

    status = FdcWriteFifo(Ctx, FDC_CMD_READ_ID);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)(((Head & 1u) << 2) | (Ctx->Drive & 0x03u)));
    if (!NT_SUCCESS(status)) goto Done;

    status = FdcWaitForIrq(Ctx, 3000);
    if (!NT_SUCCESS(status)) {
        DftFdcTrace("ReadId IRQ wait failed %!STATUS!, trying result drain anyway\n", status);
    }

    status = FdcDrainResult(Ctx, Result, 1000);
    if (!NT_SUCCESS(status)) goto Done;

    if (Result->Length < 7) {
        status = STATUS_UNSUCCESSFUL;
    }

Done:
    return status;
}

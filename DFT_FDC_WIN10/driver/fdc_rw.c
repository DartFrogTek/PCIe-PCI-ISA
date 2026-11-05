#include "driver.h"

/*
 * Pass 1.16 rewrite of the PIO sector reader.
 *
 * What changed and why:
 *
 * 1. The data-phase loop now watches MSR bit 5 (NDM, "non-DMA execution
 *    phase").  In non-DMA mode NDM is 1 only while the FDC is streaming data
 *    bytes and drops to 0 the instant the result phase begins.  RQM|DIO|CB
 *    alone cannot separate the two phases, so the old loop would swallow the
 *    7-byte result packet as "data" whenever the FDC aborted mid-sector
 *    (overrun, CRC, missing AM).  That is where the "C H R N" / "H R N" /
 *    "R N" result tails and the shifted-but-512-byte sectors came from.
 *
 * 2. Because of (1) the tail-promotion logic and the "512 bytes captured =>
 *    success" override are gone.  Both were accepting corrupted sectors.
 *
 * 3. The data phase after the first byte runs at DISPATCH_LEVEL.  Non-DMA
 *    reads give the host one byte-time (16 us @500 kbps, 27 us @300 kbps) to
 *    pull each byte or the FDC flags overrun.  A preemptible PASSIVE thread
 *    cannot guarantee that; ~8-14 ms at DISPATCH for one sector is acceptable
 *    for a diagnostic driver.  The wait for the *first* byte (up to a full
 *    rotation) stays at PASSIVE.
 *
 * 4. Without terminal count the 765 always ends a READ DATA abnormally:
 *    ST0 IC=01 (0x40), ST1=0x80 (EN, end of cylinder), ST2=0.  That is the
 *    documented ending, not a quirk, so it is now the *primary* success
 *    predicate for PIO.  Any other ST1/ST2 bit is a real error.
 */

VOID
FdcComputeAdvancedChrn(
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _In_ ULONG Eot,
    _Out_ PUCHAR AdvC,
    _Out_ PUCHAR AdvH,
    _Out_ PUCHAR AdvR
    )
{
    /*
     * uPD765 / 82077 result-phase ID after a *normal* (TC) termination with
     * MT=0: if R < EOT the ID advances to R+1 on the same track; if R == EOT
     * the controller reports C+1, H, R=1.  Since this driver always sends
     * EOT = R, the second form is what a clean DDMA read returns.  This is why
     * DDMA reads with clean status showed "advanced" CHRN bytes.
     */
    if (Sector < Eot) {
        *AdvC = (UCHAR)Cylinder;
        *AdvH = (UCHAR)Head;
        *AdvR = (UCHAR)(Sector + 1);
    } else {
        *AdvC = (UCHAR)(Cylinder + 1);
        *AdvH = (UCHAR)Head;
        *AdvR = 1;
    }
}

BOOLEAN
FdcResultChrnIsPlausible(
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _In_ const DFTFDC_FDC_COMMAND_RESULT* FdcResult
    )
{
    UCHAR advC, advH, advR;

    if (FdcResult->Length < 7) {
        return FALSE;
    }

    if (FdcResult->Bytes[6] != FDC_SECTOR_SIZE_CODE_512) {
        return FALSE;
    }

    /* Exact echo of the requested ID (observed on the EN/no-TC PIO ending). */
    if (FdcResult->Bytes[3] == (UCHAR)Cylinder &&
        FdcResult->Bytes[4] == (UCHAR)Head &&
        FdcResult->Bytes[5] == (UCHAR)Sector) {
        return TRUE;
    }

    /* Datasheet "advanced" ID after a normal termination (DDMA + TC). */
    FdcComputeAdvancedChrn(Cylinder, Head, Sector, Sector, &advC, &advH, &advR);
    if (FdcResult->Bytes[3] == advC &&
        FdcResult->Bytes[4] == advH &&
        FdcResult->Bytes[5] == advR) {
        return TRUE;
    }

    return FALSE;
}

ULONG
FdcClassifyReadResult(
    _In_ const DFTFDC_FDC_COMMAND_RESULT* FdcResult
    )
{
    UCHAR st0, st1, st2;

    if (FdcResult->Length < 7) {
        return FDC_RESULT_CLASS_SHORT;
    }

    st0 = FdcResult->Bytes[0];
    st1 = FdcResult->Bytes[1];
    st2 = FdcResult->Bytes[2];

    if ((st0 & FDC_ST0_INTERRUPT_CODE_MASK) == 0x00 && st1 == 0x00 && st2 == 0x00) {
        return FDC_RESULT_CLASS_NORMAL;
    }

    if ((st0 & FDC_ST0_INTERRUPT_CODE_MASK) == 0x40 && st1 == 0x80 && st2 == 0x00) {
        return FDC_RESULT_CLASS_EOC_ONLY;
    }

    return FDC_RESULT_CLASS_ERROR;
}

/*
 * Data-phase wait.  Returns:
 *   STATUS_SUCCESS         RQM|DIO set and NDM set: a data byte is ready.
 *   STATUS_END_OF_FILE     RQM set and NDM clear: execution phase is over,
 *                          whatever is in the FIFO now is the result packet.
 *   STATUS_IO_TIMEOUT      nothing within TimeoutUs.
 *
 * Runs at either PASSIVE or DISPATCH level (only stalls, no waits).
 */
static
NTSTATUS
FdcWaitDataByte(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG TimeoutUs,
    _Out_ PUCHAR LastMsr
    )
{
    ULONG loops = TimeoutUs / 10u;
    UCHAR msr = 0;

    if (loops == 0) {
        loops = 1;
    }

    while (loops-- != 0) {
        msr = FdcReadMsr(Ctx);
        if ((msr & FDC_MSR_RQM) != 0) {
            if ((msr & FDC_MSR_NDM) == 0) {
                *LastMsr = msr;
                return STATUS_END_OF_FILE;
            }
            if ((msr & FDC_MSR_DIO) != 0) {
                *LastMsr = msr;
                return STATUS_SUCCESS;
            }
        }
        KeStallExecutionProcessor(10);
    }

    *LastMsr = msr;
    return STATUS_IO_TIMEOUT;
}

NTSTATUS
FdcReadSectorPio(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _Out_writes_bytes_(DFTFDC_SECTOR_BYTES) PUCHAR Data,
    _Out_ PDFTFDC_FDC_COMMAND_RESULT FdcResult,
    _Out_opt_ PULONG DataBytesRead,
    _Out_opt_ PUCHAR LastMsr,
    _Out_opt_ PBOOLEAN NdmEarlyEnd,
    _Out_opt_ PBOOLEAN EndOfCylinderAccepted
    )
{
    NTSTATUS status;
    NTSTATUS dataStatus;
    ULONG i;
    ULONG bytesRead;
    UCHAR msr;
    BOOLEAN earlyEnd;
    KIRQL oldIrql;
    ULONG resultClass;

    RtlZeroMemory(Data, DFTFDC_SECTOR_BYTES);
    RtlZeroMemory(FdcResult, sizeof(*FdcResult));
    if (DataBytesRead != NULL) {
        *DataBytesRead = 0;
    }
    if (LastMsr != NULL) {
        *LastMsr = 0;
    }
    if (NdmEarlyEnd != NULL) {
        *NdmEarlyEnd = FALSE;
    }
    if (EndOfCylinderAccepted != NULL) {
        *EndOfCylinderAccepted = FALSE;
    }

    KeClearEvent(&Ctx->IrqEvent);

    /* PIO sector reads require SPECIFY ND=1. */
    status = FdcSpecify(Ctx, TRUE);
    if (!NT_SUCCESS(status)) return status;

    /*
     * Single-track MFM READ DATA (0x46) with EOT = requested sector so the
     * controller stops after exactly one sector.
     */
    status = FdcWriteFifo(Ctx, FDC_CMD_READ_DATA);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, (UCHAR)(((Head & 1u) << 2) | (Ctx->Drive & 0x03u)));
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, (UCHAR)Cylinder);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, (UCHAR)Head);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, (UCHAR)Sector);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, FDC_SECTOR_SIZE_CODE_512);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, (UCHAR)Sector); /* EOT: stop after this sector. */
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, Ctx->Geometry.GapLength);
    if (!NT_SUCCESS(status)) return status;
    status = FdcWriteFifo(Ctx, 0xFF);
    if (!NT_SUCCESS(status)) return status;

    bytesRead = 0;
    earlyEnd = FALSE;
    msr = 0;
    oldIrql = PASSIVE_LEVEL;

    /*
     * First byte: may take up to a full rotation (167 ms @360 RPM) plus head
     * load.  Wait at PASSIVE with a generous timeout.
     */
    dataStatus = FdcWaitDataByte(Ctx, FDC_PIO_FIRST_BYTE_TIMEOUT_US, &msr);
    if (dataStatus == STATUS_SUCCESS) {
        Data[0] = FdcReadPort(Ctx, FDC_REG_FIFO);
        bytesRead = 1;

        /*
         * Remaining bytes: arrive one byte-time apart.  Raise to DISPATCH so a
         * timer tick / DPC cannot stall us into an overrun.  Only stalls are
         * used inside this region, no waits or pageable code.
         */
        KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
        for (i = 1; i < DFTFDC_SECTOR_BYTES; i++) {
            dataStatus = FdcWaitDataByte(Ctx, FDC_PIO_BYTE_TIMEOUT_US, &msr);
            if (dataStatus != STATUS_SUCCESS) {
                break;
            }
            Data[i] = FdcReadPort(Ctx, FDC_REG_FIFO);
            bytesRead++;
        }
        KeLowerIrql(oldIrql);
    }

    if (dataStatus == STATUS_END_OF_FILE) {
        /* FDC left execution phase early: it aborted the sector. */
        earlyEnd = TRUE;
        dataStatus = STATUS_SUCCESS;
    }

    if (DataBytesRead != NULL) {
        *DataBytesRead = bytesRead;
    }
    if (NdmEarlyEnd != NULL) {
        *NdmEarlyEnd = earlyEnd;
    }

    /*
     * Drain the result phase.  With the NDM check above this now contains
     * only real result bytes, never leftover data.
     */
    status = FdcDrainResult(Ctx, FdcResult, 250);

    msr = FdcReadMsr(Ctx);
    if (LastMsr != NULL) {
        *LastMsr = msr;
    }

    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (dataStatus == STATUS_IO_TIMEOUT) {
        return STATUS_IO_TIMEOUT;
    }

    resultClass = FdcClassifyReadResult(FdcResult);

    if (bytesRead != DFTFDC_SECTOR_BYTES) {
        /* Short data is never a success, regardless of what the result says. */
        return STATUS_UNSUCCESSFUL;
    }

    switch (resultClass) {
    case FDC_RESULT_CLASS_EOC_ONLY:
        /* The expected no-TC ending. */
        if (EndOfCylinderAccepted != NULL) {
            *EndOfCylinderAccepted = TRUE;
        }
        break;
    case FDC_RESULT_CLASS_NORMAL:
        /* Rare for a no-TC read, but unambiguously fine. */
        break;
    default:
        return STATUS_UNSUCCESSFUL;
    }

    if (!FdcResultChrnIsPlausible(Cylinder, Head, Sector, FdcResult)) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
FdcReadSector(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Lba,
    _In_ ULONG UseChs,
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _Out_ PDFTFDC_READ_SECTOR_RESULT Result
    )
{
    NTSTATUS status;
    DFTFDC_FDC_COMMAND_RESULT fdcResult;
    ULONG dataBytesRead;
    UCHAR lastMsr;
    ULONG debugFlags;
    ULONG ddmaFlags;
    ULONG physicalCylinder;
    BOOLEAN ndmEarlyEnd;
    BOOLEAN endOfCylinderAccepted;
    BOOLEAN doubleStepSeek;
    ULONG resultClass;

    RtlZeroMemory(Result, sizeof(*Result));
    RtlZeroMemory(&fdcResult, sizeof(fdcResult));
    dataBytesRead = 0;
    lastMsr = 0;
    debugFlags = 0;
    ddmaFlags = 0;
    physicalCylinder = Cylinder;
    ndmEarlyEnd = FALSE;
    endOfCylinderAccepted = FALSE;
    doubleStepSeek = FALSE;

    if (!UseChs) {
        status = FdcLbaToChs(&Ctx->Geometry, Lba, &Cylinder, &Head, &Sector);
        if (!NT_SUCCESS(status)) {
            Result->Status = (ULONG)status;
            return status;
        }
    } else {
        if (Cylinder >= Ctx->Geometry.Cylinders ||
            Head >= Ctx->Geometry.Heads ||
            Sector == 0 ||
            Sector > Ctx->Geometry.SectorsPerTrack) {
            status = STATUS_INVALID_PARAMETER;
            Result->Status = (ULONG)status;
            return status;
        }
        Lba = ((Cylinder * Ctx->Geometry.Heads + Head) * Ctx->Geometry.SectorsPerTrack) + (Sector - 1);
    }

    physicalCylinder = Cylinder;

    Result->GeometryId = Ctx->Geometry.GeometryId;
    Result->Lba = Lba;
    Result->Cylinder = Cylinder;
    Result->Head = Head;
    Result->Sector = Sector;

    /*
     * 360K/DD media written in a 48-TPI drive must be double-stepped when read
     * by a 1.2M/96-TPI FD-55GFR-style drive: logical C1 is physical cylinder 2,
     * logical C2 is physical cylinder 4, etc.  The READ DATA command must still
     * use the logical cylinder from the sector ID field.
     */
    if (Ctx->Geometry.GeometryId == DFTFDC_GEOMETRY_360K && Ctx->Geometry.Reserved != 0) {
        physicalCylinder = Cylinder * 2;
        doubleStepSeek = TRUE;
    }

    if (!Ctx->CurrentCylinderValid || Ctx->CurrentCylinder != physicalCylinder) {
        status = FdcSeek(Ctx, physicalCylinder, Head, NULL);
        if (!NT_SUCCESS(status)) {
            Result->Status = (ULONG)status;
            return status;
        }
    }

    if (Ctx->TransferMode == DFTFDC_TRANSFER_IT8888_DDMA) {
        debugFlags |= DFTFDC_READDBG_DDMA_PATH;
        status = FdcReadSectorDdma(Ctx, Cylinder, Head, Sector, Result->Data, &fdcResult, &ddmaFlags);
        debugFlags |= ddmaFlags;
        if (NT_SUCCESS(status)) {
            dataBytesRead = DFTFDC_SECTOR_BYTES;
        }
        lastMsr = FdcReadMsr(Ctx);
    } else {
        status = FdcReadSectorPio(Ctx,
                                  Cylinder,
                                  Head,
                                  Sector,
                                  Result->Data,
                                  &fdcResult,
                                  &dataBytesRead,
                                  &lastMsr,
                                  &ndmEarlyEnd,
                                  &endOfCylinderAccepted);
    }

    resultClass = FdcClassifyReadResult(&fdcResult);

    if (doubleStepSeek) {
        debugFlags |= DFTFDC_READDBG_DOUBLE_STEP_SEEK;
    }
    if (dataBytesRead != DFTFDC_SECTOR_BYTES) {
        debugFlags |= DFTFDC_READDBG_SHORT_DATA;
    }
    if (ndmEarlyEnd) {
        debugFlags |= DFTFDC_READDBG_NDM_EARLY_END;
    }
    if (endOfCylinderAccepted) {
        debugFlags |= DFTFDC_READDBG_EOC_ACCEPTED;
    }
    if (fdcResult.Length < 7) {
        debugFlags |= DFTFDC_READDBG_RESULT_SHORT;
    }
    if (resultClass == FDC_RESULT_CLASS_ERROR) {
        debugFlags |= DFTFDC_READDBG_BAD_FDC_STATUS;
    }
    if (fdcResult.Length >= 7 &&
        resultClass != FDC_RESULT_CLASS_ERROR &&
        !FdcResultChrnIsPlausible(Cylinder, Head, Sector, &fdcResult)) {
        debugFlags |= DFTFDC_READDBG_CHRN_MISMATCH;
    }
    if (status == STATUS_IO_TIMEOUT) {
        debugFlags |= DFTFDC_READDBG_PIO_TIMEOUT;
    }

    /*
     * Pass 1.16: no more "512 bytes => success" override.  Status is what the
     * read routine decided; the diagnostic tool can still inspect the payload
     * of a failed read via DataBytesRead/Data if it wants to.
     */

    Result->Status = (ULONG)status;
    Result->DataBytesRead = dataBytesRead;
    Result->LastMsr = lastMsr;
    Result->DebugFlags = debugFlags;
    Result->ResultLength = fdcResult.Length;
    RtlCopyMemory(Result->Result, fdcResult.Bytes, min(fdcResult.Length, DFTFDC_MAX_FDC_RESULT_BYTES));

    return status;
}

#include "driver.h"

static
BOOLEAN
FdcPromoteShortSuccessfulReadResult(
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _Inout_ PDFTFDC_FDC_COMMAND_RESULT FdcResult
    )
{
    ULONG off;
    UCHAR c;
    UCHAR h;
    UCHAR r;
    UCHAR n;

    /*
     * Some pass-1 PIO runs collect a perfect 512-byte sector, then only see the
     * trailing C/H/R/N bytes of the READ DATA result.  The missing ST0/ST1/ST2
     * bytes are a result-phase bookkeeping issue, not a data-transfer failure.
     * If the trailing CHRN exactly matches the sector we requested, synthesize a
     * clean 7-byte FDC result so the diagnostic tool writes the sector normally.
     */
    if (FdcResult->Length >= 7) {
        return FALSE;
    }

    /*
     * Depending on where the pass-1 PIO result-drain starts, we have observed:
     *   C H R N
     *   H R N
     *   R N
     * Treat all as a diagnostic success if the visible tail matches.
     */
    if (FdcResult->Length >= 4) {
        off = FdcResult->Length - 4;
        c = FdcResult->Bytes[off + 0];
        h = FdcResult->Bytes[off + 1];
        r = FdcResult->Bytes[off + 2];
        n = FdcResult->Bytes[off + 3];
        if (c != (UCHAR)Cylinder || h != (UCHAR)Head ||
            r != (UCHAR)Sector || n != FDC_SECTOR_SIZE_CODE_512) {
            return FALSE;
        }
    } else if (FdcResult->Length == 3) {
        c = (UCHAR)Cylinder;
        h = FdcResult->Bytes[0];
        r = FdcResult->Bytes[1];
        n = FdcResult->Bytes[2];
        if (h != (UCHAR)Head || r != (UCHAR)Sector || n != FDC_SECTOR_SIZE_CODE_512) {
            return FALSE;
        }
    } else if (FdcResult->Length == 2) {
        c = (UCHAR)Cylinder;
        h = (UCHAR)Head;
        r = FdcResult->Bytes[0];
        n = FdcResult->Bytes[1];
        if (r != (UCHAR)Sector || n != FDC_SECTOR_SIZE_CODE_512) {
            return FALSE;
        }
    } else {
        return FALSE;
    }

    FdcResult->Length = 7;
    FdcResult->Bytes[0] = 0x00;
    FdcResult->Bytes[1] = 0x00;
    FdcResult->Bytes[2] = 0x00;
    FdcResult->Bytes[3] = c;
    FdcResult->Bytes[4] = h;
    FdcResult->Bytes[5] = r;
    FdcResult->Bytes[6] = n;
    return TRUE;
}



static
BOOLEAN
FdcAcceptEndOfCylinderSuccessfulReadResult(
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _In_ PDFTFDC_FDC_COMMAND_RESULT FdcResult
    )
{
    /*
     * In pass-1 PIO/non-DMA reads we can receive all 512 sector bytes, then the
     * 765-compatible controller reports ST0=40/ST1=80/ST2=00 with a matching
     * C/H/R/N tail.  ST1 bit 7 is End-of-Cylinder/End-of-Track.  For this
     * diagnostic one-sector PIO reader, matching 512 bytes + matching C/H/R/N is
     * strong evidence that the sector payload was captured correctly even though
     * the controller did not see a normal DMA terminal-count style completion.
     */
    if (FdcResult->Length < 7) {
        return FALSE;
    }

    /* ST0 is 0x40 on head 0 and 0x44 when the head bit is set. */
    if ((FdcResult->Bytes[0] & (UCHAR)~0x04) != 0x40 ||
        FdcResult->Bytes[1] != 0x80 ||
        FdcResult->Bytes[2] != 0x00) {
        return FALSE;
    }

    if (FdcResult->Bytes[3] != (UCHAR)Cylinder ||
        FdcResult->Bytes[4] != (UCHAR)Head ||
        FdcResult->Bytes[5] != (UCHAR)Sector ||
        FdcResult->Bytes[6] != FDC_SECTOR_SIZE_CODE_512) {
        return FALSE;
    }

    return TRUE;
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
    _Out_opt_ PBOOLEAN ResultTailPromoted,
    _Out_opt_ PBOOLEAN EndOfCylinderAccepted
    )
{
    NTSTATUS status;
    NTSTATUS firstDataError;
    ULONG i;
    ULONG bytesRead;
    UCHAR msr;

    RtlZeroMemory(Data, DFTFDC_SECTOR_BYTES);
    RtlZeroMemory(FdcResult, sizeof(*FdcResult));
    if (DataBytesRead != NULL) {
        *DataBytesRead = 0;
    }
    if (LastMsr != NULL) {
        *LastMsr = 0;
    }
    if (ResultTailPromoted != NULL) {
        *ResultTailPromoted = FALSE;
    }
    if (EndOfCylinderAccepted != NULL) {
        *EndOfCylinderAccepted = FALSE;
    }

    KeClearEvent(&Ctx->IrqEvent);

    /* PIO sector reads require SPECIFY ND=1. */
    status = FdcSpecify(Ctx, TRUE);
    if (!NT_SUCCESS(status)) return status;

    /*
     * Pass 1.7 fix:
     * Do not use MT read and do not set EOT to the whole track for a one-sector
     * diagnostic read.  The old code sent 0xC6 and EOT=sectors-per-track, so the
     * FDC legitimately continued streaming later sectors while the driver only
     * consumed 512 bytes.  That made the following bytes look like a truncated
     * result phase.  Use single-track MFM READ DATA (0x46) and EOT=current sector.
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

    firstDataError = STATUS_SUCCESS;
    bytesRead = 0;

    for (i = 0; i < DFTFDC_SECTOR_BYTES; i++) {
        status = FdcReadFifo(Ctx, &Data[i]);
        if (!NT_SUCCESS(status)) {
            firstDataError = status;
            break;
        }
        bytesRead++;
    }

    msr = FdcReadMsr(Ctx);
    if (DataBytesRead != NULL) {
        *DataBytesRead = bytesRead;
    }
    if (LastMsr != NULL) {
        *LastMsr = msr;
    }

    /*
     * Pass 1.11 speed fix: in non-DMA PIO mode the 512 data bytes have already
     * been pulled from the FIFO here.  Waiting up to 5 seconds for an IRQ after
     * every sector made full-disk dumps painfully slow when IRQ delivery was
     * absent or inconsistent.  Drain the result phase directly instead.
     */
    status = FdcDrainResult(Ctx, FdcResult, 250);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (!NT_SUCCESS(firstDataError)) {
        return firstDataError;
    }

    if (bytesRead != DFTFDC_SECTOR_BYTES) {
        return STATUS_UNSUCCESSFUL;
    }

    if (FdcPromoteShortSuccessfulReadResult(Cylinder, Head, Sector, FdcResult)) {
        if (ResultTailPromoted != NULL) {
            *ResultTailPromoted = TRUE;
        }
    }

    if (FdcResult->Length < 7) {
        return STATUS_UNSUCCESSFUL;
    }

    if ((FdcResult->Bytes[0] & FDC_ST0_INTERRUPT_CODE_MASK) != 0 ||
        FdcResult->Bytes[1] != 0 ||
        FdcResult->Bytes[2] != 0) {
        if (FdcAcceptEndOfCylinderSuccessfulReadResult(Cylinder, Head, Sector, FdcResult)) {
            if (EndOfCylinderAccepted != NULL) {
                *EndOfCylinderAccepted = TRUE;
            }
            return STATUS_SUCCESS;
        }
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
    ULONG physicalCylinder;
    BOOLEAN resultTailPromoted;
    BOOLEAN endOfCylinderAccepted;
    BOOLEAN doubleStepSeek;
    BOOLEAN fullDataAccepted;

    RtlZeroMemory(Result, sizeof(*Result));
    RtlZeroMemory(&fdcResult, sizeof(fdcResult));
    dataBytesRead = 0;
    lastMsr = 0;
    debugFlags = 0;
    physicalCylinder = Cylinder;
    resultTailPromoted = FALSE;
    endOfCylinderAccepted = FALSE;
    doubleStepSeek = FALSE;
    fullDataAccepted = FALSE;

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
        status = FdcReadSectorDdma(Ctx, Cylinder, Head, Sector, Result->Data, &fdcResult);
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
                                  &resultTailPromoted,
                                  &endOfCylinderAccepted);
    }

    if (doubleStepSeek) {
        debugFlags |= DFTFDC_READDBG_DOUBLE_STEP_SEEK;
    }

    if (fdcResult.Length >= 7 &&
        fdcResult.Bytes[0] == 0 &&
        fdcResult.Bytes[1] == 0 &&
        fdcResult.Bytes[2] == 0 &&
        (fdcResult.Bytes[3] != (UCHAR)Cylinder ||
         fdcResult.Bytes[4] != (UCHAR)Head ||
         fdcResult.Bytes[5] != (UCHAR)Sector ||
         fdcResult.Bytes[6] != FDC_SECTOR_SIZE_CODE_512)) {
        debugFlags |= DFTFDC_READDBG_CHRN_MISMATCH;
    }

    /*
     * Pass-1.10 diagnostic policy: if a full 512-byte sector was captured,
     * preserve it as a successful read even when the 765 result phase is short
     * or reports a terminal-count/EOC warning.  Tiny 7-byte transfers are still
     * failures and will remain .partial result packets.
     */
    if (!NT_SUCCESS(status) && dataBytesRead == DFTFDC_SECTOR_BYTES) {
        status = STATUS_SUCCESS;
        fullDataAccepted = TRUE;
    }

    if (dataBytesRead != DFTFDC_SECTOR_BYTES) {
        debugFlags |= DFTFDC_READDBG_SHORT_DATA;
    }
    if (resultTailPromoted) {
        debugFlags |= DFTFDC_READDBG_TAIL_ACCEPTED;
    }
    if (endOfCylinderAccepted) {
        debugFlags |= DFTFDC_READDBG_EOC_ACCEPTED;
    }
    if (fullDataAccepted) {
        debugFlags |= DFTFDC_READDBG_FULL_DATA_ACCEPTED;
    }
    if (fdcResult.Length < 7) {
        debugFlags |= DFTFDC_READDBG_RESULT_SHORT;
    }
    if (!endOfCylinderAccepted &&
        fdcResult.Length >= 7 &&
        (((fdcResult.Bytes[0] & FDC_ST0_INTERRUPT_CODE_MASK) != 0) ||
         fdcResult.Bytes[1] != 0 ||
         fdcResult.Bytes[2] != 0)) {
        debugFlags |= DFTFDC_READDBG_BAD_FDC_STATUS;
    }
    if (dataBytesRead == DFTFDC_SECTOR_BYTES &&
        fdcResult.Length >= 7 &&
        fdcResult.Bytes[0] == 0 &&
        fdcResult.Bytes[1] == 0 &&
        fdcResult.Bytes[2] == 0 &&
        fdcResult.Bytes[3] == (UCHAR)Cylinder &&
        fdcResult.Bytes[4] == (UCHAR)Head &&
        fdcResult.Bytes[5] == (UCHAR)Sector &&
        fdcResult.Bytes[6] == FDC_SECTOR_SIZE_CODE_512) {
        /* May be a normal full result or a promoted short-tail result. */
    }
    if (status == STATUS_IO_TIMEOUT) {
        debugFlags |= DFTFDC_READDBG_PIO_TIMEOUT;
    }

    Result->Status = (ULONG)status;
    Result->DataBytesRead = dataBytesRead;
    Result->LastMsr = lastMsr;
    Result->DebugFlags = debugFlags;
    Result->ResultLength = fdcResult.Length;
    RtlCopyMemory(Result->Result, fdcResult.Bytes, min(fdcResult.Length, DFTFDC_MAX_FDC_RESULT_BYTES));

    return status;
}

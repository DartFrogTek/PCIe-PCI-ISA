#include "driver.h"

static
BOOLEAN
FdcDdmaResultChrnMatches(
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _In_ PDFTFDC_FDC_COMMAND_RESULT FdcResult
    )
{
    if (FdcResult->Length < 7) {
        return FALSE;
    }

    return (FdcResult->Bytes[3] == (UCHAR)Cylinder &&
            FdcResult->Bytes[4] == (UCHAR)Head &&
            FdcResult->Bytes[5] == (UCHAR)Sector &&
            FdcResult->Bytes[6] == FDC_SECTOR_SIZE_CODE_512) ? TRUE : FALSE;
}

NTSTATUS
FdcReadSectorDdma(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _Out_writes_bytes_(DFTFDC_SECTOR_BYTES) PUCHAR Data,
    _Out_ PDFTFDC_FDC_COMMAND_RESULT FdcResult
    )
{
    NTSTATUS status;
    BOOLEAN resultStatusClean;

    if (!Ctx->DmaBufferValid || Ctx->DmaBufferSize < DFTFDC_SECTOR_BYTES) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Data, DFTFDC_SECTOR_BYTES);
    RtlZeroMemory(Ctx->DmaBuffer, DFTFDC_SECTOR_BYTES);
    RtlZeroMemory(FdcResult, sizeof(*FdcResult));
    KeClearEvent(&Ctx->IrqEvent);

    /*
     * Pass 1.15 DDMA safety: every sector is programmed as a fully fresh ISA
     * DMA channel-2 transfer.  Do not trust state left by a prior command,
     * especially after an FDC error result.  Clear IT8888 DDMA, drain any stale
     * result bytes, then send SPECIFY with ND=0 for real DMA operation.
     */
    It8888ClearDmaChannel2(Ctx);
    FdcFlushResultPhase(Ctx, 25);

    status = FdcSpecify(Ctx, FALSE);
    if (!NT_SUCCESS(status)) return status;

    status = It8888ProgramDmaChannel2(Ctx, TRUE, Ctx->DmaPhysical, DFTFDC_SECTOR_BYTES);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = FdcWriteFifo(Ctx, FDC_CMD_READ_DATA);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)(((Head & 1u) << 2) | (Ctx->Drive & 0x03u)));
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)Cylinder);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)Head);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)Sector);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, FDC_SECTOR_SIZE_CODE_512);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, (UCHAR)Sector); /* EOT: one sector only. */
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, Ctx->Geometry.GapLength);
    if (!NT_SUCCESS(status)) goto Done;
    status = FdcWriteFifo(Ctx, 0xFF);
    if (!NT_SUCCESS(status)) goto Done;

    /*
     * Do not depend on IRQ routing for bring-up.  The result phase should appear
     * when the FDC completes the READ DATA command.  The IT8888 DDMA engine moves
     * the data bytes; this drains only the 765-compatible 7-byte result packet.
     */
    status = FdcDrainResult(Ctx, FdcResult, 3000);
    if (!NT_SUCCESS(status)) goto Done;

    if (FdcResult->Length < 7) {
        status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    resultStatusClean = (((FdcResult->Bytes[0] & FDC_ST0_INTERRUPT_CODE_MASK) == 0) &&
                         FdcResult->Bytes[1] == 0 &&
                         FdcResult->Bytes[2] == 0) ? TRUE : FALSE;

    if (!resultStatusClean) {
        status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    /*
     * A few pass-1.14 DDMA successes returned payloads that were repeatable and
     * correct-looking while the final CHRN bytes looked advanced/stale.  For now
     * do not fail a clean-status DDMA transfer solely on CHRN mismatch; the
     * higher layer marks it with DFTFDC_READDBG_CHRN_MISMATCH so the tool can log
     * it.  Once TC/result handling is fully characterized, this can be tightened.
     */
    if (!FdcDdmaResultChrnMatches(Cylinder, Head, Sector, FdcResult)) {
        DftFdcTrace("DDMA CHRN mismatch requested=%lu/%lu/%lu result=%02x/%02x/%02x/%02x\n",
                    Cylinder,
                    Head,
                    Sector,
                    FdcResult->Bytes[3],
                    FdcResult->Bytes[4],
                    FdcResult->Bytes[5],
                    FdcResult->Bytes[6]);
    }

    RtlCopyMemory(Data, Ctx->DmaBuffer, DFTFDC_SECTOR_BYTES);

Done:
    It8888ClearDmaChannel2(Ctx);
    if (!NT_SUCCESS(status)) {
        FdcFlushResultPhase(Ctx, 25);
    }
    return status;
}

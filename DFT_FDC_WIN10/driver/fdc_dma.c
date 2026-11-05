#include "driver.h"

/*
 * Pass 1.16 DDMA sector reader.
 *
 * Changes from 1.15:
 *   - After the FDC result phase the IT8888 DDMA channel-2 status/count are
 *     read back.  If the engine did not reach terminal count the sector is
 *     rejected (DFTFDC_READDBG_DDMA_COUNT_RESIDUAL / DDMA_NO_TC) instead of
 *     silently returning whatever happened to be in the bounce buffer.
 *   - "CHRN mismatch" is no longer evaluated as request == result.  Under DMA
 *     the 765 terminates normally on TC and reports the *next* sector ID
 *     (C+1/H/1 when R == EOT, which is always the case here).  The check now
 *     accepts the exact echo or the datasheet-advanced form, and only flags
 *     anything else.  Because the status is clean and TC was verified, a
 *     genuinely wrong CHRN is now a hard failure.
 *   - Cfg_44h read-back mismatch is surfaced as DDMA_CFG_MISMATCH.
 */

NTSTATUS
FdcReadSectorDdma(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ ULONG Cylinder,
    _In_ ULONG Head,
    _In_ ULONG Sector,
    _Out_writes_bytes_(DFTFDC_SECTOR_BYTES) PUCHAR Data,
    _Out_ PDFTFDC_FDC_COMMAND_RESULT FdcResult,
    _Out_ PULONG DebugFlags
    )
{
    NTSTATUS status;
    ULONG resultClass;
    BOOLEAN cfgMismatch;
    UCHAR ddmaStatus;
    USHORT ddmaCount;
    BOOLEAN tcReached;

    *DebugFlags = 0;

    if (!Ctx->DmaBufferValid || Ctx->DmaBufferSize < DFTFDC_SECTOR_BYTES) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Data, DFTFDC_SECTOR_BYTES);
    RtlZeroMemory(Ctx->DmaBuffer, DFTFDC_SECTOR_BYTES);
    RtlZeroMemory(FdcResult, sizeof(*FdcResult));
    KeClearEvent(&Ctx->IrqEvent);

    /*
     * Every sector is programmed as a fully fresh ISA DMA channel-2 transfer.
     * Do not trust state left by a prior command, especially after an FDC
     * error result.  Clear IT8888 DDMA, drain any stale result bytes, then
     * send SPECIFY with ND=0 for real DMA operation.
     */
    It8888ClearDmaChannel2(Ctx);
    FdcFlushResultPhase(Ctx, 25);

    status = FdcSpecify(Ctx, FALSE);
    if (!NT_SUCCESS(status)) return status;

    cfgMismatch = FALSE;
    status = It8888ProgramDmaChannel2(Ctx, TRUE, Ctx->DmaPhysical, DFTFDC_SECTOR_BYTES, &cfgMismatch);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (cfgMismatch) {
        *DebugFlags |= DFTFDC_READDBG_DDMA_CFG_MISMATCH;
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
     * Do not depend on IRQ routing for bring-up.  The result phase appears
     * when the FDC completes the READ DATA command.  The IT8888 DDMA engine
     * moves the data bytes; this drains only the 765-compatible 7-byte result.
     *
     * PCI ordering note: the MSR reads inside FdcDrainResult go through the
     * same PCIe->PCI->IT8888 path as the engine's posted memory writes, so by
     * the time the result bytes are in hand the data has landed in memory.
     */
    status = FdcDrainResult(Ctx, FdcResult, 3000);
    if (!NT_SUCCESS(status)) goto Done;

    /* Verify the DMA engine's view of the transfer before trusting the buffer. */
    It8888ReadDmaChannel2Completion(&ddmaStatus, &ddmaCount, &tcReached);
    if ((ddmaStatus & 0x04u) == 0) {
        *DebugFlags |= DFTFDC_READDBG_DDMA_NO_TC;
    }
    if (ddmaCount != 0xFFFFu) {
        *DebugFlags |= DFTFDC_READDBG_DDMA_COUNT_RESIDUAL;
    }
    DftFdcTrace("DDMA ch2 completion: status=%02x count=%04x tc=%u\n",
                ddmaStatus, ddmaCount, tcReached ? 1u : 0u);

    resultClass = FdcClassifyReadResult(FdcResult);
    if (resultClass == FDC_RESULT_CLASS_SHORT) {
        status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    /*
     * Under DMA with TC asserted the expected ending is a clean normal
     * termination.  An EOC-only ending here means TC never arrived at the FDC
     * (the IT8888 did not assert TC on ISA, or DREQ/DACK never happened and
     * the FDC starved/overran) - treat it as a failure and let the DDMA flags
     * explain which.
     */
    if (resultClass != FDC_RESULT_CLASS_NORMAL) {
        status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    if (!tcReached) {
        status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    if (!FdcResultChrnIsPlausible(Cylinder, Head, Sector, FdcResult)) {
        DftFdcTrace("DDMA CHRN implausible requested=%lu/%lu/%lu result=%02x/%02x/%02x/%02x\n",
                    Cylinder,
                    Head,
                    Sector,
                    FdcResult->Bytes[3],
                    FdcResult->Bytes[4],
                    FdcResult->Bytes[5],
                    FdcResult->Bytes[6]);
        status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    RtlCopyMemory(Data, Ctx->DmaBuffer, DFTFDC_SECTOR_BYTES);

Done:
    It8888ClearDmaChannel2(Ctx);
    if (!NT_SUCCESS(status)) {
        FdcFlushResultPhase(Ctx, 25);
    }
    return status;
}

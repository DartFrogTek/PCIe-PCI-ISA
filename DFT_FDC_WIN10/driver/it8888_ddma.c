#include "driver.h"

/*
 * Experimental IT8888 DDMA channel-2 programming for a classic ISA FDC.
 *
 * The IT8888 DDMA channel registers are exposed as a 16-byte I/O window per
 * channel.  Cfg_44h bits <15:4> assign the Channel 2 DDMA register base
 * address A[15:4], bit <3> enables non-legacy A[31:24] extended addressing,
 * and bit <0> enables the channel.  The 16-byte register block behaves like a
 * normalized 8237 channel programming interface:
 *   +0/+1  transfer base address low/mid
 *   +2/+3  page/high-page
 *   +4/+5  base count
 *   +8     command/status
 *   +B     mode
 *   +D     master clear
 *   +F     single-channel mask, converted internally to the real channel
 *
 * Keep the base inside the already-opened 0x8000-0x8fff upstream PCI I/O
 * window so the diagnostic path avoids low legacy host I/O conflicts.
 *
 * Pass 1.16 additions:
 *   - Cfg_44h is read back after the write; a mismatch is reported to the
 *     caller so a silently-ignored config write is visible.
 *   - It8888ReadDmaChannel2Completion() reads the 8237-style status byte and
 *     the current count so the caller can verify that the engine actually
 *     moved all bytes (count wraps to 0xFFFF, TC bit set) before trusting the
 *     bounce buffer.
 *
 * Two things still worth confirming against the IT8888 datasheet:
 *   (a) +0xF semantics.  If it is an 8237 single-mask byte (bit2=set/clear)
 *       then 0x04/0x00 is right.  If it is a DDMA multi-channel mask with
 *       bit n = channel n, 0x04/0x00 also happens to be right for channel 2.
 *       If it is "bit 0 = this channel", 0x04 is a no-op and the channel is
 *       never masked while being programmed (harmless for single-sector use,
 *       but fix it).
 *   (b) Whether Cfg_44h bit 3 really makes +3 carry A[31:24].  The bounce
 *       buffer is now allocated below 16 MB first (device.c) so this bit is
 *       normally not needed at all.
 */
#define IT8888_CFG_DDMA_CH2_CH3       0x44u
#define IT8888_DDMA_CH2_IOBASE        0x88A0u
#define IT8888_DDMA_CH2_CFG_ENABLE    0x0001u
#define IT8888_DDMA_CH2_CFG_EXTADDR   0x0008u
#define IT8888_DDMA_CH2_CFG_BASEMASK  0xFFF0u

#define DDMA_REG_ADDR_LO              0x0u
#define DDMA_REG_ADDR_HI              0x1u
#define DDMA_REG_PAGE_LO              0x2u
#define DDMA_REG_PAGE_HI              0x3u
#define DDMA_REG_COUNT_LO             0x4u
#define DDMA_REG_COUNT_HI             0x5u
#define DDMA_REG_COMMAND              0x8u   /* write: command, read: status */
#define DDMA_REG_REQUEST              0x9u
#define DDMA_REG_MODE                 0xBu
#define DDMA_REG_MASTER_CLEAR         0xDu
#define DDMA_REG_MASK                 0xFu

#define DMA8237_MODE_SINGLE           0x40u
#define DMA8237_MODE_ADDR_INC         0x00u
#define DMA8237_MODE_NO_AUTOINIT      0x00u
#define DMA8237_MODE_WRITE_TO_MEM     0x04u /* ISA device -> memory */
#define DMA8237_MODE_READ_FROM_MEM    0x08u /* memory -> ISA device */
#define DMA8237_CHANNEL_2             0x02u

/* 8237 status register: bits 3:0 = TC reached for ch 3:0, bits 7:4 = request pending. */
#define DMA8237_STATUS_TC_CH2         0x04u

static
VOID
DdmaWrite8(
    _In_ USHORT Offset,
    _In_ UCHAR Value
    )
{
    FdcWriteAbsolutePort((USHORT)(IT8888_DDMA_CH2_IOBASE + Offset), Value);
}

static
UCHAR
DdmaRead8(
    _In_ USHORT Offset
    )
{
    return FdcReadAbsolutePort((USHORT)(IT8888_DDMA_CH2_IOBASE + Offset));
}

NTSTATUS
It8888ProgramDmaChannel2(
    _In_ PDEVICE_CONTEXT Ctx,
    _In_ BOOLEAN DeviceToMemory,
    _In_ PHYSICAL_ADDRESS BufferPhysical,
    _In_ ULONG Length,
    _Out_opt_ PBOOLEAN CfgMismatch
    )
{
    NTSTATUS status;
    USHORT cfg;
    USHORT cfgReadback;
    ULONG addr;
    ULONG count;
    UCHAR mode;

    if (CfgMismatch != NULL) {
        *CfgMismatch = FALSE;
    }

    if (Length == 0 || Length > 0x10000ul) {
        return STATUS_INVALID_PARAMETER;
    }

    if ((BufferPhysical.QuadPart + Length - 1) > 0xFFFFFFFFull) {
        /* IT8888 DDMA slave register block only exposes A[31:0]. */
        return STATUS_INVALID_PARAMETER;
    }

    addr = (ULONG)BufferPhysical.QuadPart;
    count = Length - 1;

    /*
     * Assign and enable the IT8888 channel-2 DDMA register window.  Enable the
     * extended A[31:24] byte whenever the bounce buffer is not below 16MB.
     */
    cfg = (USHORT)((IT8888_DDMA_CH2_IOBASE & IT8888_DDMA_CH2_CFG_BASEMASK) |
                   IT8888_DDMA_CH2_CFG_ENABLE);
    if (addr >= 0x01000000ul) {
        cfg = (USHORT)(cfg | IT8888_DDMA_CH2_CFG_EXTADDR);
    }

    status = It8888WritePciConfig(Ctx, IT8888_CFG_DDMA_CH2_CH3, &cfg, sizeof(cfg));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    cfgReadback = 0;
    status = It8888ReadPciConfig(Ctx, IT8888_CFG_DDMA_CH2_CH3, &cfgReadback, sizeof(cfgReadback));
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (cfgReadback != cfg) {
        DftFdcTrace("DDMA ch2 cfg 44h readback mismatch: wrote %04x read %04x\n", cfg, cfgReadback);
        if (CfgMismatch != NULL) {
            *CfgMismatch = TRUE;
        }
    }

    /* Conservative reset/mask before programming the 8237-compatible fields. */
    DdmaWrite8(DDMA_REG_MASK, 0x04);          /* mask this channel */
    DdmaWrite8(DDMA_REG_MASTER_CLEAR, 0x00);  /* clear 8237 state/flip-flop */
    DdmaWrite8(DDMA_REG_COMMAND, 0x00);       /* normal 8237 command */

    DdmaWrite8(DDMA_REG_ADDR_LO,  (UCHAR)(addr & 0xFFu));
    DdmaWrite8(DDMA_REG_ADDR_HI,  (UCHAR)((addr >> 8) & 0xFFu));
    DdmaWrite8(DDMA_REG_PAGE_LO,  (UCHAR)((addr >> 16) & 0xFFu));
    DdmaWrite8(DDMA_REG_PAGE_HI,  (UCHAR)((addr >> 24) & 0xFFu));

    DdmaWrite8(DDMA_REG_COUNT_LO, (UCHAR)(count & 0xFFu));
    DdmaWrite8(DDMA_REG_COUNT_HI, (UCHAR)((count >> 8) & 0xFFu));

    mode = (UCHAR)(DMA8237_MODE_SINGLE |
                   DMA8237_MODE_ADDR_INC |
                   DMA8237_MODE_NO_AUTOINIT |
                   DMA8237_CHANNEL_2 |
                   (DeviceToMemory ? DMA8237_MODE_WRITE_TO_MEM : DMA8237_MODE_READ_FROM_MEM));
    DdmaWrite8(DDMA_REG_MODE, mode);

    /* Unmask after all address/count/mode fields are in place. */
    DdmaWrite8(DDMA_REG_MASK, 0x00);

    DftFdcTrace("DDMA ch2 program base=%04x pa=%08lx len=%lu mode=%02x cfg=%04x/%04x stat=%02x\n",
                IT8888_DDMA_CH2_IOBASE,
                addr,
                Length,
                mode,
                cfg,
                cfgReadback,
                DdmaRead8(DDMA_REG_COMMAND));

    return STATUS_SUCCESS;
}

VOID
It8888ReadDmaChannel2Completion(
    _Out_ PUCHAR Status,
    _Out_ PUSHORT CurrentCount,
    _Out_ PBOOLEAN TerminalCountReached
    )
{
    UCHAR lo;
    UCHAR hi;
    UCHAR st;

    /*
     * Read status first: on an 8237 the TC bits are cleared on read, so do
     * this exactly once per transfer.  Then read the current count.  The
     * internal byte flip-flop was cleared by MASTER CLEAR during programming
     * and has been toggled an even number of times since, so lo then hi is
     * the right order; if the IT8888 does not implement a flip-flop for the
     * DDMA window the two reads are simply +4 then +5.
     */
    st = DdmaRead8(DDMA_REG_COMMAND);
    lo = DdmaRead8(DDMA_REG_COUNT_LO);
    hi = DdmaRead8(DDMA_REG_COUNT_HI);

    *Status = st;
    *CurrentCount = (USHORT)(((USHORT)hi << 8) | lo);

    /*
     * A completed 8237 transfer leaves the current count at 0xFFFF (it
     * decrements past zero).  Accept either the TC status bit or the wrapped
     * count as proof of completion; report both to the caller for logging.
     */
    *TerminalCountReached = ((st & DMA8237_STATUS_TC_CH2) != 0 || *CurrentCount == 0xFFFFu) ? TRUE : FALSE;
}

VOID
It8888ClearDmaChannel2(
    _In_ PDEVICE_CONTEXT Ctx
    )
{
    USHORT cfg;

    DdmaWrite8(DDMA_REG_MASK, 0x04);
    DdmaWrite8(DDMA_REG_MASTER_CLEAR, 0x00);

    cfg = 0;
    (VOID)It8888WritePciConfig(Ctx, IT8888_CFG_DDMA_CH2_CH3, &cfg, sizeof(cfg));
}

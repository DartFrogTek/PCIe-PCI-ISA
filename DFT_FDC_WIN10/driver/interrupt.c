#include "driver.h"

NTSTATUS
DftFdcCreateInterrupt(
    _In_ WDFDEVICE Device
    )
{
    NTSTATUS status;
    WDF_INTERRUPT_CONFIG config;
    PDEVICE_CONTEXT ctx = DftFdcGetContext(Device);

    WDF_INTERRUPT_CONFIG_INIT(&config, DftFdcEvtInterruptIsr, DftFdcEvtInterruptDpc);
    /*
     * Do not set config.PassiveHandling here. That field is not present in
     * older KMDF headers such as 1.9, and this pass-1 driver uses the normal
     * DIRQL ISR + DPC model anyway. Keeping this struct usage to the common
     * WDF_INTERRUPT_CONFIG_INIT fields lets the same source build on the test
     * PC even when the WDK selects KMDF 1.9.
     */

    status = WdfInterruptCreate(Device,
                                &config,
                                WDF_NO_OBJECT_ATTRIBUTES,
                                &ctx->Interrupt);
    if (NT_SUCCESS(status)) {
        ctx->InterruptCreated = TRUE;
        DftFdcTrace("Interrupt object created\n");
    }

    return status;
}

BOOLEAN
DftFdcEvtInterruptIsr(
    _In_ WDFINTERRUPT Interrupt,
    _In_ ULONG MessageID
    )
{
    WDFDEVICE device = WdfInterruptGetDevice(Interrupt);
    PDEVICE_CONTEXT ctx = DftFdcGetContext(device);

    UNREFERENCED_PARAMETER(MessageID);

    /*
     * Pass 1.16 fix: this ISR runs at DIRQL.  KeSetEvent requires
     * IRQL <= DISPATCH_LEVEL, so the event is now signalled from the DPC.
     * The ISR only counts and queues the DPC.
     *
     * Known limitation (unchanged from pass 1): the ISR claims the interrupt
     * unconditionally and does not acknowledge the FDC.  On a level-triggered,
     * shared PCI INTx line that would storm as long as the 765 holds IRQ
     * asserted (until SENSE INTERRUPT / result read).  That is acceptable only
     * while the IT8888 does not actually route IRQ6 onto INTA#.  Before relying
     * on the IRQ path, make the ISR deassert the source (e.g. clear DOR bit 3
     * and let the command thread re-enable it) or confirm via MSR that this
     * device interrupted before returning TRUE.
     */
    InterlockedIncrement(&ctx->IrqCount);
    WdfInterruptQueueDpcForIsr(Interrupt);

    return TRUE;
}

VOID
DftFdcEvtInterruptDpc(
    _In_ WDFINTERRUPT Interrupt,
    _In_ WDFOBJECT AssociatedObject
    )
{
    WDFDEVICE device = WdfInterruptGetDevice(Interrupt);
    PDEVICE_CONTEXT ctx = DftFdcGetContext(device);

    UNREFERENCED_PARAMETER(AssociatedObject);

    /* DISPATCH_LEVEL: legal place for KeSetEvent. */
    KeSetEvent(&ctx->IrqEvent, IO_NO_INCREMENT, FALSE);
}

/* it8888ctl_fake (IT8888CTL_FAKE): a dry-run build of it8888ctl.  The device
   is never opened: open_dev() returns a dummy handle and every
   DeviceIoControl in it8888ctl.c goes to fake_DeviceIoControl, a simulated
   IT8888 + PicoGUS SB (the bridge's isa8888_backend_sim.c card).  Nothing in
   this build can reach the it8888vdma driver or the hardware.
   Environment (optional):
     IT8888_FAKE_SLOW_MS=N   the first card port access after N ms takes 45 ms
                             (tests the slow-access stop and the trace dump)
     IT8888_FAKE_ACKWAIT=1   the simulated card holds its next auto-init block
                             until its IRQ is acknowledged (a guess to test) */
#ifndef IT8888_FAKE_H
#define IT8888_FAKE_H
#include <windows.h>
#ifdef __cplusplus
extern "C" {
#endif
HANDLE fake_open(void);
BOOL fake_DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD inb, LPVOID out, DWORD outb,
                          LPDWORD ret, LPOVERLAPPED ov);
#ifdef __cplusplus
}
#endif
#define DeviceIoControl fake_DeviceIoControl
#endif

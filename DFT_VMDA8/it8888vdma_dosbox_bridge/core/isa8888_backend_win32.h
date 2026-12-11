#ifndef ISA8888_BACKEND_WIN32_H
#define ISA8888_BACKEND_WIN32_H
#include "isa8888_bridge.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Open \\.\IT8888VDMA and fill `be`.  Returns 0 on success; on failure `err`
   (if not NULL) receives a short reason.  Not available off Windows (-1). */
int isa8888_win32_open(isa8888_backend *be, char *err, size_t errlen);
void isa8888_win32_close(isa8888_backend *be);
/* Times the watchdog had to finish a transfer the emulator left armed. */
uint32_t isa8888_win32_watchdog_count(const isa8888_backend *be);

#ifdef __cplusplus
}
#endif
#endif

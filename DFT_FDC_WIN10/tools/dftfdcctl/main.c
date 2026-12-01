#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "public.h"

/* Pass 1.16: human-readable decode of DFTFDC_READDBG_* bits. */
/* Pass 1.17: one geometry parser for every command that takes <360k|360k-250|1200k>. */
static int parse_geometry_arg(const char* arg, ULONG* geometryId, ULONG* totalSectors)
{
    if (_stricmp(arg, "360k") == 0 || _stricmp(arg, "360") == 0 || _stricmp(arg, "360k-300") == 0) {
        *geometryId = DFTFDC_GEOMETRY_360K; *totalSectors = 720; return 1;
    }
    if (_stricmp(arg, "360k-250") == 0 || _stricmp(arg, "360-250") == 0 || _stricmp(arg, "360k250") == 0) {
        *geometryId = DFTFDC_GEOMETRY_360K_250; *totalSectors = 720; return 1;
    }
    if (_stricmp(arg, "1200k") == 0 || _stricmp(arg, "1.2m") == 0 || _stricmp(arg, "1200") == 0) {
        *geometryId = DFTFDC_GEOMETRY_1200K; *totalSectors = 2400; return 1;
    }
    fprintf(stderr, "unknown geometry: %s (use 360k, 360k-250 or 1200k)\n", arg);
    return 0;
}

static void print_read_flags(ULONG flags)
{
    static const struct { ULONG bit; const char* name; } names[] = {
        { DFTFDC_READDBG_SHORT_DATA,          "SHORT_DATA" },
        { DFTFDC_READDBG_RESULT_SHORT,        "RESULT_SHORT" },
        { DFTFDC_READDBG_BAD_FDC_STATUS,      "BAD_FDC_STATUS" },
        { DFTFDC_READDBG_PIO_TIMEOUT,         "PIO_TIMEOUT" },
        { DFTFDC_READDBG_TAIL_ACCEPTED,       "TAIL_ACCEPTED(legacy)" },
        { DFTFDC_READDBG_EOC_ACCEPTED,        "EOC_NORMAL_NO_TC" },
        { DFTFDC_READDBG_FULL_DATA_ACCEPTED,  "FULL_DATA_ACCEPTED(legacy)" },
        { DFTFDC_READDBG_DOUBLE_STEP_SEEK,    "DOUBLE_STEP" },
        { DFTFDC_READDBG_DDMA_PATH,           "DDMA" },
        { DFTFDC_READDBG_CHRN_MISMATCH,       "CHRN_MISMATCH" },
        { DFTFDC_READDBG_NDM_EARLY_END,       "NDM_EARLY_END" },
        { DFTFDC_READDBG_DDMA_COUNT_RESIDUAL, "DDMA_COUNT_RESIDUAL" },
        { DFTFDC_READDBG_DDMA_NO_TC,          "DDMA_NO_TC" },
        { DFTFDC_READDBG_DDMA_CFG_MISMATCH,   "DDMA_CFG_MISMATCH" },
    };
    size_t i;
    int first = 1;
    if (flags == 0) { printf("flags: (none)\n"); return; }
    printf("flags:");
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (flags & names[i].bit) {
            printf("%s%s", first ? " " : "|", names[i].name);
            first = 0;
        }
    }
    printf("\n");
}

static WCHAR g_DevicePath[128] = DFTFDC_USER_DEVICE_PATH_W;

static void usage(void)
{
    printf("dftfdcctl - pass-1 ISA 5.25 floppy diagnostics\n");
    printf("\n");
    printf("Global options:\n");
    printf("  --index <n>                 use \\\\.\\DftFdc<n>\n");
    printf("  --device <path>             use explicit device path, e.g. \\\\.\\DftFdc1\n");
    printf("\n");
    printf("Commands:\n");
    printf("  list\n");
    printf("  instance\n");
    printf("  version\n");
    printf("  probe-bridge\n");
    printf("  probe-fdc\n");
    printf("  scan-fdc                  broad scan; avoid on marginal cards after bridge window setup\n");
    printf("  scan-fdc-alias            safe high-alias scan only: 0x83F0/0x8370\n");
    printf("  scan-active               read current active FDC base only\n");
    printf("  init-bridge-8000          program known-good upstream 0x8000-0x8FFF I/O windows\n");
    printf("  fdc-init-primary          bridge + IT8888 primary alias + active base 0x83F0\n");
    printf("  set-base primary|secondary|alias-primary|alias-secondary|<port>\n");
    printf("  enable-fdc-decode primary|secondary|both|primary-alias|secondary-alias|both-alias\n");
    printf("  pci-dump [offset] [length]\n");
    printf("  cfgread <offset> <width>\n");
    printf("  cfgwrite <offset> <width> <value>\n");
    printf("  bridge-iowin <bus> <dev> <fn> <start> <end>\n");
    printf("  raw-in <port>\n");
    printf("  raw-in-walk <base> [length]  print before each single-port read; safer for hang isolation\n");
    printf("  raw-out <port> <value>        write only; no readback, safe for FDC FIFO\n");
    printf("  raw-in-range <base> [length]\n");
    printf("  geometry\n");
    printf("  geometry 360k|360k-250|1200k\n");
    printf("  transfer pio|ddma\n");
    printf("  reset\n");
    printf("  sense\n");
    printf("  recal\n");
    printf("  seek <cyl> [head]\n");
    printf("  read-id\n");
    printf("  read-sector <lba> <out.bin>\n");
    printf("  dump-image <360k|360k-250|1200k> <out.img> [retries]  fast retrying one-process PIO sector dump\n");
    printf("  dump-image-ddma <360k|360k-250|1200k> <out.img> [retries]  experimental IT8888 DDMA channel-2 dump\n");
    printf("  dump-image-verify <360k|360k-250|1200k> <out.img> [attempts]  read-twice/compare dump; catches silent bad 512-byte reads\n");
    printf("  irq-count\n");
}

static int set_device_path_from_ansi(const char* s)
{
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, g_DevicePath, (int)(sizeof(g_DevicePath) / sizeof(g_DevicePath[0])));
    if (n <= 0) {
        fprintf(stderr, "invalid device path: %s\n", s);
        return 0;
    }
    return 1;
}

static void set_device_path_from_index(unsigned long index)
{
    swprintf(g_DevicePath, sizeof(g_DevicePath) / sizeof(g_DevicePath[0]), L"%ws%lu", DFTFDC_USER_DEVICE_PREFIX_W, index);
}

static HANDLE open_path(const WCHAR* path, int quiet)
{
    HANDLE h = CreateFileW(path,
                           GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,
                           NULL);
    if (h == INVALID_HANDLE_VALUE && !quiet) {
        fprintf(stderr, "Open %S failed: %lu\n", path, GetLastError());
    }
    return h;
}

static HANDLE open_device(void)
{
    return open_path(g_DevicePath, 0);
}

static BOOL ioctl_simple(HANDLE h, DWORD code, void* inbuf, DWORD inlen, void* outbuf, DWORD outlen, DWORD* ret)
{
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, code, inbuf, inlen, outbuf, outlen, &bytes, NULL);
    if (!ok) {
        fprintf(stderr, "DeviceIoControl 0x%08lx failed: gle=%lu\n", code, GetLastError());
    }
    if (ret) *ret = bytes;
    return ok;
}

static unsigned long parse_ul(const char* s)
{
    return strtoul(s, NULL, 0);
}

static unsigned short parse_port_or_base(const char* s)
{
    if (_stricmp(s, "primary") == 0) return (unsigned short)DFTFDC_FDC_BASE_PRIMARY;
    if (_stricmp(s, "secondary") == 0) return (unsigned short)DFTFDC_FDC_BASE_SECONDARY;
    if (_stricmp(s, "alias-primary") == 0 || _stricmp(s, "primary-alias") == 0) return (unsigned short)DFTFDC_FDC_ALIAS_PRIMARY;
    if (_stricmp(s, "alias-secondary") == 0 || _stricmp(s, "secondary-alias") == 0) return (unsigned short)DFTFDC_FDC_ALIAS_SECONDARY;
    return (unsigned short)parse_ul(s);
}

static void dump_bytes(const UCHAR* p, ULONG n)
{
    ULONG i;
    for (i = 0; i < n; i++) {
        if ((i % 16) == 0) printf("\n  %04lx: ", i);
        printf("%02x ", p[i]);
    }
    printf("\n");
}

static void print_range(const DFTFDC_PORT_RANGE_RESULT* r)
{
    USHORT i;
    printf("status=0x%08lx base=0x%04x len=%u :", r->Status, r->BasePort, r->Length);
    for (i = 0; i < r->Length && i < DFTFDC_MAX_PORT_RANGE_BYTES; i++) {
        printf(" %02x", r->Values[i]);
    }
    printf("\n");
}

static int read_range(HANDLE h, USHORT base, USHORT len, DFTFDC_PORT_RANGE_RESULT* out)
{
    DFTFDC_PORT_RANGE_REQUEST req;
    DWORD ret;
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(out, sizeof(*out));
    req.BasePort = base;
    req.Length = len;
    if (!ioctl_simple(h, IOCTL_DFTFDC_RAW_PORT_RANGE, &req, sizeof(req), out, sizeof(*out), &ret)) return 0;
    return 1;
}

static void print_result(const DFTFDC_FDC_RESULT* r)
{
    ULONG i;
    printf("status=0x%08lx result_len=%lu", r->Status, r->ResultLength);
    if (r->ResultLength) {
        printf(" result:");
        for (i = 0; i < r->ResultLength && i < DFTFDC_MAX_FDC_RESULT_BYTES; i++) {
            printf(" %02x", r->Result[i]);
        }
    }
    printf("\n");
}

static int cmd_list(void)
{
    unsigned long i;
    int found = 0;
    for (i = 0; i < 8; i++) {
        WCHAR path[128];
        HANDLE h;
        DFTFDC_INSTANCE_INFO inst;
        DFTFDC_FDC_PROBE_INFO probe;
        DWORD ret;

        swprintf(path, sizeof(path) / sizeof(path[0]), L"%ws%lu", DFTFDC_USER_DEVICE_PREFIX_W, i);
        h = open_path(path, 1);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD gle = GetLastError();
            if (gle == ERROR_ACCESS_DENIED) {
                printf("%S present but access denied (GLE=5)\n", path);
                found++;
            }
            continue;
        }

        ZeroMemory(&inst, sizeof(inst));
        ZeroMemory(&probe, sizeof(probe));
        printf("%S", path);

        if (ioctl_simple(h, IOCTL_DFTFDC_GET_INSTANCE_INFO, NULL, 0, &inst, sizeof(inst), &ret)) {
            printf(" instance=%lu nt=%S dos=%S", inst.InstanceId, inst.NtDeviceName, inst.DosDeviceName);
            if (inst.PciBusNumber != 0xFFFFFFFFul) {
                printf(" pci=%lu:%lu.%lu", inst.PciBusNumber, inst.PciDevice, inst.PciFunction);
            } else {
                printf(" pci=?");
            }
        }
        if (ioctl_simple(h, IOCTL_DFTFDC_PROBE_FDC, NULL, 0, &probe, sizeof(probe), &ret)) {
            printf(" base=0x%04x MSR=%02x DIR=%02x irq=%lu", probe.BasePort, probe.MainStatus, probe.DigitalInput, probe.IrqCount);
        }
        printf("\n");
        CloseHandle(h);
        found++;
    }

    if (!found) {
        printf("No \\\\.\\DftFdcN devices opened.\n");
        return 1;
    }
    return 0;
}

static int cmd_instance(HANDLE h)
{
    DFTFDC_INSTANCE_INFO info;
    DWORD ret;
    ZeroMemory(&info, sizeof(info));
    if (!ioctl_simple(h, IOCTL_DFTFDC_GET_INSTANCE_INFO, NULL, 0, &info, sizeof(info), &ret)) return 1;
    printf("instance=%lu nt=%S dos=%S pci=%lu:%lu.%lu\n", info.InstanceId, info.NtDeviceName, info.DosDeviceName,
           info.PciBusNumber, info.PciDevice, info.PciFunction);
    return 0;
}

static int cmd_version(HANDLE h)
{
    DFTFDC_VERSION_INFO info;
    DWORD ret;
    ZeroMemory(&info, sizeof(info));
    if (!ioctl_simple(h, IOCTL_DFTFDC_GET_VERSION, NULL, 0, &info, sizeof(info), &ret)) return 1;
    printf("%s ABI=0x%08lx version=%lu.%lu.%lu build=%lu\n",
           info.Name, info.AbiVersion, info.Major, info.Minor, info.Patch, info.Build);
    return 0;
}

static int cmd_probe_bridge(HANDLE h)
{
    DFTFDC_BRIDGE_INFO info;
    DWORD ret;
    ZeroMemory(&info, sizeof(info));
    if (!ioctl_simple(h, IOCTL_DFTFDC_PROBE_BRIDGE, NULL, 0, &info, sizeof(info), &ret)) return 1;
    printf("status=0x%08lx bus_if=%lu vendor=%04x device=%04x rev=%02x class=%02x:%02x:%02x header=%02x cmdstat=%08lx\n",
           info.Status,
           info.BusInterfaceValid,
           info.VendorId,
           info.DeviceId,
           info.RevisionId,
           info.ClassCode,
           info.SubClass,
           info.ProgIf,
           info.HeaderType,
           info.CommandStatus);
    return 0;
}

static int cmd_probe_fdc(HANDLE h)
{
    DFTFDC_FDC_PROBE_INFO info;
    DWORD ret;
    ZeroMemory(&info, sizeof(info));
    if (!ioctl_simple(h, IOCTL_DFTFDC_PROBE_FDC, NULL, 0, &info, sizeof(info), &ret)) return 1;
    printf("status=0x%08lx base=0x%04x MSR=%02x DIR=%02x irq=%lu transfer=%s\n",
           info.Status,
           info.BasePort,
           info.MainStatus,
           info.DigitalInput,
           info.IrqCount,
           info.TransferMode == DFTFDC_TRANSFER_IT8888_DDMA ? "ddma" : "pio");
    return 0;
}

static int cmd_scan_fdc(HANDLE h)
{
    DFTFDC_PORT_RANGE_RESULT primary;
    DFTFDC_PORT_RANGE_RESULT secondary;
    DFTFDC_PORT_RANGE_RESULT primaryAlias;
    DFTFDC_PORT_RANGE_RESULT secondaryAlias;

    /* Print before each kernel read so a hang identifies the offending range. */
    printf("primary-alias  "); fflush(stdout);
    if (!read_range(h, (USHORT)DFTFDC_FDC_ALIAS_PRIMARY, 8, &primaryAlias)) return 1;
    print_range(&primaryAlias);

    printf("secondary-alias"); fflush(stdout);
    if (!read_range(h, (USHORT)DFTFDC_FDC_ALIAS_SECONDARY, 8, &secondaryAlias)) return 1;
    print_range(&secondaryAlias);

    printf("primary        "); fflush(stdout);
    if (!read_range(h, (USHORT)DFTFDC_FDC_BASE_PRIMARY, 8, &primary)) return 1;
    print_range(&primary);

    printf("secondary      "); fflush(stdout);
    if (!read_range(h, (USHORT)DFTFDC_FDC_BASE_SECONDARY, 8, &secondary)) return 1;
    print_range(&secondary);
    return 0;
}

static int cmd_scan_fdc_alias(HANDLE h)
{
    DFTFDC_PORT_RANGE_RESULT primaryAlias;
    DFTFDC_PORT_RANGE_RESULT secondaryAlias;

    printf("primary-alias  ");
    fflush(stdout);
    if (!read_range(h, (USHORT)DFTFDC_FDC_ALIAS_PRIMARY, 8, &primaryAlias)) return 1;
    print_range(&primaryAlias);

    printf("secondary-alias");
    fflush(stdout);
    if (!read_range(h, (USHORT)DFTFDC_FDC_ALIAS_SECONDARY, 8, &secondaryAlias)) return 1;
    print_range(&secondaryAlias);
    return 0;
}

static int cmd_scan_active(HANDLE h)
{
    DFTFDC_FDC_PROBE_INFO probe;
    DFTFDC_PORT_RANGE_RESULT range;
    DWORD ret;
    ZeroMemory(&probe, sizeof(probe));
    if (!ioctl_simple(h, IOCTL_DFTFDC_PROBE_FDC, NULL, 0, &probe, sizeof(probe), &ret)) return 1;
    printf("active base from probe: 0x%04x MSR=%02x DIR=%02x irq=%lu\n",
           probe.BasePort, probe.MainStatus, probe.DigitalInput, probe.IrqCount);
    printf("active-range  ");
    fflush(stdout);
    if (!read_range(h, probe.BasePort, 8, &range)) return 1;
    print_range(&range);
    return 0;
}

static int cmd_init_bridge_8000(HANDLE h)
{
    DFTFDC_BRIDGE_IOWIN_REQUEST req;
    DFTFDC_BRIDGE_IOWIN_RESULT out;
    DWORD ret;

    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Bus = 0; req.Device = 28; req.Function = 3;
    req.IoStart = 0x8000; req.IoEnd = 0x8fff;
    if (!ioctl_simple(h, IOCTL_DFTFDC_BRIDGE_IOWIN, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("bridge-iowin %lu:%lu.%lu 0x%04lx-0x%04lx status=%08lx\n",
           out.Bus, out.Device, out.Function, out.IoStart, out.IoEnd, out.Status);

    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Bus = 3; req.Device = 0; req.Function = 0;
    req.IoStart = 0x8000; req.IoEnd = 0x8fff;
    if (!ioctl_simple(h, IOCTL_DFTFDC_BRIDGE_IOWIN, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("bridge-iowin %lu:%lu.%lu 0x%04lx-0x%04lx status=%08lx\n",
           out.Bus, out.Device, out.Function, out.IoStart, out.IoEnd, out.Status);
    return 0;
}

static int cmd_fdc_init_primary(HANDLE h)
{
    DFTFDC_PCI_CONFIG_RW_REQUEST cfg;
    DFTFDC_PCI_CONFIG_RW_RESULT cfgout;
    DFTFDC_SET_FDC_BASE_REQUEST base;
    DFTFDC_FDC_PROBE_INFO probe;
    DWORD ret;
    int rc;

    rc = cmd_init_bridge_8000(h);
    if (rc != 0) return rc;

    ZeroMemory(&cfg, sizeof(cfg));
    ZeroMemory(&cfgout, sizeof(cfgout));
    cfg.Offset = 0x58;
    cfg.Width = 4;
    cfg.Value = 0xf30003f0;
    if (!ioctl_simple(h, IOCTL_DFTFDC_PCI_CONFIG_WRITE, &cfg, sizeof(cfg), &cfgout, sizeof(cfgout), &ret)) return 1;
    printf("cfgwrite 0x58 width=4 before=0x%08lx after=0x%08lx status=0x%08lx\n",
           cfgout.ValueBefore, cfgout.ValueAfter, cfgout.Status);
    if (cfgout.Status != 0) return 2;

    ZeroMemory(&base, sizeof(base));
    ZeroMemory(&probe, sizeof(probe));
    base.BasePort = (USHORT)DFTFDC_FDC_ALIAS_PRIMARY;
    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_FDC_BASE, &base, sizeof(base), &probe, sizeof(probe), &ret)) return 1;
    printf("active base=0x%04x MSR=%02x DIR=%02x irq=%lu transfer=%s\n",
           probe.BasePort, probe.MainStatus, probe.DigitalInput, probe.IrqCount,
           probe.TransferMode == DFTFDC_TRANSFER_IT8888_DDMA ? "ddma" : "pio");
    return probe.Status == 0 ? 0 : 2;
}

static int cmd_set_base(HANDLE h, int argc, char** argv)
{
    DFTFDC_SET_FDC_BASE_REQUEST req;
    DFTFDC_FDC_PROBE_INFO out;
    DWORD ret;
    if (argc < 2) {
        fprintf(stderr, "set-base requires primary|secondary|<port>\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.BasePort = parse_port_or_base(argv[1]);
    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_FDC_BASE, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("base=0x%04x MSR=%02x DIR=%02x irq=%lu transfer=%s\n",
           out.BasePort,
           out.MainStatus,
           out.DigitalInput,
           out.IrqCount,
           out.TransferMode == DFTFDC_TRANSFER_IT8888_DDMA ? "ddma" : "pio");
    return 0;
}

static int cmd_enable_decode(HANDLE h, int argc, char** argv)
{
    DFTFDC_ENABLE_FDC_DECODE_REQUEST req;
    DFTFDC_ENABLE_FDC_DECODE_RESULT out;
    DWORD ret;
    if (argc < 2) {
        fprintf(stderr, "enable-fdc-decode requires primary|secondary|both|primary-alias|secondary-alias|both-alias\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    if (_stricmp(argv[1], "primary") == 0) req.DecodeTarget = DFTFDC_DECODE_PRIMARY;
    else if (_stricmp(argv[1], "secondary") == 0) req.DecodeTarget = DFTFDC_DECODE_SECONDARY;
    else if (_stricmp(argv[1], "both") == 0) req.DecodeTarget = DFTFDC_DECODE_BOTH;
    else if (_stricmp(argv[1], "primary-alias") == 0 || _stricmp(argv[1], "alias-primary") == 0) req.DecodeTarget = DFTFDC_DECODE_PRIMARY_ALIAS;
    else if (_stricmp(argv[1], "secondary-alias") == 0 || _stricmp(argv[1], "alias-secondary") == 0) req.DecodeTarget = DFTFDC_DECODE_SECONDARY_ALIAS;
    else if (_stricmp(argv[1], "both-alias") == 0 || _stricmp(argv[1], "alias-both") == 0) req.DecodeTarget = DFTFDC_DECODE_BOTH_ALIAS;
    else {
        fprintf(stderr, "unknown decode target: %s\n", argv[1]);
        return 1;
    }

    if (!ioctl_simple(h, IOCTL_DFTFDC_ENABLE_FDC_DECODE, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;

    printf("status=0x%08lx target=%lu active_base=0x%04x decode_base=0x%04x flags=0x%08lx\n",
           out.Status, out.DecodeTarget, out.ActiveBasePort, out.DecodeBasePort, out.Flags);
    printf("pci_command: %04lx -> %04lx\n", out.PciCommandBefore, out.PciCommandAfter);
    printf("io_space0:   %08lx -> %08lx\n", out.IoSpace0Before, out.IoSpace0After);
    printf("io_space1:   %08lx -> %08lx\n", out.IoSpace1Before, out.IoSpace1After);
    {
        int i;
        printf("primary        0x%04x:", DFTFDC_FDC_BASE_PRIMARY);
        for (i = 0; i < 8; i++) printf(" %02x", out.PrimaryPorts[i]);
        printf("\nsecondary      0x%04x:", DFTFDC_FDC_BASE_SECONDARY);
        for (i = 0; i < 8; i++) printf(" %02x", out.SecondaryPorts[i]);
        printf("\nprimary-alias  0x%04x:", DFTFDC_FDC_ALIAS_PRIMARY);
        for (i = 0; i < 8; i++) printf(" %02x", out.PrimaryAliasPorts[i]);
        printf("\nsecondary-alias 0x%04x:", DFTFDC_FDC_ALIAS_SECONDARY);
        for (i = 0; i < 8; i++) printf(" %02x", out.SecondaryAliasPorts[i]);
        printf("\n");
    }
    return out.Status == 0 ? 0 : 2;
}

static int cmd_raw_in(HANDLE h, int argc, char** argv)
{
    DFTFDC_RAW_PORT_REQUEST req;
    DFTFDC_RAW_PORT_RESULT out;
    DWORD ret;
    if (argc < 2) {
        fprintf(stderr, "raw-in requires <port>\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Port = (USHORT)parse_ul(argv[1]);
    if (!ioctl_simple(h, IOCTL_DFTFDC_RAW_PORT_READ, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("status=0x%08lx port=0x%04x value=%02x\n", out.Status, out.Port, out.Value);
    return out.Status == 0 ? 0 : 2;
}

static int cmd_raw_out(HANDLE h, int argc, char** argv)
{
    DFTFDC_RAW_PORT_REQUEST req;
    DFTFDC_RAW_PORT_RESULT out;
    DWORD ret;
    if (argc < 3) {
        fprintf(stderr, "raw-out requires <port> <value>\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Port = (USHORT)parse_ul(argv[1]);
    req.Value = (UCHAR)parse_ul(argv[2]);
    if (!ioctl_simple(h, IOCTL_DFTFDC_RAW_PORT_WRITE, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("status=0x%08lx port=0x%04x wrote=%02x no-readback echo=%02x\n", out.Status, out.Port, req.Value, out.Value);
    return out.Status == 0 ? 0 : 2;
}

static int cmd_raw_in_range(HANDLE h, int argc, char** argv)
{
    DFTFDC_PORT_RANGE_RESULT out;
    USHORT base;
    USHORT len;
    if (argc < 2) {
        fprintf(stderr, "raw-in-range requires <base> [length]\n");
        return 1;
    }
    base = (USHORT)parse_ul(argv[1]);
    len = argc >= 3 ? (USHORT)parse_ul(argv[2]) : 8;
    if (!read_range(h, base, len, &out)) return 1;
    print_range(&out);
    return out.Status == 0 ? 0 : 2;
}

static int cmd_raw_in_walk(HANDLE h, int argc, char** argv)
{
    USHORT base;
    USHORT len;
    USHORT i;

    if (argc < 2) {
        fprintf(stderr, "raw-in-walk requires <base> [length]\n");
        return 1;
    }

    base = (USHORT)parse_ul(argv[1]);
    len = argc >= 3 ? (USHORT)parse_ul(argv[2]) : 8;
    if (len == 0 || len > 256 || (ULONG)base + (ULONG)len > 0x10000ul) {
        fprintf(stderr, "invalid length/base\n");
        return 1;
    }

    for (i = 0; i < len; i++) {
        DFTFDC_RAW_PORT_REQUEST req;
        DFTFDC_RAW_PORT_RESULT out;
        DWORD ret;
        USHORT port = (USHORT)(base + i);

        ZeroMemory(&req, sizeof(req));
        ZeroMemory(&out, sizeof(out));
        req.Port = port;

        printf("port 0x%04x ... ", port);
        fflush(stdout);

        if (!ioctl_simple(h, IOCTL_DFTFDC_RAW_PORT_READ, &req, sizeof(req), &out, sizeof(out), &ret)) {
            printf("failed\n");
            return 1;
        }

        printf("status=0x%08lx value=%02x\n", out.Status, out.Value);
        if (out.Status != 0) {
            return 2;
        }
    }

    return 0;
}


static int cmd_pci_dump(HANDLE h, int argc, char** argv)
{
    DFTFDC_PCI_CONFIG_DUMP_REQUEST req;
    DFTFDC_PCI_CONFIG_DUMP_RESULT out;
    DWORD ret;
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Offset = argc >= 2 ? parse_ul(argv[1]) : 0;
    req.Length = argc >= 3 ? parse_ul(argv[2]) : 128;
    if (!ioctl_simple(h, IOCTL_DFTFDC_PCI_CONFIG_DUMP, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("status=0x%08lx offset=0x%lx length=%lu\n", out.Status, out.Offset, out.Length);
    if (out.Status == 0) dump_bytes(out.Data, out.Length);
    return out.Status == 0 ? 0 : 2;
}



static int cmd_cfgread(HANDLE h, int argc, char** argv)
{
    DFTFDC_PCI_CONFIG_RW_REQUEST req;
    DFTFDC_PCI_CONFIG_RW_RESULT out;
    DWORD ret;
    if (argc < 3) {
        fprintf(stderr, "cfgread requires <offset> <width>\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Offset = parse_ul(argv[1]);
    req.Width = parse_ul(argv[2]);
    if (!ioctl_simple(h, IOCTL_DFTFDC_PCI_CONFIG_READ, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("status=0x%08lx offset=0x%lx width=%lu value=0x%08lx\n",
           out.Status, out.Offset, out.Width, out.ValueAfter);
    return out.Status == 0 ? 0 : 2;
}

static int cmd_cfgwrite(HANDLE h, int argc, char** argv)
{
    DFTFDC_PCI_CONFIG_RW_REQUEST req;
    DFTFDC_PCI_CONFIG_RW_RESULT out;
    DWORD ret;
    if (argc < 4) {
        fprintf(stderr, "cfgwrite requires <offset> <width> <value>\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Offset = parse_ul(argv[1]);
    req.Width = parse_ul(argv[2]);
    req.Value = parse_ul(argv[3]);
    if (!ioctl_simple(h, IOCTL_DFTFDC_PCI_CONFIG_WRITE, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("status=0x%08lx offset=0x%lx width=%lu before=0x%08lx after=0x%08lx\n",
           out.Status, out.Offset, out.Width, out.ValueBefore, out.ValueAfter);
    return out.Status == 0 ? 0 : 2;
}

static int cmd_bridge_iowin(HANDLE h, int argc, char** argv)
{
    DFTFDC_BRIDGE_IOWIN_REQUEST req;
    DFTFDC_BRIDGE_IOWIN_RESULT out;
    DWORD ret;
    if (argc < 6) {
        fprintf(stderr, "bridge-iowin requires <bus> <dev> <fn> <start> <end>\n");
        return 1;
    }
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.Bus = parse_ul(argv[1]);
    req.Device = parse_ul(argv[2]);
    req.Function = parse_ul(argv[3]);
    req.IoStart = parse_ul(argv[4]);
    req.IoEnd = parse_ul(argv[5]);
    if (!ioctl_simple(h, IOCTL_DFTFDC_BRIDGE_IOWIN, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;
    printf("bridge-iowin %lu:%lu.%lu 0x%04lx-0x%04lx\n",
           out.Bus, out.Device, out.Function, out.IoStart, out.IoEnd);
    printf("  command old=0x%04lx new=0x%04lx\n", out.CommandBefore, out.CommandAfter);
    printf("  io base  old=0x%02lx upper=0x%04lx  new=0x%02lx upper=0x%04lx\n",
           out.IoBaseBefore, out.IoBaseUpperBefore, out.IoBaseAfter, out.IoBaseUpperAfter);
    printf("  io limit old=0x%02lx upper=0x%04lx  new=0x%02lx upper=0x%04lx\n",
           out.IoLimitBefore, out.IoLimitUpperBefore, out.IoLimitAfter, out.IoLimitUpperAfter);
    printf("  status=%08lx\n", out.Status);
    return out.Status == 0 ? 0 : 2;
}

static int cmd_get_geometry(HANDLE h)
{
    DFTFDC_MEDIA_GEOMETRY_INFO g;
    DWORD ret;
    ZeroMemory(&g, sizeof(g));
    if (!ioctl_simple(h, IOCTL_DFTFDC_GET_GEOMETRY, NULL, 0, &g, sizeof(g), &ret)) return 1;
    printf("geometry=%s id=%lu C=%lu H=%lu SPT=%lu BPS=%lu total=%lu rate=%lu kbps gap=%02x fmtgap=%02x rateSel=%02x\n",
           g.Name, g.GeometryId, g.Cylinders, g.Heads, g.SectorsPerTrack, g.BytesPerSector,
           g.TotalSectors, g.DataRateKbps, g.GapLength, g.FormatGapLength, g.RateSelect);
    return 0;
}

static int cmd_set_geometry(HANDLE h, const char* arg)
{
    DFTFDC_MEDIA_GEOMETRY_INFO g;
    DWORD ret;
    ZeroMemory(&g, sizeof(g));

    {
        ULONG unusedTotal;
        if (!parse_geometry_arg(arg, &g.GeometryId, &unusedTotal)) return 1;
    }

    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_GEOMETRY, &g, sizeof(g), &g, sizeof(g), &ret)) return 1;
    printf("set geometry: %s\n", g.Name);
    return 0;
}

static int cmd_transfer(HANDLE h, const char* arg)
{
    DFTFDC_TRANSFER_MODE_REQUEST req;
    ZeroMemory(&req, sizeof(req));

    if (_stricmp(arg, "pio") == 0) {
        req.TransferMode = DFTFDC_TRANSFER_PIO;
    } else if (_stricmp(arg, "ddma") == 0) {
        req.TransferMode = DFTFDC_TRANSFER_IT8888_DDMA;
    } else {
        fprintf(stderr, "unknown transfer mode: %s\n", arg);
        return 1;
    }

    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_TRANSFER_MODE, &req, sizeof(req), NULL, 0, NULL)) return 1;
    printf("set transfer mode: %s\n", arg);
    return 0;
}

static int cmd_fdc_result(HANDLE h, DWORD code)
{
    DFTFDC_FDC_RESULT r;
    DWORD ret;
    ZeroMemory(&r, sizeof(r));
    if (!ioctl_simple(h, code, NULL, 0, &r, sizeof(r), &ret)) return 1;
    print_result(&r);
    return r.Status == 0 ? 0 : 2;
}

static int fdc_result_quiet(HANDLE h, DWORD code, DFTFDC_FDC_RESULT* r)
{
    DWORD ret;
    ZeroMemory(r, sizeof(*r));
    if (!ioctl_simple(h, code, NULL, 0, r, sizeof(*r), &ret)) return 0;
    return r->Status == 0 ? 1 : 0;
}

static void log_fdc_result_line(HANDLE log, const char* prefix, ULONG lba, const DFTFDC_FDC_RESULT* r)
{
    DWORD wrote;
    ULONG i;
    char line[256];

    if (log == INVALID_HANDLE_VALUE) return;

    _snprintf(line, sizeof(line) - 1, "%s lba=%lu status=0x%08lx result_len=%lu result=",
              prefix, lba, r->Status, r->ResultLength);
    line[sizeof(line) - 1] = 0;
    WriteFile(log, line, (DWORD)strlen(line), &wrote, NULL);

    for (i = 0; i < r->ResultLength && i < DFTFDC_MAX_FDC_RESULT_BYTES; i++) {
        _snprintf(line, sizeof(line) - 1, "%02x%s", r->Result[i], (i + 1 == r->ResultLength) ? "" : " ");
        line[sizeof(line) - 1] = 0;
        WriteFile(log, line, (DWORD)strlen(line), &wrote, NULL);
    }

    _snprintf(line, sizeof(line) - 1, "\r\n");
    WriteFile(log, line, (DWORD)strlen(line), &wrote, NULL);
}

static int ddma_safe_reset_recal(HANDLE h, HANDLE log, ULONG lba, const char* why)
{
    DFTFDC_FDC_RESULT r;
    DWORD wrote;
    char line[256];

    if (log != INVALID_HANDLE_VALUE) {
        _snprintf(line, sizeof(line) - 1, "DDMA_SAFE_RECOVERY lba=%lu why=%s\r\n", lba, why);
        line[sizeof(line) - 1] = 0;
        WriteFile(log, line, (DWORD)strlen(line), &wrote, NULL);
    }

    if (!fdc_result_quiet(h, IOCTL_DFTFDC_RESET_FDC, &r)) {
        log_fdc_result_line(log, "DDMA_SAFE_RESET_FAIL", lba, &r);
        return 0;
    }
    log_fdc_result_line(log, "DDMA_SAFE_RESET", lba, &r);

    Sleep(50);

    if (!fdc_result_quiet(h, IOCTL_DFTFDC_RECALIBRATE, &r)) {
        log_fdc_result_line(log, "DDMA_SAFE_RECAL_FAIL", lba, &r);
        return 0;
    }
    log_fdc_result_line(log, "DDMA_SAFE_RECAL", lba, &r);

    Sleep(25);
    return 1;
}

static int cmd_seek(HANDLE h, int argc, char** argv)
{
    DFTFDC_SEEK_REQUEST req;
    DFTFDC_FDC_RESULT r;
    DWORD ret;
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&r, sizeof(r));

    if (argc < 2) {
        fprintf(stderr, "seek requires cylinder [head]\n");
        return 1;
    }

    req.Cylinder = parse_ul(argv[1]);
    req.Head = argc >= 3 ? parse_ul(argv[2]) : 0;

    if (!ioctl_simple(h, IOCTL_DFTFDC_SEEK, &req, sizeof(req), &r, sizeof(r), &ret)) return 1;
    print_result(&r);
    return r.Status == 0 ? 0 : 2;
}

static int write_blob(const char* path, const UCHAR* data, DWORD cb)
{
    HANDLE f;
    DWORD wrote = 0;

    f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "CreateFile %s failed: %lu\n", path, GetLastError());
        return 0;
    }

    if (!WriteFile(f, data, cb, &wrote, NULL) || wrote != cb) {
        fprintf(stderr, "WriteFile %s failed: %lu wrote=%lu expected=%lu\n",
                path, GetLastError(), wrote, cb);
        CloseHandle(f);
        return 0;
    }

    CloseHandle(f);
    return 1;
}

static int cmd_read_sector(HANDLE h, int argc, char** argv)
{
    DFTFDC_READ_SECTOR_REQUEST req;
    DFTFDC_READ_SECTOR_RESULT out;
    DWORD ret;
    ULONG i;
    char partialPath[MAX_PATH + 32];

    if (argc < 3) {
        fprintf(stderr, "read-sector requires <lba> <out.bin>\n");
        return 1;
    }

    ZeroMemory(&req, sizeof(req));
    ZeroMemory(&out, sizeof(out));
    req.UseChs = 0;
    req.Lba = parse_ul(argv[1]);

    if (!ioctl_simple(h, IOCTL_DFTFDC_READ_SECTOR, &req, sizeof(req), &out, sizeof(out), &ret)) return 1;

    printf("status=0x%08lx geo=%lu lba=%lu C/H/S=%lu/%lu/%lu data_bytes=%lu last_msr=%02lx flags=0x%08lx result_len=%lu\n",
           out.Status,
           out.GeometryId,
           out.Lba,
           out.Cylinder,
           out.Head,
           out.Sector,
           out.DataBytesRead,
           out.LastMsr & 0xffu,
           out.DebugFlags,
           out.ResultLength);
    if (out.ResultLength) {
        printf("result:");
        for (i = 0; i < out.ResultLength && i < DFTFDC_MAX_FDC_RESULT_BYTES; i++) printf(" %02x", out.Result[i]);
        printf("\n");
    }
    print_read_flags(out.DebugFlags);

    if (out.Status != 0) {
        if (out.DataBytesRead != 0) {
            _snprintf(partialPath, sizeof(partialPath) - 1, "%s.partial", argv[2]);
            partialPath[sizeof(partialPath) - 1] = 0;
            if (write_blob(partialPath, out.Data, (DWORD)out.DataBytesRead)) {
                printf("wrote partial %s (%lu bytes)\n", partialPath, out.DataBytesRead);
                dump_bytes(out.Data, out.DataBytesRead < 128 ? out.DataBytesRead : 128);
            }
        }
        return 2;
    }

    if (!write_blob(argv[2], out.Data, DFTFDC_SECTOR_BYTES)) {
        return 1;
    }

    printf("wrote %s (%u bytes)\n", argv[2], DFTFDC_SECTOR_BYTES);
    dump_bytes(out.Data, 128);
    return 0;
}


static int cmd_dump_image_common(HANDLE h, int argc, char** argv, ULONG transferMode, const char* transferName, int safeDdma)
{
    DFTFDC_MEDIA_GEOMETRY_INFO geom;
    DFTFDC_TRANSFER_MODE_REQUEST tm;
    DFTFDC_FDC_RESULT fres;
    DFTFDC_READ_SECTOR_REQUEST req;
    DFTFDC_READ_SECTOR_RESULT out;
    DFTFDC_READ_SECTOR_RESULT lastBad;
    HANDLE img;
    HANDLE badmap;
    DWORD ret;
    DWORD wrote;
    DWORD lineWrote;
    ULONG geometryId;
    ULONG totalSectors;
    ULONG lba;
    ULONG ok;
    ULONG warn512;
    ULONG recovered;
    ULONG failed;
    ULONG maxRetries;
    ULONG attempt;
    ULONG i;
    ULONG trackSpan;
    ULONG chrnMismatch;
    int rc;
    int got;
    char badmapPath[MAX_PATH + 64];
    char line[512];
    UCHAR filler[DFTFDC_SECTOR_BYTES];

    if (argc < 3) {
        fprintf(stderr, "%s requires <360k|360k-250|1200k> <out.img> [retries]\n", argv[0]);
        return 1;
    }

    if (!parse_geometry_arg(argv[1], &geometryId, &totalSectors)) return 1;

    maxRetries = 12;
    if (argc >= 4) {
        maxRetries = parse_ul(argv[3]);
        if (maxRetries == 0) maxRetries = 1;
        if (maxRetries > 100) maxRetries = 100;
    }

    printf("fast %s %s -> %s\n", argv[0], argv[1], argv[2]);
    if (transferMode == DFTFDC_TRANSFER_IT8888_DDMA) {
        if (safeDdma) {
            printf("note: EXPERIMENTAL SAFE IT8888 DDMA path; slower recovery-oriented loop with reset/recal on track boundaries and after failed attempts.\n");
        } else {
            printf("note: EXPERIMENTAL IT8888 DDMA channel-2 path; one process, no per-sector hexdump, motor caching, driver double-step when geometry=360k.\n");
        }
    } else {
        printf("note: one process, no per-sector hexdump, PIO IRQ-wait bypass, motor caching, driver double-step when geometry=360k.\n");
    }
    printf("retry policy: up to %lu attempts per sector; recal/reseek recovery every 4th miss; unrecovered sectors become 0xF6 filler and are logged.\n", maxRetries);

    rc = cmd_fdc_init_primary(h);
    if (rc != 0) return rc;

    ZeroMemory(&geom, sizeof(geom));
    geom.GeometryId = geometryId;
    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_GEOMETRY, &geom, sizeof(geom), &geom, sizeof(geom), &ret)) return 1;
    printf("set geometry: %s total_sectors=%lu rate=%lu kbps double_step=%s\n",
           geom.Name, geom.TotalSectors, geom.DataRateKbps, geom.Reserved ? "yes" : "no");
    if (geom.TotalSectors != 0) totalSectors = geom.TotalSectors;

    ZeroMemory(&tm, sizeof(tm));
    tm.TransferMode = transferMode;
    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_TRANSFER_MODE, &tm, sizeof(tm), NULL, 0, NULL)) return 1;
    printf("set transfer mode: %s\n", transferName);

    ZeroMemory(&fres, sizeof(fres));
    if (!ioctl_simple(h, IOCTL_DFTFDC_RESET_FDC, NULL, 0, &fres, sizeof(fres), &ret)) return 1;
    printf("reset status=0x%08lx\n", fres.Status);

    ZeroMemory(&fres, sizeof(fres));
    if (!ioctl_simple(h, IOCTL_DFTFDC_RECALIBRATE, NULL, 0, &fres, sizeof(fres), &ret)) return 1;
    printf("recal status=0x%08lx\n", fres.Status);

    img = CreateFileA(argv[2], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (img == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "CreateFile %s failed: %lu\n", argv[2], GetLastError());
        return 1;
    }

    _snprintf(badmapPath, sizeof(badmapPath) - 1, "%s.badmap.txt", argv[2]);
    badmapPath[sizeof(badmapPath) - 1] = 0;
    badmap = CreateFileA(badmapPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (badmap != INVALID_HANDLE_VALUE) {
        _snprintf(line, sizeof(line) - 1,
                  "# dftfdcctl dump-image badmap/recovery log\r\n# image=%s geometry=%s retries=%lu transfer=%s safe_ddma=%d\r\n",
                  argv[2], argv[1], maxRetries, transferName, safeDdma);
        line[sizeof(line) - 1] = 0;
        WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
    } else {
        fprintf(stderr, "warning: could not create badmap %s: %lu\n", badmapPath, GetLastError());
    }

    memset(filler, 0xF6, sizeof(filler));
    ok = 0;
    warn512 = 0;
    recovered = 0;
    failed = 0;
    chrnMismatch = 0;
    trackSpan = geom.Heads * geom.SectorsPerTrack;
    if (trackSpan == 0) trackSpan = 1;

    for (lba = 0; lba < totalSectors; lba++) {
        if (safeDdma && lba != 0 && (lba % trackSpan) == 0) {
            printf("DDMA_SAFE track recovery before lba=%lu\n", lba);
            (VOID)ddma_safe_reset_recal(h, badmap, lba, "track-boundary");
        }
        got = 0;
        ZeroMemory(&out, sizeof(out));
        ZeroMemory(&lastBad, sizeof(lastBad));

        for (attempt = 1; attempt <= maxRetries && !got; attempt++) {
            ZeroMemory(&req, sizeof(req));
            ZeroMemory(&out, sizeof(out));
            req.UseChs = 0;
            req.Lba = lba;

            if (!ioctl_simple(h, IOCTL_DFTFDC_READ_SECTOR, &req, sizeof(req), &out, sizeof(out), &ret)) {
                if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);
                CloseHandle(img);
                return 1;
            }

            /*
             * Pass 1.16: the driver now decides success (NDM-aware PIO loop,
             * correct no-TC status predicate, DDMA TC/count verification).
             * A 512-byte payload with a failing status is a corrupt sector,
             * not a "warning"; retry it.  warn512 now counts those rejects.
             */
            if (out.Status == 0 && out.DataBytesRead == DFTFDC_SECTOR_BYTES) {
                got = 1;
                ok++;
                if ((out.DebugFlags & DFTFDC_READDBG_CHRN_MISMATCH) != 0) {
                    chrnMismatch++;
                    if (badmap != INVALID_HANDLE_VALUE && chrnMismatch <= 64) {
                        _snprintf(line, sizeof(line) - 1,
                                  "WARN_CHRN_MISMATCH lba=%lu C/H/S=%lu/%lu/%lu attempt=%lu status=0x%08lx flags=0x%08lx result_len=%lu\r\n",
                                  lba, out.Cylinder, out.Head, out.Sector, attempt, out.Status, out.DebugFlags, out.ResultLength);
                        line[sizeof(line) - 1] = 0;
                        WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                    }
                }
                if (attempt > 1) {
                    recovered++;
                    printf("RECOVER lba=%lu C/H/S=%lu/%lu/%lu attempt=%lu status=0x%08lx flags=0x%08lx\n",
                           lba, out.Cylinder, out.Head, out.Sector, attempt, out.Status, out.DebugFlags);
                    if (badmap != INVALID_HANDLE_VALUE) {
                        _snprintf(line, sizeof(line) - 1,
                                  "RECOVER lba=%lu C/H/S=%lu/%lu/%lu attempt=%lu status=0x%08lx flags=0x%08lx data_bytes=%lu result_len=%lu\r\n",
                                  lba, out.Cylinder, out.Head, out.Sector, attempt, out.Status, out.DebugFlags, out.DataBytesRead, out.ResultLength);
                        line[sizeof(line) - 1] = 0;
                        WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                    }
                }
                break;
            }

            if (out.DataBytesRead == DFTFDC_SECTOR_BYTES) warn512++;
            lastBad = out;

            if (safeDdma && attempt < maxRetries) {
                (VOID)ddma_safe_reset_recal(h, badmap, lba, "failed-attempt");
                Sleep(25);
            } else if ((attempt % 4) == 0 && attempt < maxRetries) {
                ZeroMemory(&fres, sizeof(fres));
                ioctl_simple(h, IOCTL_DFTFDC_RECALIBRATE, NULL, 0, &fres, sizeof(fres), &ret);
                Sleep(50);
            } else {
                Sleep(20);
            }
        }

        if (!got) {
            failed++;
            printf("BAD lba=%lu C/H/S=%lu/%lu/%lu status=0x%08lx data_bytes=%lu flags=0x%08lx result_len=%lu; writing 0xF6 filler\n",
                   lba, lastBad.Cylinder, lastBad.Head, lastBad.Sector, lastBad.Status, lastBad.DataBytesRead, lastBad.DebugFlags, lastBad.ResultLength);

            if (badmap != INVALID_HANDLE_VALUE) {
                _snprintf(line, sizeof(line) - 1,
                          "BAD lba=%lu C/H/S=%lu/%lu/%lu status=0x%08lx data_bytes=%lu last_msr=0x%02lx flags=0x%08lx result_len=%lu result=",
                          lba, lastBad.Cylinder, lastBad.Head, lastBad.Sector, lastBad.Status,
                          lastBad.DataBytesRead, lastBad.LastMsr & 0xffu, lastBad.DebugFlags, lastBad.ResultLength);
                line[sizeof(line) - 1] = 0;
                WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                for (i = 0; i < lastBad.ResultLength && i < DFTFDC_MAX_FDC_RESULT_BYTES; i++) {
                    _snprintf(line, sizeof(line) - 1, "%02x%s", lastBad.Result[i], (i + 1 == lastBad.ResultLength) ? "" : " ");
                    line[sizeof(line) - 1] = 0;
                    WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                }
                _snprintf(line, sizeof(line) - 1, "\r\n");
                WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
            }

            if (!WriteFile(img, filler, DFTFDC_SECTOR_BYTES, &wrote, NULL) || wrote != DFTFDC_SECTOR_BYTES) {
                fprintf(stderr, "WriteFile filler failed at lba=%lu gle=%lu wrote=%lu\n", lba, GetLastError(), wrote);
                if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);
                CloseHandle(img);
                return 1;
            }
        } else {
            if (!WriteFile(img, out.Data, DFTFDC_SECTOR_BYTES, &wrote, NULL) || wrote != DFTFDC_SECTOR_BYTES) {
                fprintf(stderr, "WriteFile image failed at lba=%lu gle=%lu wrote=%lu\n", lba, GetLastError(), wrote);
                if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);
                CloseHandle(img);
                return 1;
            }
        }

        if ((lba % 18) == 17 || lba + 1 == totalSectors) {
            printf("%lu/%lu sectors ok=%lu rejected512=%lu recovered=%lu bad=%lu chrn_mismatch=%lu\r",
                   lba + 1, totalSectors, ok, warn512, recovered, failed, chrnMismatch);
            fflush(stdout);
        }
    }

    CloseHandle(img);
    if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);

    printf("\nDONE wrote %s sectors=%lu bytes=%lu ok=%lu rejected512=%lu recovered=%lu bad=%lu chrn_mismatch=%lu badmap=%s\n",
           argv[2], totalSectors, totalSectors * DFTFDC_SECTOR_BYTES, ok, warn512, recovered, failed, chrnMismatch, badmapPath);
    return failed == 0 ? 0 : 2;
}


static int cmd_dump_image(HANDLE h, int argc, char** argv)
{
    return cmd_dump_image_common(h, argc, argv, DFTFDC_TRANSFER_PIO, "pio", 0);
}

static int cmd_dump_image_ddma(HANDLE h, int argc, char** argv)
{
    return cmd_dump_image_common(h, argc, argv, DFTFDC_TRANSFER_IT8888_DDMA, "ddma", 0);
}

static int cmd_dump_image_ddma_safe(HANDLE h, int argc, char** argv)
{
    return cmd_dump_image_common(h, argc, argv, DFTFDC_TRANSFER_IT8888_DDMA, "ddma-safe", 1);
}

static int cmd_dump_image_verify(HANDLE h, int argc, char** argv)
{
    ULONG geometryId;
    ULONG totalSectors;
    ULONG maxAttempts;
    ULONG lba;
    ULONG attempt;
    ULONG ok;
    ULONG verified;
    ULONG single;
    ULONG recovered;
    ULONG mismatch;
    ULONG bad;
    int rc;
    DFTFDC_MEDIA_GEOMETRY_INFO geom;
    DFTFDC_TRANSFER_MODE_REQUEST tm;
    DFTFDC_FDC_RESULT fres;
    DFTFDC_READ_SECTOR_REQUEST req;
    DFTFDC_READ_SECTOR_RESULT out;
    DFTFDC_READ_SECTOR_RESULT best;
    DFTFDC_READ_SECTOR_RESULT lastBad;
    DWORD ret;
    DWORD wrote;
    DWORD lineWrote;
    HANDLE img;
    HANDLE badmap;
    char badmapPath[MAX_PATH + 64];
    char line[768];
    UCHAR filler[DFTFDC_SECTOR_BYTES];
    int haveBest;
    int haveVerified;
    int sawMismatch;

    if (argc < 3) {
        fprintf(stderr, "dump-image-verify requires <360k|360k-250|1200k> <out.img> [attempts]\n");
        return 1;
    }

    if (!parse_geometry_arg(argv[1], &geometryId, &totalSectors)) return 1;

    maxAttempts = 20;
    if (argc >= 4) {
        maxAttempts = parse_ul(argv[3]);
        if (maxAttempts < 2) maxAttempts = 2;
        if (maxAttempts > 200) maxAttempts = 200;
    }

    printf("verified dump-image %s -> %s\n", argv[1], argv[2]);
    printf("note: reads each sector until two 512-byte reads match; catches silent shifted/corrupt full-length PIO reads.\n");
    printf("verify policy: up to %lu attempts per sector; if only one 512-byte copy is found, it is written but logged as SINGLE.\n", maxAttempts);

    rc = cmd_fdc_init_primary(h);
    if (rc != 0) return rc;

    ZeroMemory(&geom, sizeof(geom));
    geom.GeometryId = geometryId;
    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_GEOMETRY, &geom, sizeof(geom), &geom, sizeof(geom), &ret)) return 1;
    printf("set geometry: %s total_sectors=%lu rate=%lu kbps double_step=%s\n",
           geom.Name, geom.TotalSectors, geom.DataRateKbps, geom.Reserved ? "yes" : "no");
    if (geom.TotalSectors != 0) totalSectors = geom.TotalSectors;

    ZeroMemory(&tm, sizeof(tm));
    tm.TransferMode = DFTFDC_TRANSFER_PIO;
    if (!ioctl_simple(h, IOCTL_DFTFDC_SET_TRANSFER_MODE, &tm, sizeof(tm), NULL, 0, NULL)) return 1;
    printf("set transfer mode: pio\n");

    ZeroMemory(&fres, sizeof(fres));
    if (!ioctl_simple(h, IOCTL_DFTFDC_RESET_FDC, NULL, 0, &fres, sizeof(fres), &ret)) return 1;
    printf("reset status=0x%08lx\n", fres.Status);

    ZeroMemory(&fres, sizeof(fres));
    if (!ioctl_simple(h, IOCTL_DFTFDC_RECALIBRATE, NULL, 0, &fres, sizeof(fres), &ret)) return 1;
    printf("recal status=0x%08lx\n", fres.Status);

    img = CreateFileA(argv[2], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (img == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "CreateFile %s failed: %lu\n", argv[2], GetLastError());
        return 1;
    }

    _snprintf(badmapPath, sizeof(badmapPath) - 1, "%s.verifylog.txt", argv[2]);
    badmapPath[sizeof(badmapPath) - 1] = 0;
    badmap = CreateFileA(badmapPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (badmap != INVALID_HANDLE_VALUE) {
        _snprintf(line, sizeof(line) - 1,
                  "# dftfdcctl dump-image-verify log\r\n# image=%s geometry=%s attempts=%lu\r\n",
                  argv[2], argv[1], maxAttempts);
        line[sizeof(line) - 1] = 0;
        WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
    } else {
        fprintf(stderr, "warning: could not create verify log %s: %lu\n", badmapPath, GetLastError());
    }

    memset(filler, 0xF6, sizeof(filler));
    ok = 0;
    verified = 0;
    single = 0;
    recovered = 0;
    mismatch = 0;
    bad = 0;

    for (lba = 0; lba < totalSectors; lba++) {
        haveBest = 0;
        haveVerified = 0;
        sawMismatch = 0;
        ZeroMemory(&best, sizeof(best));
        ZeroMemory(&lastBad, sizeof(lastBad));

        for (attempt = 1; attempt <= maxAttempts && !haveVerified; attempt++) {
            ZeroMemory(&req, sizeof(req));
            ZeroMemory(&out, sizeof(out));
            req.UseChs = 0;
            req.Lba = lba;

            if (!ioctl_simple(h, IOCTL_DFTFDC_READ_SECTOR, &req, sizeof(req), &out, sizeof(out), &ret)) {
                if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);
                CloseHandle(img);
                return 1;
            }

            if (out.Status == 0 && out.DataBytesRead == DFTFDC_SECTOR_BYTES) {
                if (!haveBest) {
                    best = out;
                    haveBest = 1;
                } else if (memcmp(best.Data, out.Data, DFTFDC_SECTOR_BYTES) == 0) {
                    haveVerified = 1;
                    if (attempt > 2) {
                        recovered++;
                        printf("VERIFY-RECOVER lba=%lu C/H/S=%lu/%lu/%lu attempt=%lu flags=0x%08lx\n",
                               lba, out.Cylinder, out.Head, out.Sector, attempt, out.DebugFlags);
                    }
                } else {
                    sawMismatch = 1;
                    mismatch++;
                    if (badmap != INVALID_HANDLE_VALUE) {
                        _snprintf(line, sizeof(line) - 1,
                                  "MISMATCH lba=%lu C/H/S=%lu/%lu/%lu attempt=%lu first_flags=0x%08lx new_flags=0x%08lx status=0x%08lx\r\n",
                                  lba, out.Cylinder, out.Head, out.Sector, attempt, best.DebugFlags, out.DebugFlags, out.Status);
                        line[sizeof(line) - 1] = 0;
                        WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                    }
                    /* Keep the first full copy and look for a repeat of it. */
                }
            } else {
                lastBad = out;
            }

            if ((attempt % 4) == 0 && attempt < maxAttempts && !haveVerified) {
                ZeroMemory(&fres, sizeof(fres));
                ioctl_simple(h, IOCTL_DFTFDC_RECALIBRATE, NULL, 0, &fres, sizeof(fres), &ret);
                Sleep(50);
            } else if (!haveVerified) {
                Sleep(20);
            }
        }

        if (haveBest) {
            if (haveVerified) {
                ok++;
                verified++;
                if (sawMismatch && badmap != INVALID_HANDLE_VALUE) {
                    _snprintf(line, sizeof(line) - 1,
                              "VERIFIED_AFTER_MISMATCH lba=%lu C/H/S=%lu/%lu/%lu flags=0x%08lx\r\n",
                              lba, best.Cylinder, best.Head, best.Sector, best.DebugFlags);
                    line[sizeof(line) - 1] = 0;
                    WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                }
            } else {
                ok++;
                single++;
                printf("SINGLE lba=%lu C/H/S=%lu/%lu/%lu attempts=%lu flags=0x%08lx; writing only full 512-byte copy\n",
                       lba, best.Cylinder, best.Head, best.Sector, maxAttempts, best.DebugFlags);
                if (badmap != INVALID_HANDLE_VALUE) {
                    _snprintf(line, sizeof(line) - 1,
                              "SINGLE lba=%lu C/H/S=%lu/%lu/%lu attempts=%lu status=0x%08lx flags=0x%08lx data_bytes=%lu result_len=%lu\r\n",
                              lba, best.Cylinder, best.Head, best.Sector, maxAttempts, best.Status, best.DebugFlags, best.DataBytesRead, best.ResultLength);
                    line[sizeof(line) - 1] = 0;
                    WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
                }
            }

            if (!WriteFile(img, best.Data, DFTFDC_SECTOR_BYTES, &wrote, NULL) || wrote != DFTFDC_SECTOR_BYTES) {
                fprintf(stderr, "WriteFile image failed at lba=%lu gle=%lu wrote=%lu\n", lba, GetLastError(), wrote);
                if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);
                CloseHandle(img);
                return 1;
            }
        } else {
            bad++;
            printf("BAD lba=%lu C/H/S=%lu/%lu/%lu status=0x%08lx data_bytes=%lu flags=0x%08lx; writing 0xF6 filler\n",
                   lba, lastBad.Cylinder, lastBad.Head, lastBad.Sector, lastBad.Status, lastBad.DataBytesRead, lastBad.DebugFlags);
            if (badmap != INVALID_HANDLE_VALUE) {
                _snprintf(line, sizeof(line) - 1,
                          "BAD lba=%lu C/H/S=%lu/%lu/%lu status=0x%08lx data_bytes=%lu last_msr=0x%02lx flags=0x%08lx result_len=%lu\r\n",
                          lba, lastBad.Cylinder, lastBad.Head, lastBad.Sector, lastBad.Status,
                          lastBad.DataBytesRead, lastBad.LastMsr & 0xffu, lastBad.DebugFlags, lastBad.ResultLength);
                line[sizeof(line) - 1] = 0;
                WriteFile(badmap, line, (DWORD)strlen(line), &lineWrote, NULL);
            }
            if (!WriteFile(img, filler, DFTFDC_SECTOR_BYTES, &wrote, NULL) || wrote != DFTFDC_SECTOR_BYTES) {
                fprintf(stderr, "WriteFile filler failed at lba=%lu gle=%lu wrote=%lu\n", lba, GetLastError(), wrote);
                if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);
                CloseHandle(img);
                return 1;
            }
        }

        if ((lba % 18) == 17 || lba + 1 == totalSectors) {
            printf("%lu/%lu sectors verified=%lu single=%lu recovered=%lu mismatch=%lu bad=%lu\r",
                   lba + 1, totalSectors, verified, single, recovered, mismatch, bad);
            fflush(stdout);
        }
    }

    CloseHandle(img);
    if (badmap != INVALID_HANDLE_VALUE) CloseHandle(badmap);

    printf("\nDONE wrote %s sectors=%lu bytes=%lu verified=%lu single=%lu recovered=%lu mismatch=%lu bad=%lu log=%s\n",
           argv[2], totalSectors, totalSectors * DFTFDC_SECTOR_BYTES, verified, single, recovered, mismatch, bad, badmapPath);
    return (bad == 0 && single == 0) ? 0 : 2;
}


static int cmd_irq_count(HANDLE h)
{
    DFTFDC_IRQ_COUNT_INFO info;
    DWORD ret;
    ZeroMemory(&info, sizeof(info));
    if (!ioctl_simple(h, IOCTL_DFTFDC_GET_IRQ_COUNT, NULL, 0, &info, sizeof(info), &ret)) return 1;
    printf("irq_count=%lu\n", info.IrqCount);
    return 0;
}

int main(int argc, char** argv)
{
    HANDLE h;
    int rc = 0;
    int argi = 1;
    char** cmdv;
    int cmdc;

    if (argc < 2) {
        usage();
        return 1;
    }

    while (argi < argc) {
        if (_stricmp(argv[argi], "--device") == 0 || _stricmp(argv[argi], "-d") == 0) {
            if (argi + 1 >= argc) {
                fprintf(stderr, "--device requires a path\n");
                return 1;
            }
            if (!set_device_path_from_ansi(argv[argi + 1])) return 1;
            argi += 2;
        } else if (_stricmp(argv[argi], "--index") == 0 || _stricmp(argv[argi], "-i") == 0) {
            if (argi + 1 >= argc) {
                fprintf(stderr, "--index requires a number\n");
                return 1;
            }
            set_device_path_from_index(parse_ul(argv[argi + 1]));
            argi += 2;
        } else {
            break;
        }
    }

    if (argi >= argc) {
        usage();
        return 1;
    }

    cmdv = argv + argi;
    cmdc = argc - argi;

    if (_stricmp(cmdv[0], "list") == 0) {
        return cmd_list();
    }

    h = open_device();
    if (h == INVALID_HANDLE_VALUE) return 1;

    if (_stricmp(cmdv[0], "instance") == 0) rc = cmd_instance(h);
    else if (_stricmp(cmdv[0], "version") == 0) rc = cmd_version(h);
    else if (_stricmp(cmdv[0], "probe-bridge") == 0) rc = cmd_probe_bridge(h);
    else if (_stricmp(cmdv[0], "probe-fdc") == 0) rc = cmd_probe_fdc(h);
    else if (_stricmp(cmdv[0], "scan-fdc") == 0) rc = cmd_scan_fdc(h);
    else if (_stricmp(cmdv[0], "scan-fdc-alias") == 0) rc = cmd_scan_fdc_alias(h);
    else if (_stricmp(cmdv[0], "scan-active") == 0) rc = cmd_scan_active(h);
    else if (_stricmp(cmdv[0], "init-bridge-8000") == 0) rc = cmd_init_bridge_8000(h);
    else if (_stricmp(cmdv[0], "fdc-init-primary") == 0) rc = cmd_fdc_init_primary(h);
    else if (_stricmp(cmdv[0], "set-base") == 0) rc = cmd_set_base(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "enable-fdc-decode") == 0) rc = cmd_enable_decode(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "pci-dump") == 0) rc = cmd_pci_dump(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "cfgread") == 0) rc = cmd_cfgread(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "cfgwrite") == 0) rc = cmd_cfgwrite(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "bridge-iowin") == 0) rc = cmd_bridge_iowin(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "raw-in") == 0) rc = cmd_raw_in(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "raw-in-walk") == 0) rc = cmd_raw_in_walk(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "raw-out") == 0) rc = cmd_raw_out(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "raw-in-range") == 0) rc = cmd_raw_in_range(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "geometry") == 0 && cmdc == 1) rc = cmd_get_geometry(h);
    else if (_stricmp(cmdv[0], "geometry") == 0 && cmdc >= 2) rc = cmd_set_geometry(h, cmdv[1]);
    else if (_stricmp(cmdv[0], "transfer") == 0 && cmdc >= 2) rc = cmd_transfer(h, cmdv[1]);
    else if (_stricmp(cmdv[0], "reset") == 0) rc = cmd_fdc_result(h, IOCTL_DFTFDC_RESET_FDC);
    else if (_stricmp(cmdv[0], "sense") == 0) rc = cmd_fdc_result(h, IOCTL_DFTFDC_SENSE_INTERRUPT);
    else if (_stricmp(cmdv[0], "recal") == 0) rc = cmd_fdc_result(h, IOCTL_DFTFDC_RECALIBRATE);
    else if (_stricmp(cmdv[0], "seek") == 0) rc = cmd_seek(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "read-id") == 0) rc = cmd_fdc_result(h, IOCTL_DFTFDC_READ_ID);
    else if (_stricmp(cmdv[0], "read-sector") == 0) rc = cmd_read_sector(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "dump-image") == 0) rc = cmd_dump_image(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "dump-image-ddma") == 0) rc = cmd_dump_image_ddma(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "dump-image-ddma-safe") == 0) rc = cmd_dump_image_ddma_safe(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "dump-image-verify") == 0) rc = cmd_dump_image_verify(h, cmdc, cmdv);
    else if (_stricmp(cmdv[0], "irq-count") == 0) rc = cmd_irq_count(h);
    else {
        usage();
        rc = 1;
    }

    CloseHandle(h);
    return rc;
}

#pragma once

/*
 * Shared user/kernel ABI for the pass-1 DFT 5.25" floppy diagnostic driver.
 */

#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif

#define DFTFDC_ABI_VERSION      0x00010000u
#define DFTFDC_VERSION_MAJOR    0u
#define DFTFDC_VERSION_MINOR    1u
#define DFTFDC_VERSION_PATCH    17u
#define DFTFDC_VERSION_BUILD    18u

#define DFTFDC_DEVICE_TYPE      0x8337u
#define DFTFDC_IOCTL(_index_)   CTL_CODE(DFTFDC_DEVICE_TYPE, (_index_), METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_DFTFDC_GET_VERSION      DFTFDC_IOCTL(0x800)
#define IOCTL_DFTFDC_PROBE_BRIDGE     DFTFDC_IOCTL(0x801)
#define IOCTL_DFTFDC_PROBE_FDC        DFTFDC_IOCTL(0x802)
#define IOCTL_DFTFDC_RESET_FDC        DFTFDC_IOCTL(0x803)
#define IOCTL_DFTFDC_RECALIBRATE      DFTFDC_IOCTL(0x804)
#define IOCTL_DFTFDC_SEEK             DFTFDC_IOCTL(0x805)
#define IOCTL_DFTFDC_READ_ID          DFTFDC_IOCTL(0x806)
#define IOCTL_DFTFDC_READ_SECTOR      DFTFDC_IOCTL(0x807)
#define IOCTL_DFTFDC_SET_GEOMETRY     DFTFDC_IOCTL(0x808)
#define IOCTL_DFTFDC_GET_GEOMETRY     DFTFDC_IOCTL(0x809)
#define IOCTL_DFTFDC_GET_IRQ_COUNT    DFTFDC_IOCTL(0x80A)
#define IOCTL_DFTFDC_SET_TRANSFER_MODE DFTFDC_IOCTL(0x80B)
#define IOCTL_DFTFDC_SET_FDC_BASE       DFTFDC_IOCTL(0x80C)
#define IOCTL_DFTFDC_RAW_PORT_READ      DFTFDC_IOCTL(0x80D)
#define IOCTL_DFTFDC_RAW_PORT_WRITE     DFTFDC_IOCTL(0x80E)
#define IOCTL_DFTFDC_RAW_PORT_RANGE     DFTFDC_IOCTL(0x80F)
#define IOCTL_DFTFDC_ENABLE_FDC_DECODE  DFTFDC_IOCTL(0x810)
#define IOCTL_DFTFDC_GET_INSTANCE_INFO  DFTFDC_IOCTL(0x811)
#define IOCTL_DFTFDC_PCI_CONFIG_DUMP    DFTFDC_IOCTL(0x812)
#define IOCTL_DFTFDC_PCI_CONFIG_READ     DFTFDC_IOCTL(0x813)
#define IOCTL_DFTFDC_PCI_CONFIG_WRITE    DFTFDC_IOCTL(0x814)
#define IOCTL_DFTFDC_BRIDGE_IOWIN        DFTFDC_IOCTL(0x815)
#define IOCTL_DFTFDC_SENSE_INTERRUPT     DFTFDC_IOCTL(0x816)

#define DFTFDC_USER_DEVICE_PATH_A "\\\\.\\DftFdc0"
#define DFTFDC_USER_DEVICE_PATH_W L"\\\\.\\DftFdc0"
#define DFTFDC_USER_DEVICE_PREFIX_A "\\\\.\\DftFdc"
#define DFTFDC_USER_DEVICE_PREFIX_W L"\\\\.\\DftFdc"

#define DFTFDC_MAX_FDC_RESULT_BYTES 16u
#define DFTFDC_SECTOR_BYTES         512u
#define DFTFDC_MAX_PORT_RANGE_BYTES  32u
#define DFTFDC_MAX_PCI_CONFIG_BYTES  256u

#define DFTFDC_READDBG_SHORT_DATA       0x00000001u
#define DFTFDC_READDBG_RESULT_SHORT     0x00000002u
#define DFTFDC_READDBG_BAD_FDC_STATUS   0x00000004u
#define DFTFDC_READDBG_PIO_TIMEOUT      0x00000008u
#define DFTFDC_READDBG_TAIL_ACCEPTED    0x00000010u
#define DFTFDC_READDBG_EOC_ACCEPTED     0x00000020u
#define DFTFDC_READDBG_FULL_DATA_ACCEPTED 0x00000040u
#define DFTFDC_READDBG_DOUBLE_STEP_SEEK   0x00000080u
#define DFTFDC_READDBG_DDMA_PATH          0x00000100u
#define DFTFDC_READDBG_CHRN_MISMATCH      0x00000200u
/* Pass 1.16 additions */
#define DFTFDC_READDBG_NDM_EARLY_END      0x00000400u  /* PIO: MSR.NDM dropped before 512 data bytes (FDC aborted) */
#define DFTFDC_READDBG_DDMA_COUNT_RESIDUAL 0x00000800u /* DDMA: IT8888 current count did not reach terminal (0xFFFF) */
#define DFTFDC_READDBG_DDMA_NO_TC         0x00001000u  /* DDMA: IT8888 status register did not report TC for ch2 */
#define DFTFDC_READDBG_DDMA_CFG_MISMATCH  0x00002000u  /* DDMA: Cfg 44h read-back differs from what was written */

#define DFTFDC_GEOMETRY_360K        1u
#define DFTFDC_GEOMETRY_1200K       2u
#define DFTFDC_GEOMETRY_360K_250    3u  /* pass 1.17: 360K/DD media, 250 kbps (300 RPM spindle / LG-jumper drives) */

#define DFTFDC_TRANSFER_PIO         0u
#define DFTFDC_TRANSFER_IT8888_DDMA 1u

#define DFTFDC_FDC_BASE_PRIMARY      0x03F0u
#define DFTFDC_FDC_BASE_SECONDARY    0x0370u
#define DFTFDC_FDC_ALIAS_PRIMARY     0x83F0u
#define DFTFDC_FDC_ALIAS_SECONDARY   0x8370u

#define DFTFDC_DECODE_PRIMARY        1u
#define DFTFDC_DECODE_SECONDARY      2u
#define DFTFDC_DECODE_BOTH           3u
#define DFTFDC_DECODE_PRIMARY_ALIAS  4u
#define DFTFDC_DECODE_SECONDARY_ALIAS 5u
#define DFTFDC_DECODE_BOTH_ALIAS     6u

#define DFTFDC_DECODE_FLAG_ALIAS_ENABLE 0x00000001u
#define DFTFDC_DECODE_FLAG_USE_ALT_ACCESS_BASE 0x00000002u


typedef struct _DFTFDC_INSTANCE_INFO {
    ULONG InstanceId;
    WCHAR NtDeviceName[64];
    WCHAR DosDeviceName[64];
    /* pass 1.17: PCI location so two IT8888 bridges can be told apart from user mode */
    ULONG PciBusNumber;      /* 0xFFFFFFFF if unknown */
    ULONG PciDevice;         /* 0xFFFFFFFF if unknown */
    ULONG PciFunction;       /* 0xFFFFFFFF if unknown */
    ULONG Reserved;
} DFTFDC_INSTANCE_INFO, *PDFTFDC_INSTANCE_INFO;

typedef struct _DFTFDC_VERSION_INFO {
    ULONG AbiVersion;
    ULONG Major;
    ULONG Minor;
    ULONG Patch;
    ULONG Build;
    CHAR  Name[32];
} DFTFDC_VERSION_INFO, *PDFTFDC_VERSION_INFO;

typedef struct _DFTFDC_BRIDGE_INFO {
    ULONG Status;
    USHORT VendorId;
    USHORT DeviceId;
    UCHAR RevisionId;
    UCHAR HeaderType;
    UCHAR ClassCode;
    UCHAR SubClass;
    UCHAR ProgIf;
    ULONG CommandStatus;
    ULONG BusInterfaceValid;
} DFTFDC_BRIDGE_INFO, *PDFTFDC_BRIDGE_INFO;

typedef struct _DFTFDC_FDC_PROBE_INFO {
    ULONG Status;
    USHORT BasePort;
    UCHAR MainStatus;
    UCHAR DigitalInput;
    UCHAR TransferMode;
    ULONG IrqCount;
} DFTFDC_FDC_PROBE_INFO, *PDFTFDC_FDC_PROBE_INFO;

typedef struct _DFTFDC_MEDIA_GEOMETRY_INFO {
    ULONG GeometryId;
    ULONG Cylinders;
    ULONG Heads;
    ULONG SectorsPerTrack;
    ULONG BytesPerSector;
    ULONG TotalSectors;
    ULONG DataRateKbps;
    UCHAR GapLength;
    UCHAR FormatGapLength;
    UCHAR RateSelect;
    UCHAR Reserved;
    CHAR Name[16];
} DFTFDC_MEDIA_GEOMETRY_INFO, *PDFTFDC_MEDIA_GEOMETRY_INFO;

typedef struct _DFTFDC_SEEK_REQUEST {
    ULONG Cylinder;
    ULONG Head;
} DFTFDC_SEEK_REQUEST, *PDFTFDC_SEEK_REQUEST;

typedef struct _DFTFDC_TRANSFER_MODE_REQUEST {
    ULONG TransferMode;
} DFTFDC_TRANSFER_MODE_REQUEST, *PDFTFDC_TRANSFER_MODE_REQUEST;

typedef struct _DFTFDC_FDC_RESULT {
    ULONG Status;
    ULONG ResultLength;
    UCHAR Result[DFTFDC_MAX_FDC_RESULT_BYTES];
} DFTFDC_FDC_RESULT, *PDFTFDC_FDC_RESULT;

typedef struct _DFTFDC_READ_SECTOR_REQUEST {
    ULONG UseChs;
    ULONG Lba;
    ULONG Cylinder;
    ULONG Head;
    ULONG Sector;      /* 1-based sector number when UseChs != 0 */
} DFTFDC_READ_SECTOR_REQUEST, *PDFTFDC_READ_SECTOR_REQUEST;

typedef struct _DFTFDC_READ_SECTOR_RESULT {
    ULONG Status;
    ULONG GeometryId;
    ULONG Lba;
    ULONG Cylinder;
    ULONG Head;
    ULONG Sector;
    ULONG DataBytesRead;
    ULONG LastMsr;
    ULONG DebugFlags;
    ULONG ResultLength;
    UCHAR Result[DFTFDC_MAX_FDC_RESULT_BYTES];
    UCHAR Data[DFTFDC_SECTOR_BYTES];
} DFTFDC_READ_SECTOR_RESULT, *PDFTFDC_READ_SECTOR_RESULT;

typedef struct _DFTFDC_IRQ_COUNT_INFO {
    ULONG IrqCount;
} DFTFDC_IRQ_COUNT_INFO, *PDFTFDC_IRQ_COUNT_INFO;

typedef struct _DFTFDC_SET_FDC_BASE_REQUEST {
    USHORT BasePort;
    USHORT Reserved;
} DFTFDC_SET_FDC_BASE_REQUEST, *PDFTFDC_SET_FDC_BASE_REQUEST;

typedef struct _DFTFDC_RAW_PORT_REQUEST {
    USHORT Port;
    UCHAR Value;
    UCHAR Reserved;
} DFTFDC_RAW_PORT_REQUEST, *PDFTFDC_RAW_PORT_REQUEST;

typedef struct _DFTFDC_RAW_PORT_RESULT {
    ULONG Status;
    USHORT Port;
    UCHAR Value;
    UCHAR Reserved;
} DFTFDC_RAW_PORT_RESULT, *PDFTFDC_RAW_PORT_RESULT;

typedef struct _DFTFDC_PORT_RANGE_REQUEST {
    USHORT BasePort;
    USHORT Length;
} DFTFDC_PORT_RANGE_REQUEST, *PDFTFDC_PORT_RANGE_REQUEST;

typedef struct _DFTFDC_PORT_RANGE_RESULT {
    ULONG Status;
    USHORT BasePort;
    USHORT Length;
    UCHAR Values[DFTFDC_MAX_PORT_RANGE_BYTES];
} DFTFDC_PORT_RANGE_RESULT, *PDFTFDC_PORT_RANGE_RESULT;

typedef struct _DFTFDC_ENABLE_FDC_DECODE_REQUEST {
    ULONG DecodeTarget;
    ULONG Flags;
} DFTFDC_ENABLE_FDC_DECODE_REQUEST, *PDFTFDC_ENABLE_FDC_DECODE_REQUEST;

typedef struct _DFTFDC_ENABLE_FDC_DECODE_RESULT {
    ULONG Status;
    ULONG DecodeTarget;
    USHORT ActiveBasePort;       /* CPU-side port base the driver will use now */
    USHORT DecodeBasePort;       /* low legacy base programmed into IT8888 window */
    ULONG Flags;
    ULONG PciCommandBefore;
    ULONG PciCommandAfter;
    ULONG IoSpace0Before;
    ULONG IoSpace0After;
    ULONG IoSpace1Before;
    ULONG IoSpace1After;
    UCHAR PrimaryPorts[8];
    UCHAR SecondaryPorts[8];
    UCHAR PrimaryAliasPorts[8];
    UCHAR SecondaryAliasPorts[8];
} DFTFDC_ENABLE_FDC_DECODE_RESULT, *PDFTFDC_ENABLE_FDC_DECODE_RESULT;

typedef struct _DFTFDC_PCI_CONFIG_DUMP_REQUEST {
    ULONG Offset;
    ULONG Length;
} DFTFDC_PCI_CONFIG_DUMP_REQUEST, *PDFTFDC_PCI_CONFIG_DUMP_REQUEST;

typedef struct _DFTFDC_PCI_CONFIG_DUMP_RESULT {
    ULONG Status;
    ULONG Offset;
    ULONG Length;
    UCHAR Data[DFTFDC_MAX_PCI_CONFIG_BYTES];
} DFTFDC_PCI_CONFIG_DUMP_RESULT, *PDFTFDC_PCI_CONFIG_DUMP_RESULT;


typedef struct _DFTFDC_PCI_CONFIG_RW_REQUEST {
    ULONG Offset;
    ULONG Width;   /* 1, 2, or 4 */
    ULONG Value;
} DFTFDC_PCI_CONFIG_RW_REQUEST, *PDFTFDC_PCI_CONFIG_RW_REQUEST;

typedef struct _DFTFDC_PCI_CONFIG_RW_RESULT {
    ULONG Status;
    ULONG Offset;
    ULONG Width;
    ULONG ValueBefore;
    ULONG ValueAfter;
} DFTFDC_PCI_CONFIG_RW_RESULT, *PDFTFDC_PCI_CONFIG_RW_RESULT;

typedef struct _DFTFDC_BRIDGE_IOWIN_REQUEST {
    ULONG Bus;
    ULONG Device;
    ULONG Function;
    ULONG IoStart;
    ULONG IoEnd;
} DFTFDC_BRIDGE_IOWIN_REQUEST, *PDFTFDC_BRIDGE_IOWIN_REQUEST;

typedef struct _DFTFDC_BRIDGE_IOWIN_RESULT {
    ULONG Status;
    ULONG Bus;
    ULONG Device;
    ULONG Function;
    ULONG IoStart;
    ULONG IoEnd;
    ULONG CommandBefore;
    ULONG CommandAfter;
    ULONG IoBaseBefore;
    ULONG IoLimitBefore;
    ULONG IoBaseUpperBefore;
    ULONG IoLimitUpperBefore;
    ULONG IoBaseAfter;
    ULONG IoLimitAfter;
    ULONG IoBaseUpperAfter;
    ULONG IoLimitUpperAfter;
} DFTFDC_BRIDGE_IOWIN_RESULT, *PDFTFDC_BRIDGE_IOWIN_RESULT;


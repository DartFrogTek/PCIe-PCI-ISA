/*
 * isa8888_bridge - emulator-agnostic core that lets a DOS emulator talk to a
 * real ISA card behind the ISA8888 (IT8888) bridge through the it8888vdma
 * Windows driver.
 *
 * The core is plain C99, single threaded, and knows nothing about DOSBox or
 * Windows.  It is driven from the emulator thread through three entry points
 * (io_read / io_write / tick) plus the 8237 mask notifications, and it reaches
 * the outside world through two small tables of callbacks:
 *
 *   isa8888_backend  - the real hardware (DeviceIoControl on \\.\IT8888VDMA)
 *   isa8888_host     - the emulator (guest RAM, emulated 8237, emulated PIC)
 *
 * See ../README.md for the design and the bring-up rules it enforces.
 */
#ifndef ISA8888_BRIDGE_H
#define ISA8888_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ISA8888_MAX_RANGES 16
#define ISA8888_DMA_MAX 65536u
/* Real ports of the IT8888's DDMA slave registers after the driver's init. */
#define ISA8888_DDMA_REG_FIRST 0x8380u
#define ISA8888_DDMA_REG_LAST 0x83FFu

enum isa8888_card {
  ISA8888_CARD_GENERIC = 0, /* port passthrough only */
  ISA8888_CARD_GUS = 1,     /* GF1: DMA sample upload, IRQ from status port */
  ISA8888_CARD_SB = 2       /* Sound Blaster DSP: 8-bit DMA playback */
};

enum isa8888_log_level {
  ISA8888_LOG_ERROR = 0,
  ISA8888_LOG_WARN = 1,
  ISA8888_LOG_INFO = 2,
  ISA8888_LOG_DEBUG = 3,
  ISA8888_LOG_STATS = 4  /* frequent per-transfer numbers: trace only, no disk commit */
};

/* One guest port range and the host port its first port maps to. */
typedef struct isa8888_port_range {
  uint16_t guest_first;
  uint16_t guest_last;
  uint16_t host_first;
} isa8888_port_range;

typedef struct isa8888_config {
  int card; /* enum isa8888_card */
  uint16_t base; /* guest base port of the card (0x240 GUS, 0x220 SB) */
  int irq;       /* guest IRQ to raise, -1 = none */
  int dma;       /* guest/real 8-bit DMA channel (1 or 3), -1 = none */

  isa8888_port_range ranges[ISA8888_MAX_RANGES];
  int n_ranges;

  /* GUS upload: the proven "arm, kick, wait, finish" sequence, run to
     completion inside the kick write with no other bridge access. */
  uint32_t ddma_rate;        /* DDMA bytes/s; the first TC poll waits for the
                                transfer to end at this rate, so keep it at or
                                above the real rate (0 = 120000) */
  uint32_t dma_settle_ms;    /* least wait before the first TC poll (0 = 1) */
  uint32_t dma_poll_ms;      /* TC poll interval (0 = 1) */
  uint32_t dma_min_gap_ms;   /* least host time from a finish to the next arm (0 = 2) */
  uint32_t dma_max_uploads;  /* GUS: stop arming after this many uploads (0 = no limit) */
  uint32_t dma_timeout_ms;   /* give up waiting for TC (0 = 3000) */

  /* GUS: read the IRQ status port once every this many ticks (1 tick = 1 ms
     of emulated time).  Every read is a driver round trip, so polling every
     tick can eat the emulator's whole time slice (0 = 2). */
  uint32_t status_poll_ticks;

  /* GUS: send the guest's IRQ/DMA latch writes (base+0Bh) to the card.  Off:
     the card keeps its own IRQ/DMA setup, as in the proven tests. */
  int gus_pass_latches;
  /* GUS: send the guest's DMA kick unchanged.  Off: rate bits and DMA IRQ
     enable are cleared on the card, as in the proven 01h kick. */
  int gus_raw_kick;
  /* GUS DMA uploads: 0 = PIO (the CPU writes DRAM byte by byte, no DDMA;
     default), 1 = DDMA (locked the PC at Doom's upload rate on 2026-12-11). */
  int gus_upload_ddma;
  /* GUS PIO: set the DRAM address with one 16-bit write to base+104h (the
     IT8888 splits it into 104h then 105h for the 8-bit card) instead of two
     byte writes.  Needs backend port_write16.  Default on for GUS (proven on
     hardware 2026-12-11). */
  int gus_pio_word;
  /* GUS PIO: one 32-bit write to base+104h per byte: 104h address low, 105h
     address high (executes 43h), 106h filler 0 (no GF1 write port), 107h data.
     One PCI I/O transaction per byte instead of two.  Needs batches or backend
     port_write32.  Default on for GUS (io-timing check 2026-12-11: 9.5 us per
     byte instead of 15). */
  int gus_pio_dword;
  /* Trace every guest IRQ raise/lower with the 2x6 status, reads of reg 8Fh
     and timer control writes (trace file only, not committed per line). */
  int gus_irq_trace;
  /* GUS PIO: 1 = write every byte (no skipping of bytes the card already
     holds); 1 = read back first/middle/last byte of each upload <= 512. */
  /* GUS: minimum real time (us) after a guest write that executes a voice
     register (00h-0Dh, at base+105h) before the next guest write to
     base+102h..105h.  The PicoGUS misses voice stops written in a burst
     (2026-12-11, attract-mode drone).  0 = off; DOSBox-X default 50 (100 and 50 both proven drone-free). */
  uint32_t gus_reg_gap_us;
  uint32_t gus_watch_ms;   /* GUS: sample rollover voice positions every this many ms (0 = off) */
  /* GUS PIO uploads in batches of port writes (one driver call per batch)
     when the backend has port_batch.  1 = off (gus batch = off). */
  int gus_batch_off;
  int gus_pio_noskip;
  int gus_pio_verify;

  /* SB streaming */
  uint32_t sb_run_max;       /* max bytes per DDMA arm in auto-init (0 = 32768) */
  uint32_t sb_slack;         /* spare bytes armed past the run (0 = 2048) */
  uint32_t sb_single_guard_us; /* wait past predicted end of a single-cycle
                                  block before finishing (0 = 3000) */
  /* SB session ring (2026-12-13, bridge option (a)): the IT8888 channel is
     armed ONCE per session as an 8237 auto-init ring over a fixed host
     buffer, right after the guest's first 40h xx (time constant) has reached
     the card - the point every proven run armed at - and stays armed until
     the emulator lets go of the card.  No DDMA call (config cycle or DDMA
     window access) happens between that arm and the exit finish; the card's
     8-bit DMA is fed by writing the guest's stream into the host ring ahead
     of the card.  A guest that starts playback without a 40h first gets the
     arm at its start command instead ("late arm").  Needs the backend's
     ddma_arm_ring.  0 = segments (finish + arm per segment, behind the
     gates). */
  int sb_ring;
  /* Session ring: guest IRQs from time only.  0 (default): the card's own
     block IRQ, read from mixer 82h bit 0 near each expected block end
     (the guest's mixer index is put back), with time as the fall-back. */
  int sb_irq_time;
  /* Session ring: host ring length in bytes (0 = 32768; at most the host
     DMA buffer).  Independent of the guest's block size. */
  uint32_t sb_ring_len;
  /* Rule 6 (2026-12-13): off-bus wait after the guard read of base+0Ch before
     a DDMA call.  Every clean read-then-config on hardware had 12-20 ms there;
     a guard read 4.5 ms before a config cycle did not stop the wedge.  Each
     DDMA arm/finish after a card write pays it (segments mode arms often, the
     ring once).  0 = default 10000 us; set ISA8888_SB_GUARD_GAP_NONE for none. */
  uint32_t sb_guard_gap_us;
#define ISA8888_SB_GUARD_GAP_NONE 0xFFFFFFFFu
  /* Stop at the first card port access that takes this long (us): finish
     any DDMA channel, then no more card access (the guest reads FFh, hears
     silence).  The IT8888 retrying a cycle is how both 2026-12-12 freezes
     began.  0 = off.  Default 20000 for sb, 0 for gus and generic. */
  uint32_t slow_stop_us;
  /* sb ring, auto-init: the guest's data reaches the card this many us after
     the guest's 8237 position says (0 = none) */
  uint32_t sb_lag_us;
  /* sb ring: the bridge acknowledges the card's block IRQ itself (2xEh read)
     the moment it sees mixer 82h bit 0; the game's own 2xEh reads during a
     transfer are answered here (7Fh, no card access) unless it is waiting
     for a DSP reply.  For a card that holds its next block until the ack
     (a guess from the 21:50 run: 72 card IRQs/s instead of 87).  0 = off. */
  uint32_t sb_self_ack;
} isa8888_config;

/* Emulated 8237 channel as the core needs to see it (8-bit channels). */
typedef struct isa8888_dma_state {
  uint32_t page_base;  /* physical address of the 64 KB page */
  uint16_t base_addr;
  uint16_t cur_addr;
  uint16_t base_count; /* programmed count (bytes - 1) */
  uint16_t cur_count;  /* remaining count (bytes - 1) */
  uint8_t masked;
  uint8_t autoinit;
  uint8_t decrement;   /* address decrement mode (not supported for DDMA) */
  uint8_t dir;         /* 0 verify, 1 ISA->RAM (8237 "write"), 2 RAM->ISA ("read") */
  uint8_t tc;          /* terminal count status bit */
  uint8_t is16;
} isa8888_dma_state;

/* One port write in a batch (host port numbers). */
typedef struct isa8888_port_op {
  uint16_t port;
  uint8_t width; /* 1, 2 or 4 */
  uint8_t reserved;
  uint32_t value;
} isa8888_port_op;
#define ISA8888_BATCH_MAX 4096u

/* Real hardware.  Every function returns 0 on success. */
typedef struct isa8888_backend {
  void *ctx;
  int (*port_read)(void *ctx, uint16_t port, uint8_t *val);
  int (*port_write)(void *ctx, uint16_t port, uint8_t val);
  /* Optional: one 16-bit I/O write (low byte to port, high to port+1). */
  int (*port_write16)(void *ctx, uint16_t port, uint16_t val);
  /* Optional: one 32-bit I/O write (bytes to port..port+3, low first). */
  int (*port_write32)(void *ctx, uint16_t port, uint32_t val);
  /* Size of the <16 MB host DMA buffer (allocates it if needed), 0 = none. */
  uint32_t (*dma_buf_size)(void *ctx);
  int (*dma_write)(void *ctx, uint32_t off, const uint8_t *data, uint32_t n);
  /* Program + unmask a RAM->ISA DDMA transfer of `count` bytes from buffer
     offset 0.  `deadline_us` (0 = none) is a watchdog: if the core has not
     called ddma_finish by then the backend must finish on its own. */
  int (*ddma_arm_start)(void *ctx, unsigned ch, uint32_t count,
                        uint64_t deadline_us);
  /* Mask + master clear (posted writes only).  *gone = 1 if the IT8888 did
     not answer afterwards; the bridge must then stop touching it. */
  int (*ddma_finish)(void *ctx, int *gone);
  /* Optional: what the driver reported at the last finish (config-read
     retries, cfg 54h retry/discard overflow bits, cfg 04h). */
  void (*finish_info)(void *ctx, uint32_t *retries, uint32_t *cfg54,
                      uint32_t *cmdstat);
  uint64_t (*now_us)(void *ctx);
  void (*sleep_ms)(void *ctx, uint32_t ms);
  /* Optional: wait this many microseconds exactly (busy wait). */
  void (*spin_us)(void *ctx, uint32_t us);
  /* Optional: n (<= ISA8888_BATCH_MAX) port writes in order, in one driver
     call (it8888vdma IOCTL_IT8888_PORT_BATCH).  NULL when the driver lacks it. */
  int (*port_batch)(void *ctx, const isa8888_port_op *ops, unsigned n);
  /* Optional: program + unmask a RAM->ISA DDMA transfer of `count` bytes
     from buffer offset 0 with 8237 auto-initialize: at terminal count the
     channel reloads address and count and keeps serving DREQ until
     ddma_finish.  No watchdog deadline (a stalled emulator leaves the card
     looping the buffer, which is not the single-cycle TC hazard). */
  int (*ddma_arm_ring)(void *ctx, unsigned ch, uint32_t count);
  /* Optional: after a slow card access, refuse every later driver call
     (port, DDMA, config, the close's finish and guard read).  Host-memory
     calls made before it still went through. */
  void (*stop_all)(void *ctx);
} isa8888_backend;

/* The emulator. */
typedef struct isa8888_host {
  void *ctx;
  void (*raise_irq)(void *ctx, unsigned irq);
  void (*lower_irq)(void *ctx, unsigned irq);
  int (*dma_get)(void *ctx, unsigned ch, isa8888_dma_state *st);
  /* Write back cur_addr, cur_count, tc and masked. */
  void (*dma_set)(void *ctx, unsigned ch, const isa8888_dma_state *st);
  void (*mem_read)(void *ctx, uint32_t phys, uint8_t *dst, uint32_t n);
  void (*log)(void *ctx, int level, const char *msg);
} isa8888_host;

typedef struct isa8888_stats {
  uint64_t port_reads, port_writes;
  uint32_t ddma_arms, ddma_finishes;
  uint32_t ddma_timeouts;  /* armed uploads that ended without TC */
  uint32_t ddma_fallbacks; /* switches from DDMA to PIO uploads after a failure */
  uint32_t gus_skips;      /* GUS DMA requests not run (limit, bad 8237 state, ...): guest gets TC without data */
  uint32_t irqs_raised;    /* IRQs raised to the guest (polled card status and bridge latches) */
  uint32_t irq_polls;      /* GUS: extra status polls (gus irq poll us) */
  uint32_t watch_samples;  /* GUS voice watch: positions read */
  uint32_t watch_escapes;  /* GUS voice watch: a rollover voice over 1 KB past its end */
  uint32_t dram_pokes;     /* GUS: guest DRAM pokes (3x7 writes) */
  uint32_t dram_reads;     /* GUS: guest DRAM peeks (3x7 reads) */
  uint32_t dram_reads_known;     /* of those, at bytes the guest had poked or uploaded */
  uint32_t dram_read_mismatches; /* of those, the card gave a different value */
  uint64_t dma_bytes;
  uint32_t pio_uploads;   /* GUS uploads done by PIO */
  uint64_t pio_bytes;     /* bytes the guest uploaded */
  uint64_t pio_written;   /* of those, bytes actually written (changed) */
  uint32_t pio_verify_bad; /* gus pio verify mismatches */
  uint32_t batches;       /* port batches sent */
  uint64_t batch_ops;     /* port writes in them */
  uint64_t batch_us;      /* time in the batch calls */
  uint32_t gap_waits;     /* gus reg write gap: waits */
  uint64_t gap_us;        /* and microseconds waited */
  uint64_t io_us_total;  /* wall time spent in backend port reads/writes */
  uint32_t io_us_max;    /* slowest single port access */
  uint32_t sb_ring_arms;  /* SB session rings armed (sb ring) */
  uint32_t sb_ring_writes; /* host ring writes (guest data / silence fed ahead of the card) */
  uint32_t sb_late_arms;  /* session ring armed at a start command (no 40h before it) */
  uint32_t sb_irq_card;   /* guest IRQs from the card's block IRQ (mixer 82h) */
  uint32_t sb_irq_timed;  /* guest IRQs from time (no card IRQ seen in time) */
  uint32_t sb_mixer_polls; /* mixer 82h reads by the bridge */
  uint32_t sb_self_acks;   /* sb_self_ack: card IRQs the bridge acknowledged */
  uint32_t sb_guest_acks_local; /* sb_self_ack: game 2xEh reads answered without the card */
  /* Card writes while the card is in a DMA transfer (2026-12-13: a mixer
     index write during DMA wedged the bus in the 23:33 irqtime run). */
  uint32_t sb_bridge_writes_dma; /* by the bridge on its own: must be 0 */
  uint32_t sb_guest_writes_dma;  /* the game's own (forwarded), incl. its mixer index put back for it */
  uint32_t sb_exit_writes_dma;   /* the bridge's stop at exit (DAh, or a DSP reset) */
  uint32_t sb_irq_late;     /* card IRQs first seen more than the poll window after the clock's block end */
  int32_t sb_irq_err_min, sb_irq_err_max; /* clock estimate minus the block end, bytes, at each card IRQ */
  uint32_t sb_irq_merged;   /* card block ends found merged into one mixer IRQ (emulator stall) */
  uint32_t sb_mixer_skipped;     /* mixer polls not made: the card's index was not 82h during DMA */
  uint32_t sb_ring_ddma_late; /* DDMA calls after the session arm other than the exit finish (must stay 0) */
  uint32_t sb_ses_starts;  /* session ring: guest transfers started */
  uint32_t slow_stops;    /* slow card access: bridge stopped with no reset and no finish */
  uint32_t sb_holds;      /* card's channel kept live on silence (guest masked) */
  uint32_t sb_card_stops; /* bridge's own DSP reset before a finish (exit, slow stop) */
  uint32_t sb_guard_reads;  /* rule 6: reads of base+0Ch between a card write and a DDMA call */
  uint32_t sb_guard_blocks; /* rule 6: guard read failed or slow: DDMA calls stopped */
  uint64_t sb_guard_wait_us; /* rule 6: off-bus waits after the guard reads */
} isa8888_stats;

typedef struct isa8888_bridge isa8888_bridge;

/* Fill a config with defaults for a card profile (no ranges). */
void isa8888_config_defaults(isa8888_config *cfg, int card);
/* Add guest ports [first,last] mapped to host ports starting at host_first. */
int isa8888_config_add_range(isa8888_config *cfg, uint16_t first, uint16_t last,
                             uint16_t host_first);
/* Parse "220-22f,388-38b:8788,1d0" (hex) and add each range.  A range is
   placed at guest+alias, or at an explicit real port given after ':' (the
   first guest port of the range maps to it).  Real ports 8380-83FF are the
   IT8888's own DDMA registers; isa8888_create refuses any range that lands
   there. */
int isa8888_config_parse_ports(isa8888_config *cfg, const char *spec,
                               uint16_t alias);

isa8888_bridge *isa8888_create(const isa8888_config *cfg,
                               const isa8888_backend *be,
                               const isa8888_host *host);
void isa8888_destroy(isa8888_bridge *br);

/* Does the bridge own this guest port? */
int isa8888_owns_port(const isa8888_bridge *br, uint16_t port);

uint8_t isa8888_io_read(isa8888_bridge *br, uint16_t port);
void isa8888_io_write(isa8888_bridge *br, uint16_t port, uint8_t val);

/* Emulated 8237 mask bit of the configured channel changed. */
void isa8888_dma_mask_event(isa8888_bridge *br, unsigned ch, int masked);

/* Call about once per emulated millisecond. */
void isa8888_tick(isa8888_bridge *br);
/* GUS: one extra card IRQ status poll (call it between ticks for a faster
   wave IRQ; the host decides how often). */
void isa8888_poll_irq(isa8888_bridge *br);

/* Stop everything now (emulator reset, pause or exit). */
void isa8888_quiesce(isa8888_bridge *br);

/* 1 once the IT8888 stopped answering; all I/O is refused from then on. */
int isa8888_is_dead(const isa8888_bridge *br);
/* sb ring: bytes the card runs behind the guest's 8237 view in the current
   auto-init transfer (cfg.sb_lag_us); 0 otherwise. */
uint32_t isa8888_sb_ring_lag(const isa8888_bridge *br);
/* sb ring debugging: the session state as text. */
void isa8888_sb_ring_debug(isa8888_bridge *br, char *buf, unsigned n);
void isa8888_get_stats(const isa8888_bridge *br, isa8888_stats *out);
/* 1 while GUS uploads go by DDMA (0 after a refusal at start or a fallback). */
int isa8888_gus_uploads_ddma(const isa8888_bridge *br);

#ifdef __cplusplus
}
#endif
#endif

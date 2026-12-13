#ifndef ISA8888_BACKEND_SIM_H
#define ISA8888_BACKEND_SIM_H
/* A simulated card behind the bridge's backend interface: no driver is
   opened and no port is touched.  For running a game through the real
   bridge code with no hardware (DOSBox-X: isa8888 backend=sim).

   SB only: DSP 2.01 subset (reset/AAh, E1h version, E0h, 40h, 48h, 14h,
   1Ch, 90h/91h, D0h, D4h, DAh, D1h/D3h, F2h, 10h), mixer index/data with
   82h bit 0 = the 8-bit IRQ, 2xEh read acknowledges.  The card takes bytes
   from the host DMA buffer at the DSP rate on the real clock, skewed by
   `ppm` (the 21:16 card measured -932), only while a DDMA channel is armed
   (auto-init ring or single cycle).  Optionally writes what it played to a
   WAV file, and compares each byte with what a real SB + 8237 would have
   fetched from guest memory at that moment (the oracle). */
#include "isa8888_bridge.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct isa8888_sim_opts {
  int ppm;                 /* card clock against the host, parts per million */
  const char *wav_played;  /* NULL/"" = none: the bytes the card played */
  const char *wav_ideal;   /* NULL/"" = none: the oracle's bytes at the same moments */
  /* Optional oracle: the byte a real card would play as byte k (from 0) of
     the transfer started by the DSP command, read from guest memory now.
     Return -1 when it cannot tell (channel masked, no transfer).  slot =
     where in the host ring buffer the card took that byte (2026-12-13: the
     reference is looked up by ring slot, see isa8888_sb_ring_tap_slot). */
  int (*oracle)(void *octx, uint64_t k, uint32_t slot);
  void *octx;
  /* Optional: called for the first mismatches (debugging). */
  void (*on_mismatch)(void *octx, uint64_t k, uint32_t pos, uint8_t played, int ideal);
  /* A guess to test (2026-12-13): the card does not start its next
     auto-init block until its IRQ is acknowledged (2xEh read).  It holds
     the last sample meanwhile. */
  int ack_wait;
  /* 2026-12-13: the OPL status low bits with no timer (06h, the opl_pico.c
     OPL2 build; the owner's picogus-sb-dbopl3 card answers 00h).  -1 or
     unset by zeroing: 06h. */
  int opl_status_low;
} isa8888_sim_opts;

typedef struct isa8888_sim_stats {
  uint64_t played;         /* bytes the card took */
  uint64_t compared;       /* of them compared with the oracle */
  uint64_t mismatched;     /* ... that differed */
  uint64_t stalled;        /* bytes the card wanted with no channel armed */
  uint32_t irqs;           /* block-end IRQs */
  uint32_t dsp_cmds, resets, mixer_reads, dma_writes;
  uint64_t dma_write_bytes;
  uint32_t mismatch_runs;
  uint64_t held;           /* ack_wait: sample times spent waiting for an ack */  /* runs of mismatching bytes */
  uint64_t first_mismatch; /* card byte index of the first mismatch (since its transfer) */
  /* OPL at base+0..3 (the PicoGUS SB build's OPL alias) */
  uint32_t opl_addr_writes, opl_data_writes, opl_status_reads, opl_timer_writes;
  uint32_t opl_ticks;          /* 1 ms slices that had at least one data write */
  uint32_t opl_max_per_tick;   /* most data writes in one 1 ms slice */
  uint32_t opl_max_per_10ms;   /* most data writes in one 10 ms slice */
  uint32_t writes_playing;     /* card writes while the card played (asking for DMA) */
  uint32_t ww_playing;         /* ... of them right after another card write, no read between (the wedge pattern) */
  uint32_t finish_asking;      /* DDMA finishes while the card was still asking (playing, or a request left raised by D0h/reset):
                                  on the real card a stranded DREQ */
  /* Speaker (2026-12-13, PicoGUS v4.1.1 sbdsp.cpp for DSP < 4.00: D1h on,
     D3h off, a DSP reset turns it off, 1Ch/14h do not touch it; with it off
     the card outputs 0 (sbdsp_sample_stereo)). */
  uint64_t played_muted;       /* bytes played with the speaker off after the first D1h: silent on the card */
  uint64_t played_muted_early; /* ... before the first D1h (detection transfers; silent on any SB 2.0) */
  uint32_t speaker_ons, speaker_offs;
} isa8888_sim_stats;

int isa8888_sim_open(isa8888_backend *be, const isa8888_sim_opts *o);
void isa8888_sim_close(isa8888_backend *be);
void isa8888_sim_get_stats(const isa8888_backend *be, isa8888_sim_stats *st);

#ifdef __cplusplus
}
#endif
#endif

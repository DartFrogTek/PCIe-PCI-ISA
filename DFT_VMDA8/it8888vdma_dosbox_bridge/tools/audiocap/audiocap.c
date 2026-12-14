/* audiocap: record the PicoGUS's audio output, looped into the PC's line-in,
   and measure it (2026-12-13).  Standalone; touches only the Windows waveIn
   capture API and its own output file.  No admin rights, no driver, no
   it8888 access.

     audiocap list
     audiocap record SECONDS OUT.wav [dev=N] [tones=440,660,1760]
     audiocap analyze IN.wav [tones=440,660,1760] [lr=1]
     audiocap selftest

   lr=1 (2026-12-14, the SB Pro stereo test): per second, each channel on its
   own: strongest frequency, level of each tones= frequency, and a verdict
   (L only / R only / both / silent / L = R, i.e. mono).

   Recording: 48000 Hz, 16-bit, stereo.  Analysis, per second and channel:
   RMS and peak in dBFS, clipped samples, the strongest frequency (8192-point
   FFT, Hann window, of L+R), and with tones= the level of each given
   frequency (Goertzel over the second, Hann window, dBFS of a sine).

   Build (VS 2022 x64 prompt):
     cl /nologo /W3 /O2 audiocap.c winmm.lib
*/
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

#define RATE 48000u
#define CH 2u
#define FFTN 8192u
#define MAXT 16
#define PI 3.14159265358979323846

static double g_tones[MAXT];
static unsigned g_ntones;
static int g_lr;               /* lr=1: per-channel strongest frequency, tones and verdict */
#define SILENT_DB (-50.0)      /* lr=1: a channel under this RMS (dBFS) counts as silent */
#define SAME_DB (-30.0)        /* lr=1: L-R difference this far under the louder channel = the same signal (mono) */

/* ---------- analysis ---------- */

static double db(double x) { return x > 1e-12 ? 20.0 * log10(x) : -240.0; }

static void fft(double *re, double *im, unsigned n) {
  unsigned i, j, k, m;
  for (i = 1, j = 0; i < n; ++i) {
    unsigned bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (m = 2; m <= n; m <<= 1) {
    double a = -2.0 * PI / (double)m;
    for (k = 0; k < n; k += m)
      for (j = 0; j < m / 2; ++j) {
        double wr = cos(a * j), wi = sin(a * j);
        double xr = re[k + j + m / 2] * wr - im[k + j + m / 2] * wi;
        double xi = re[k + j + m / 2] * wi + im[k + j + m / 2] * wr;
        re[k + j + m / 2] = re[k + j] - xr; im[k + j + m / 2] = im[k + j] - xi;
        re[k + j] += xr; im[k + j] += xi;
      }
  }
}

/* level (dBFS, full scale = a sine of amplitude 32768) of frequency f in x[0..n) */
static double tone_db(const double *x, unsigned n, double f) {
  double w = 2.0 * PI * f / RATE, c = 2.0 * cos(w), s1 = 0, s2 = 0, ws = 0, re, im;
  unsigned i;
  for (i = 0; i < n; ++i) {
    double h = 0.5 - 0.5 * cos(2.0 * PI * i / (n - 1)), s0 = x[i] * h + c * s1 - s2;
    ws += h; s2 = s1; s1 = s0;
  }
  re = s1 - s2 * cos(w); im = s2 * sin(w);
  return db(2.0 * sqrt(re * re + im * im) / ws / 32768.0);
}

typedef struct {
  double rms[2], peak[2], top_hz, top_db, tone[MAXT]; unsigned clip[2];
  double ctop_hz[2], ctop_db[2], ctone[2][MAXT], diff_db; /* lr=1: per channel; RMS of L-R in dBFS */
} sec_res;

/* strongest frequency of x[0..frames): the middle 8192 samples */
static void top_freq(const double *x, unsigned frames, double *hz, double *dbv) {
  static double re[FFTN], im[FFTN];
  double best = 0, ws = 0;
  unsigned i, n = frames >= FFTN ? FFTN : 0, bi = 0, off;
  *hz = 0; *dbv = -240.0;
  if (!n) return;
  off = (frames - n) / 2;
  for (i = 0; i < n; ++i) {
    double h = 0.5 - 0.5 * cos(2.0 * PI * i / (n - 1));
    re[i] = x[off + i] * h; im[i] = 0; ws += h;
  }
  fft(re, im, n);
  for (i = 2; i < n / 2; ++i) { /* skip DC */
    double m = re[i] * re[i] + im[i] * im[i];
    if (m > best) { best = m; bi = i; }
  }
  if (bi > 0 && bi + 1 < n / 2) { /* parabolic interpolation on log magnitude */
    double a = log(re[bi - 1] * re[bi - 1] + im[bi - 1] * im[bi - 1] + 1e-20);
    double b = log(best + 1e-20);
    double g = log(re[bi + 1] * re[bi + 1] + im[bi + 1] * im[bi + 1] + 1e-20);
    double d = (a - 2 * b + g) != 0 ? 0.5 * (a - g) / (a - 2 * b + g) : 0;
    *hz = ((double)bi + d) * RATE / n;
  } else *hz = (double)bi * RATE / n;
  *dbv = db(2.0 * sqrt(best) / ws / 32768.0);
}

static void analyse_second(const int16_t *pcm, unsigned frames, sec_res *r) {
  static double mono[RATE], chx[2][RATE];
  double ss[2] = {0, 0}, pk[2] = {0, 0}, sd = 0;
  unsigned i, c;
  memset(r, 0, sizeof(*r));
  for (i = 0; i < frames; ++i) {
    for (c = 0; c < CH; ++c) {
      int v = pcm[i * CH + c];
      double a = fabs((double)v);
      ss[c] += (double)v * v;
      if (a > pk[c]) pk[c] = a;
      if (v >= 32767 || v <= -32768) r->clip[c]++;
      chx[c][i] = (double)v;
    }
    mono[i] = 0.5 * ((double)pcm[i * CH] + (double)pcm[i * CH + 1]);
    sd += (chx[0][i] - chx[1][i]) * (chx[0][i] - chx[1][i]);
  }
  for (c = 0; c < CH; ++c) {
    r->rms[c] = db(sqrt(ss[c] / (frames ? frames : 1)) / 32768.0);
    r->peak[c] = db(pk[c] / 32768.0);
  }
  r->diff_db = db(sqrt(sd / (frames ? frames : 1)) / 32768.0);
  top_freq(mono, frames, &r->top_hz, &r->top_db);
  for (i = 0; i < g_ntones; ++i) r->tone[i] = tone_db(mono, frames, g_tones[i]);
  if (g_lr)
    for (c = 0; c < CH; ++c) {
      top_freq(chx[c], frames, &r->ctop_hz[c], &r->ctop_db[c]);
      for (i = 0; i < g_ntones; ++i) r->ctone[c][i] = tone_db(chx[c], frames, g_tones[i]);
    }
}

/* lr=1 verdict for one second */
static const char *lr_verdict(const sec_res *r, char *buf, size_t n) {
  int l = r->rms[0] > SILENT_DB, rr = r->rms[1] > SILENT_DB;
  double loud = r->rms[0] > r->rms[1] ? r->rms[0] : r->rms[1];
  if (!l && !rr) return "silent";
  if (l && rr && r->diff_db < loud + SAME_DB) return "L = R (the same signal: mono)";
  if (l && !rr) { snprintf(buf, n, "L only, %.0f Hz", r->ctop_hz[0]); return buf; }
  if (!l && rr) { snprintf(buf, n, "R only, %.0f Hz", r->ctop_hz[1]); return buf; }
  snprintf(buf, n, "both: L %.0f Hz, R %.0f Hz", r->ctop_hz[0], r->ctop_hz[1]);
  return buf;
}

static void report(const int16_t *pcm, unsigned frames) {
  unsigned s, nsec = (frames + RATE - 1) / RATE, i, clipt = 0;
  double maxpk = -240;
  printf(" sec   RMS L   RMS R  peak L  peak R  clip  strongest (Hz @ dBFS)");
  for (i = 0; i < g_ntones; ++i) printf("  %6.0f Hz", g_tones[i]);
  printf("\n");
  for (s = 0; s < nsec; ++s) {
    sec_res r;
    unsigned fr = frames - s * RATE < RATE ? frames - s * RATE : RATE;
    analyse_second(pcm + (size_t)s * RATE * CH, fr, &r);
    printf("%4u  %6.1f  %6.1f  %6.1f  %6.1f  %4u  %7.1f @ %6.1f", s, r.rms[0], r.rms[1], r.peak[0], r.peak[1],
           r.clip[0] + r.clip[1], r.top_hz, r.top_db);
    for (i = 0; i < g_ntones; ++i) printf("  %9.1f", r.tone[i]);
    printf("%s\n", r.clip[0] + r.clip[1] ? "  CLIPPED" : "");
    if (g_lr) {
      char vb[64];
      printf("        L: %7.1f Hz @ %6.1f", r.ctop_hz[0], r.ctop_db[0]);
      for (i = 0; i < g_ntones; ++i) printf("  %9.1f", r.ctone[0][i]);
      printf("\n        R: %7.1f Hz @ %6.1f", r.ctop_hz[1], r.ctop_db[1]);
      for (i = 0; i < g_ntones; ++i) printf("  %9.1f", r.ctone[1][i]);
      printf("\n        L-R %6.1f dBFS  -> %s\n", r.diff_db, lr_verdict(&r, vb, sizeof(vb)));
    }
    clipt += r.clip[0] + r.clip[1];
    if (r.peak[0] > maxpk) maxpk = r.peak[0];
    if (r.peak[1] > maxpk) maxpk = r.peak[1];
  }
  printf("total: %u frames (%.1f s), loudest peak %.1f dBFS, %u clipped samples%s\n", frames, (double)frames / RATE, maxpk, clipt,
         clipt ? " (input too hot: lower the recording level)" : maxpk < -30.0 ? " (very quiet: raise the recording level)" : "");
  if (g_ntones) printf("tone columns: dBFS of each frequency (a full-scale sine is 0); differences between columns are the relative levels\n");
  if (g_lr) printf("lr=1: each channel on its own; silent = RMS under %.0f dBFS; \"L = R\" = L-R more than %.0f dB under the louder channel (mono)\n", SILENT_DB, -SAME_DB);
}

/* ---------- WAV ---------- */

static int wav_write(const char *path, const int16_t *pcm, unsigned frames) {
  FILE *f = fopen(path, "wb");
  uint32_t data = frames * CH * 2u, v;
  uint16_t w;
  if (!f) { fprintf(stderr, "cannot create %s\n", path); return 1; }
  fwrite("RIFF", 1, 4, f); v = 36u + data; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
  v = 16; fwrite(&v, 4, 1, f); w = 1; fwrite(&w, 2, 1, f); w = CH; fwrite(&w, 2, 1, f);
  v = RATE; fwrite(&v, 4, 1, f); v = RATE * CH * 2u; fwrite(&v, 4, 1, f); w = CH * 2; fwrite(&w, 2, 1, f);
  w = 16; fwrite(&w, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
  fwrite(pcm, 2, (size_t)frames * CH, f);
  fclose(f);
  return 0;
}

static int16_t *wav_read(const char *path, unsigned *frames) {
  FILE *f = fopen(path, "rb");
  char id[4];
  uint32_t sz, rate = 0;
  uint16_t fmt = 0, ch = 0, bits = 0;
  int16_t *pcm = NULL;
  if (!f) { fprintf(stderr, "cannot open %s\n", path); return NULL; }
  if (fread(id, 1, 4, f) != 4 || memcmp(id, "RIFF", 4) || fread(&sz, 4, 1, f) != 1 || fread(id, 1, 4, f) != 4 || memcmp(id, "WAVE", 4)) {
    fprintf(stderr, "%s: not a WAV file\n", path); fclose(f); return NULL;
  }
  while (fread(id, 1, 4, f) == 4 && fread(&sz, 4, 1, f) == 1) {
    if (!memcmp(id, "fmt ", 4)) {
      uint32_t br; uint16_t ba;
      if (fread(&fmt, 2, 1, f) != 1 || fread(&ch, 2, 1, f) != 1 || fread(&rate, 4, 1, f) != 1 ||
          fread(&br, 4, 1, f) != 1 || fread(&ba, 2, 1, f) != 1 || fread(&bits, 2, 1, f) != 1) break;
      if (sz > 16) fseek(f, (long)(sz - 16 + (sz & 1)), SEEK_CUR);
    } else if (!memcmp(id, "data", 4)) {
      if (fmt != 1 || ch != CH || bits != 16 || rate != RATE) {
        fprintf(stderr, "%s: need PCM 16-bit stereo 48000 Hz (this is format %u, %u ch, %u bit, %u Hz)\n", path, fmt, ch, bits, rate);
        break;
      }
      *frames = sz / (CH * 2u);
      pcm = (int16_t *)malloc((size_t)*frames * CH * 2u + 4);
      if (pcm) *frames = (unsigned)(fread(pcm, CH * 2u, *frames, f));
      break;
    } else fseek(f, (long)(sz + (sz & 1)), SEEK_CUR);
  }
  fclose(f);
  if (!pcm) fprintf(stderr, "%s: no usable data chunk\n", path);
  return pcm;
}

/* ---------- capture ---------- */

static int cmd_list(void) {
  UINT n = waveInGetNumDevs(), i;
  printf("%u capture device(s) (waveIn); dev=N picks one, default: the Windows default recording device\n", n);
  for (i = 0; i < n; ++i) {
    WAVEINCAPSA c;
    if (waveInGetDevCapsA(i, &c, sizeof(c)) == MMSYSERR_NOERROR)
      printf("  dev=%u  %s  (%u channel(s))\n", i, c.szPname, c.wChannels);
  }
  return 0;
}

#define NBUF 8
#define BUFFR 4800u /* 100 ms */

static int cmd_record(unsigned seconds, const char *out, UINT dev) {
  WAVEFORMATEX wf;
  HWAVEIN h;
  WAVEHDR hdr[NBUF];
  static int16_t bufs[NBUF][BUFFR * CH];
  unsigned total = seconds * RATE, got = 0, i;
  int16_t *pcm;
  MMRESULT mr;
  HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);
  memset(&wf, 0, sizeof(wf));
  wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = CH; wf.nSamplesPerSec = RATE; wf.wBitsPerSample = 16;
  wf.nBlockAlign = CH * 2; wf.nAvgBytesPerSec = RATE * CH * 2;
  pcm = (int16_t *)calloc((size_t)total * CH, 2);
  if (!pcm || !ev) { fprintf(stderr, "out of memory\n"); return 1; }
  mr = waveInOpen(&h, dev, &wf, (DWORD_PTR)ev, 0, CALLBACK_EVENT);
  if (mr != MMSYSERR_NOERROR) {
    fprintf(stderr, "waveInOpen failed (%u): no such device, or it does not take 48000 Hz 16-bit stereo\n", (unsigned)mr);
    return 1;
  }
  for (i = 0; i < NBUF; ++i) {
    memset(&hdr[i], 0, sizeof(hdr[i]));
    hdr[i].lpData = (LPSTR)bufs[i]; hdr[i].dwBufferLength = sizeof(bufs[i]);
    waveInPrepareHeader(h, &hdr[i], sizeof(hdr[i]));
    waveInAddBuffer(h, &hdr[i], sizeof(hdr[i]));
  }
  printf("recording %u s from %s to %s (48000 Hz 16-bit stereo) ...\n", seconds, dev == WAVE_MAPPER ? "the default recording device" : "the chosen device", out);
  fflush(stdout);
  waveInStart(h);
  while (got < total) {
    WaitForSingleObject(ev, 500);
    for (i = 0; i < NBUF && got < total; ++i) {
      if (!(hdr[i].dwFlags & WHDR_DONE)) continue;
      {
        unsigned fr = hdr[i].dwBytesRecorded / (CH * 2u);
        if (fr > total - got) fr = total - got;
        memcpy(pcm + (size_t)got * CH, hdr[i].lpData, (size_t)fr * CH * 2u);
        got += fr;
        if (got / RATE != (got - fr) / RATE) { printf("  %u s\r", got / RATE); fflush(stdout); }
      }
      hdr[i].dwFlags &= ~WHDR_DONE;
      waveInAddBuffer(h, &hdr[i], sizeof(hdr[i]));
    }
  }
  waveInReset(h);
  for (i = 0; i < NBUF; ++i) waveInUnprepareHeader(h, &hdr[i], sizeof(hdr[i]));
  waveInClose(h);
  CloseHandle(ev);
  printf("recorded %u frames\n", got);
  if (wav_write(out, pcm, got)) return 1;
  report(pcm, got);
  free(pcm);
  return 0;
}

/* ---------- self test (no device opened) ---------- */

static int cmd_selftest(void) {
  unsigned frames = 8 * RATE, i, fails = 0;
  int16_t *pcm = (int16_t *)malloc((size_t)frames * CH * 2u), *back;
  unsigned bf = 0;
  char tmp[MAX_PATH];
  /* s0: 440 Hz at -12 dBFS; s1: + 1760 Hz at -24; s2: 1760 alone at -24; s3: 660 Hz overdriven (clips) */
  for (i = 0; i < frames; ++i) {
    double t = (double)i / RATE, v = 0;
    unsigned s = i / RATE;
    if (s == 0 || s == 1) v += 32768.0 * pow(10, -12 / 20.0) * sin(2 * PI * 440 * t);
    if (s == 1 || s == 2) v += 32768.0 * pow(10, -24 / 20.0) * sin(2 * PI * 1760 * t);
    if (s == 3) v = 40000.0 * sin(2 * PI * 660 * t);
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    pcm[i * CH] = pcm[i * CH + 1] = (int16_t)floor(v + 0.5);
    if (s >= 4) { /* the stereo test: s4 L 440 only, s5 R 660 only, s6 both, s7 the same 440+660 on both (mono) */
      double a = 32768.0 * pow(10, -12 / 20.0), lv = 0, rv = 0;
      if (s == 4 || s == 6) lv = a * sin(2 * PI * 440 * t);
      if (s == 5 || s == 6) rv = a * sin(2 * PI * 660 * t);
      if (s == 7) lv = rv = 0.5 * a * (sin(2 * PI * 440 * t) + sin(2 * PI * 660 * t));
      pcm[i * CH] = (int16_t)floor(lv + 0.5); pcm[i * CH + 1] = (int16_t)floor(rv + 0.5);
    }
  }
  g_tones[0] = 440; g_tones[1] = 660; g_tones[2] = 1760; g_ntones = 3; g_lr = 1;
  printf("selftest: s0 440 Hz -12 dBFS; s1 + 1760 Hz -24 dBFS; s2 1760 Hz alone; s3 660 Hz clipping; s4 L 440 only; s5 R 660 only; s6 both; s7 L = R\n");
  report(pcm, frames);
  {
    sec_res r[8];
    char vb[64];
    for (i = 0; i < 8; ++i) analyse_second(pcm + (size_t)i * RATE * CH, RATE, &r[i]);
#define T(c, m) do { if (!(c)) { printf("  FAIL: %s\n", m); fails++; } else printf("  ok: %s\n", m); } while (0)
    T(fabs(r[0].tone[0] + 12.0) < 0.3, "s0: 440 Hz measured -12 dBFS");
    T(fabs(r[0].rms[0] + 15.01) < 0.2, "s0: RMS -15 dBFS (a sine is 3 dB under its peak)");
    T(fabs(r[0].top_hz - 440) < 3, "s0: strongest 440 Hz");
    T(fabs(r[1].tone[2] + 24.0) < 0.3 && fabs(r[1].tone[0] + 12.0) < 0.3, "s1: 440 at -12 and 1760 at -24 in the same second");
    T(fabs(r[2].top_hz - 1760) < 5 && r[2].tone[0] < -60, "s2: 1760 alone, 440 absent");
    T(r[3].clip[0] > 0 && r[0].clip[0] == 0, "s3: clipping counted, none in s0");
    T(!strncmp(lr_verdict(&r[4], vb, sizeof(vb)), "L only", 6) && fabs(r[4].ctop_hz[0] - 440) < 3, "s4: L only, 440 Hz");
    T(!strncmp(lr_verdict(&r[5], vb, sizeof(vb)), "R only", 6) && fabs(r[5].ctop_hz[1] - 660) < 3, "s5: R only, 660 Hz");
    T(!strncmp(lr_verdict(&r[6], vb, sizeof(vb)), "both", 4) && fabs(r[6].ctop_hz[0] - 440) < 3 && fabs(r[6].ctop_hz[1] - 660) < 3, "s6: both, L 440 / R 660");
    T(!strncmp(lr_verdict(&r[7], vb, sizeof(vb)), "L = R", 5), "s7: L = R (mono)");
    T(r[4].ctone[0][0] > -13 && r[4].ctone[1][0] < -60, "s4: 440 Hz in L at -12, absent in R");
  }
  GetTempPathA(sizeof(tmp), tmp);
  strncat(tmp, "audiocap_selftest.wav", sizeof(tmp) - strlen(tmp) - 1);
  if (wav_write(tmp, pcm, frames) == 0 && (back = wav_read(tmp, &bf)) != NULL) {
    T(bf == frames && memcmp(back, pcm, (size_t)frames * CH * 2u) == 0, "WAV write + read back identical");
    free(back);
  } else T(0, "WAV write + read back");
  DeleteFileA(tmp);
  free(pcm);
  printf("selftest: %s\n", fails ? "FAILED" : "all passed");
  return fails ? 1 : 0;
}

static void parse_opts(int argc, char **argv, int from, UINT *dev) {
  int i;
  for (i = from; i < argc; ++i) {
    if (!strncmp(argv[i], "dev=", 4) && dev) *dev = (UINT)strtoul(argv[i] + 4, NULL, 0);
    else if (!strncmp(argv[i], "lr=", 3)) g_lr = atoi(argv[i] + 3) ? 1 : 0;
    else if (!strncmp(argv[i], "tones=", 6)) {
      char *p = argv[i] + 6;
      g_ntones = 0;
      while (*p && g_ntones < MAXT) {
        double f = strtod(p, &p);
        if (f > 10 && f < 20000) g_tones[g_ntones++] = f;
        while (*p == ',' || *p == ' ') ++p;
        if (*p && (*p < '0' || *p > '9')) break;
      }
    }
  }
}

int main(int argc, char **argv) {
  if (argc >= 2 && !strcmp(argv[1], "list")) return cmd_list();
  if (argc >= 2 && !strcmp(argv[1], "selftest")) return cmd_selftest();
  if (argc >= 4 && !strcmp(argv[1], "record")) {
    UINT dev = WAVE_MAPPER;
    unsigned s = (unsigned)strtoul(argv[2], NULL, 0);
    if (s < 1 || s > 1800) { fprintf(stderr, "seconds 1..1800\n"); return 2; }
    parse_opts(argc, argv, 4, &dev);
    return cmd_record(s, argv[3], dev);
  }
  if (argc >= 3 && !strcmp(argv[1], "analyze")) {
    unsigned fr = 0;
    int16_t *pcm;
    parse_opts(argc, argv, 3, NULL);
    pcm = wav_read(argv[2], &fr);
    if (!pcm) return 1;
    report(pcm, fr);
    free(pcm);
    return 0;
  }
  fprintf(stderr,
          "audiocap list\n"
          "audiocap record SECONDS OUT.wav [dev=N] [tones=440,660,1760] [lr=1]   (48000 Hz 16-bit stereo)\n"
          "audiocap analyze IN.wav [tones=...] [lr=1]                   (a WAV in the same format; lr=1: each channel on its own)\n"
          "audiocap selftest                                             (no device opened)\n");
  return 2;
}

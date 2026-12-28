/*
 * Music backend for the E7 (replaces the FluidSynth one in pc/sound/midi.c).
 *
 * The engine hands us a SEP (one or two sequences in the console's SEQ format)
 * and a VAB (sample bank: programs, tones, ADPCM waves). Instead of converting
 * to SMF + SF2 and running a general synthesizer, this plays them directly:
 *
 *  - SwSepOpen decodes the bank's ADPCM waves to 16-bit PCM once (cached while
 *    the same bank stays open) and locates each sequence.
 *  - A small sequencer walks the events (note on/off, program change, volume,
 *    pan, expression, pitch bend, tempo) in sample time.
 *  - A voice mixer resamples the waves with linear interpolation and shapes
 *    them with the SPU's attack/decay/sustain/release envelope, built from the
 *    tone's raw envelope registers.
 *
 * SwMidiProcess is the callback of voice 0 in the SFX mixer (e7_audio.c): it is
 * asked for `len` stereo frames at 22.05 kHz and adds the music to the mix.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "../midi.h"
#include "pc/sound/midi.h"
#include "pc/sound/util.h"
#include "pc/sound/formats/psx.h"
#include "pc/time.h"
#include "e7_host.h"

#define RATE        22050
#define SRC_RATE    44100.0f      /* waves are authored for the 44.1 kHz SPU */
#define MAX_VOICES  18
#define MAX_CTX     2
#define MASTER_GAIN 1.0f

extern uint8_t *vabs[16];

/* ---- big-endian / unaligned helpers ------------------------------------------ */

static inline uint32_t rd16be(const uint8_t *p) { return (p[0] << 8) | p[1]; }
static inline uint32_t rd24be(const uint8_t *p) { return (p[0] << 16) | (p[1] << 8) | p[2]; }

/* ---- sample bank ---------------------------------------------------------------- */

typedef struct {
  int16_t *pcm;     /* len+1 samples (last one is the interpolation guard) */
  int len;
  int loop;         /* loop start sample, or -1 */
} wave_t;

typedef struct {
  int open;
  uint32_t sig;
  VabA *va;
  int nwaves;
  wave_t waves[256];
  int prog_ord[128];   /* index into va->vagatrs, or -1 for an empty program */
} bank_t;

static bank_t bank;

static void BankFree(void) {
  int i;
  for (i=0;i<256;i++) {
    if (bank.waves[i].pcm) free(bank.waves[i].pcm);
    bank.waves[i].pcm = 0;
  }
  bank.open = 0;
  bank.va = 0;
}

static uint32_t BankSignature(VabA *va, const VabB *vb) {
  /* hash of the attribute tables and wave size table: cheap, and tells two
     different banks apart even if the allocator reuses an address */
  const uint8_t *p = (const uint8_t*)va;
  const uint8_t *end = (const uint8_t*)&vb->wave_sizes[255];
  uint32_t h = 2166136261u;
  for (; p < end; p++) { h ^= *p; h *= 16777619u; }
  return h ^ va->hdr.fsize;
}

static int BankOpen(uint8_t *vab) {
  VabA *va = (VabA*)vab;
  VabB *vb;
  const uint8_t *body;
  uint32_t offs, sig;
  int i, ord;

  /* files start with the bytes "pBAV" (the four-character code VABp, little-endian) */
  if (memcmp(va->hdr.form, "pBAV", 4) != 0 && memcmp(va->hdr.form, "VABp", 4) != 0) {
    e7_log("midi: bad VAB header %02x %02x %02x %02x", ((uint8_t*)va)[0], ((uint8_t*)va)[1],
           ((uint8_t*)va)[2], ((uint8_t*)va)[3]);
    return -1;
  }
  if (va->hdr.ps > 128 || va->hdr.vs > 255) {
    e7_log("midi: implausible VAB header ps=%d vs=%d", va->hdr.ps, va->hdr.vs);
    return -1;
  }
  vb = (VabB*)&va->vagatrs[va->hdr.ps];
  sig = BankSignature(va, vb);
  if (bank.open && bank.sig == sig) {      /* same bank still loaded */
    bank.va = va;                          /* but the engine may have moved it */
    return 0;
  }
  BankFree();
  bank.va = va;
  bank.sig = sig;
  bank.nwaves = va->hdr.vs > 255 ? 255 : va->hdr.vs;
  body = vb->body;
  offs = 0;
  for (i=0;i<bank.nwaves;i++) {
    size_t adpcm = (size_t)vb->wave_sizes[i] << 3;
    wave_t *w = &bank.waves[i];
    if (adpcm >= 16) {
      int16_t *pcm = (int16_t*)malloc((adpcm/16)*28*sizeof(int16_t) + 4*sizeof(int16_t));
      int loop_bytes = -1;
      size_t bytes;
      if (pcm) {
        bytes = ADPCMToPCM16((uint8_t*)body + offs, adpcm, (uint8_t*)pcm, &loop_bytes);
        w->pcm = pcm;
        w->len = (int)(bytes / sizeof(int16_t));
        w->loop = loop_bytes >= 0 ? loop_bytes / (int)sizeof(int16_t) : -1;
        if (w->loop >= w->len) w->loop = -1;
        pcm[w->len] = w->loop >= 0 ? pcm[w->loop] : 0;
      }
    }
    offs += (uint32_t)adpcm;
  }
  ord = 0;
  for (i=0;i<128;i++) {
    if (va->atrs[i].tones == 0) bank.prog_ord[i] = -1;
    else bank.prog_ord[i] = ord++;
  }
  bank.open = 1;
  e7_log("midi: bank open, %d programs, %d waves", ord, bank.nwaves);
#ifdef E7_MIDI_DEBUG
  for (i=0;i<128;i++) {
    int j;
    if (bank.prog_ord[i] < 0) continue;
    for (j=0;j<va->atrs[i].tones && j<16;j++) {
      const VagAtr *t = &va->vagatrs[bank.prog_ord[i]][j];
      e7_log("  prog %3d tone %d: vag=%d center=%d shift=%d range=%d-%d vol=%d pan=%d ar=%d dr=%d sl=%d sr=%d rr=%d pb=%d/%d",
        i, j, t->vag, t->center, t->shift, t->min, t->max, t->vol, t->pan, t->ar, t->dr, t->sl, t->sr, t->rr, t->pbmin, t->pbmax);
    }
  }
#endif
  return 0;
}

/* ---- voices ----------------------------------------------------------------------- */

enum { P_OFF, P_ATTACK, P_DECAY, P_SUSTAIN, P_RELEASE };

typedef struct {
  int phase;
  int ctx, chan, note, vel;
  const VagAtr *tone;
  const ProgAtr *prog;
  const wave_t *wave;
  int idx;
  float frac, step;
  float gain;         /* velocity * tone * program * bank */
  float pan_l, pan_r;
  /* SPU envelope */
  int level, counter, cycles, estep, exp, dec;
  uint32_t age;
} voice_t;

static voice_t voices[MAX_VOICES];
static uint32_t voice_age;

static void EnvSetPhase(voice_t *v, int phase) {
  const VagAtr *t = v->tone;
  int shift = 0, step = 0, exp = 0, dec = 0;

  v->phase = phase;
  switch (phase) {
  case P_ATTACK:
    shift = t->ar >> 2; step = 7 - (t->ar & 3); exp = t->a_mode; dec = 0;
    break;
  case P_DECAY:
    shift = t->dr; step = -8; exp = 1; dec = 1;
    break;
  case P_SUSTAIN:
    shift = t->sr >> 2;
    if (t->sr_sign) { dec = 1; step = -8 + (t->sr & 3); }
    else            { dec = 0; step = 7 - (t->sr & 3); }
    exp = t->s_mode;
    break;
  case P_RELEASE:
    shift = t->rr; step = -8; exp = t->r_mode; dec = 1;
    break;
  }
  v->cycles = 1 << (shift > 11 ? shift - 11 : 0);
  v->estep = step * (1 << (shift < 11 ? 11 - shift : 0));
  v->exp = exp;
  v->dec = dec;
  v->counter = v->cycles;
}

/* one tick of the 44.1 kHz envelope generator */
static inline void EnvTick(voice_t *v) {
  int cyc, stepv;

  if (--v->counter > 0) return;
  cyc = v->cycles;
  if (v->exp && !v->dec && v->level > 0x6000) cyc *= 4;
  v->counter = cyc;
  stepv = v->estep;
  if (v->exp && v->dec) stepv = (stepv * v->level) >> 15;
  v->level += stepv;
  if (v->level > 0x7FFF) v->level = 0x7FFF;
  if (v->level < 0) v->level = 0;
  switch (v->phase) {
  case P_ATTACK:
    if (v->level >= 0x7FFF) EnvSetPhase(v, P_DECAY);
    break;
  case P_DECAY: {
    int sl = (v->tone->sl + 1) * 0x800;
    if (v->level <= sl) EnvSetPhase(v, P_SUSTAIN);
    break;
  }
  case P_RELEASE:
    if (v->level <= 0) v->phase = P_OFF;
    break;
  default:
    break;
  }
}

/* ---- sequences -------------------------------------------------------------------- */

typedef struct { int vol, pan, expr, prog, bend; } chan_t;

typedef struct {
  uint8_t *start;      /* first delta of the track */
  uint8_t *p;
  int present;
  int tpqn;
  uint32_t init_tempo, tempo;
  int state;           /* 0 stopped, 1 playing, 2 paused */
  int loops;           /* -1 forever, else plays left */
  double wait;         /* samples until the next event */
  int running;         /* running status */
  float vol[2];
  int fading;
  int fade_start, fade_len;
  float fade_vol[2], fade_rate;
  chan_t ch[16];
} seq_t;

static seq_t seqs[MAX_CTX];
static int seq_n;

static void ChanReset(seq_t *s) {
  int i;
  for (i=0;i<16;i++) {
    s->ch[i].vol = 100; s->ch[i].pan = 64; s->ch[i].expr = 127;
    s->ch[i].prog = 0;  s->ch[i].bend = 8192;
  }
}

/* variable length delta; the console's SEQ writes a stray zero before the final meta */
static uint8_t *ReadDelta(uint8_t *p, uint32_t *delta) {
  uint32_t d = 0;
  int i;
  if (p[0] == 0 && p[1] == 0 && p[2] == 0xFF && p[3] == 0x2F) p++;
  for (i=0;i<4;i++) {
    d = (d << 7) | (p[0] & 0x7F);
    if (!(*(p++) & 0x80)) break;
  }
  *delta = d;
  return p;
}

enum { EV_CHAN, EV_TEMPO, EV_SKIP, EV_END };
typedef struct { int kind, status, d1, d2; uint32_t tempo; } ev_t;

/* parse one event (after its delta); returns the pointer after it */
static uint8_t *ReadEvent(uint8_t *p, int *running, ev_t *ev) {
  int b = *p;

  ev->kind = EV_SKIP;
  if (b == 0xFF) {                        /* meta: no length byte in SEQ files */
    int type = p[1];
    p += 2;
    switch (type) {
    case 0x2F: ev->kind = EV_END; break;
    case 0x51: ev->kind = EV_TEMPO; ev->tempo = rd24be(p); p += 3; break;
    case 0x54: p += 5; break;
    case 0x58: p += 4; break;
    case 0x59: p += 2; break;
    default: ev->kind = EV_END; break;    /* unknown: stop rather than misparse */
    }
    return p;
  }
  if (b & 0x80) { *running = b; p++; }
  ev->status = *running;
  ev->kind = EV_CHAN;
  ev->d1 = p[0] & 0x7F;
  switch (ev->status & 0xF0) {
  case 0xC0: case 0xD0: ev->d2 = 0; p += 1; break;
  default: ev->d2 = p[1] & 0x7F; p += 2; break;
  }
  return p;
}

/* find the end of a sequence starting at its first delta; returns the pointer
   where the next sequence of the SEP begins */
static uint8_t *SeqScan(uint8_t *p) {
  int running = 0, guard = 0;
  uint32_t delta;
  ev_t ev;

  while (guard++ < 400000) {
    p = ReadDelta(p, &delta);
    p = ReadEvent(p, &running, &ev);
    if (ev.kind == EV_END) break;
  }
  return p + 1;   /* one pad byte follows the end-of-track marker */
}

static double SamplesPerTick(const seq_t *s) {
  return (double)s->tempo * RATE / (1000000.0 * (s->tpqn ? s->tpqn : 48));
}

static void SeqLoadDelta(seq_t *s) {
  uint32_t delta;
  s->p = ReadDelta(s->p, &delta);
  s->wait += delta * SamplesPerTick(s);
}

/* ---- note handling ----------------------------------------------------------------- */

static inline float Sq(float x) { return x * x; }

static float ChanAmp(const seq_t *s, int ch) {
  return Sq(s->ch[ch].vol / 127.0f) * Sq(s->ch[ch].expr / 127.0f);
}

static float ChanPitchSemis(const seq_t *s, int ch, const VagAtr *t) {
  int b = s->ch[ch].bend - 8192;
  float range = (b >= 0 ? t->pbmax : t->pbmin) * 12.0f / 127.0f;
  return range * b / 8192.0f;
}

static void VoiceSetPan(voice_t *v, const seq_t *s) {
  float p = (v->tone->pan + (s->ch[v->chan].pan - 64)) / 127.0f;
  if (p < 0) p = 0;
  if (p > 1) p = 1;
  v->pan_l = sqrtf(2.0f * (1.0f - p));
  v->pan_r = sqrtf(2.0f * p);
}

static void VoiceSetStep(voice_t *v, const seq_t *s) {
  /* shift is a correction in 1/127 of a semitone; the previous backend lowered
     the pitch by it, which we keep */
  float semis = (float)(v->note - v->tone->center) - v->tone->shift * 0.99f / 127.0f
              + ChanPitchSemis(s, v->chan, v->tone);
  v->step = powf(2.0f, semis / 12.0f) * (SRC_RATE / RATE);
}

static voice_t *VoiceAlloc(void) {
  voice_t *best = 0;
  int i;

  for (i=0;i<MAX_VOICES;i++)
    if (voices[i].phase == P_OFF) return &voices[i];
  /* steal: prefer the quietest releasing voice, else the oldest */
  for (i=0;i<MAX_VOICES;i++)
    if (voices[i].phase == P_RELEASE && (!best || voices[i].level < best->level)) best = &voices[i];
  if (best) return best;
  for (i=0;i<MAX_VOICES;i++)
    if (!best || voices[i].age < best->age) best = &voices[i];
  return best;
}

static void NoteOn(seq_t *s, int ctx, int ch, int note, int vel) {
  int prog = s->ch[ch].prog, ord, j;
  const ProgAtr *pa;

  if (!bank.open || prog < 0 || prog > 127) return;
  ord = bank.prog_ord[prog];
  if (ord < 0) return;
  pa = &bank.va->atrs[prog];
  for (j=0;j<pa->tones && j<16;j++) {
    const VagAtr *t = &bank.va->vagatrs[ord][j];
    voice_t *v;
    int vag = t->vag - 1;
    if (note < t->min || note > t->max) continue;
    if (vag < 0 || vag >= bank.nwaves || !bank.waves[vag].pcm) continue;
    v = VoiceAlloc();
    if (!v) return;
    memset(v, 0, sizeof(*v));
    v->ctx = ctx; v->chan = ch; v->note = note; v->vel = vel;
    v->tone = t; v->prog = pa; v->wave = &bank.waves[vag];
    v->gain = Sq(vel / 127.0f) * (t->vol / 127.0f) * (pa->mvol / 127.0f)
            * (bank.va->hdr.mvol / 127.0f);
    v->age = ++voice_age;
    VoiceSetPan(v, s);
    VoiceSetStep(v, s);
    v->level = 0;
    EnvSetPhase(v, P_ATTACK);
  }
}

static void NoteOff(int ctx, int ch, int note) {
  int i;
  for (i=0;i<MAX_VOICES;i++) {
    voice_t *v = &voices[i];
    if (v->phase != P_OFF && v->phase != P_RELEASE && v->ctx == ctx && v->chan == ch && v->note == note)
      EnvSetPhase(v, P_RELEASE);
  }
}

static void CtxReleaseAll(int ctx, int hard) {
  int i;
  for (i=0;i<MAX_VOICES;i++) {
    voice_t *v = &voices[i];
    if (v->phase == P_OFF || v->ctx != ctx) continue;
    if (hard) v->phase = P_OFF;
    else if (v->phase != P_RELEASE) EnvSetPhase(v, P_RELEASE);
  }
}

static void ChanUpdateVoices(seq_t *s, int ctx, int ch, int pan, int pitch) {
  int i;
  for (i=0;i<MAX_VOICES;i++) {
    voice_t *v = &voices[i];
    if (v->phase == P_OFF || v->ctx != ctx || v->chan != ch) continue;
    if (pan) VoiceSetPan(v, s);
    if (pitch) VoiceSetStep(v, s);
  }
}

static void SeqRestart(seq_t *s) {
  s->p = s->start;
  s->tempo = s->init_tempo;
  s->running = 0;
  s->wait = 0;
  SeqLoadDelta(s);
}

/* run the event under the read pointer; returns 0 when the track ended */
static int SeqStep(seq_t *s, int ctx) {
  ev_t ev;
  int ch;

  s->p = ReadEvent(s->p, &s->running, &ev);
  switch (ev.kind) {
  case EV_END:
    if (s->loops > 0 && --s->loops == 0) { s->state = 0; CtxReleaseAll(ctx, 0); return 0; }
    CtxReleaseAll(ctx, 0);
    SeqRestart(s);
    return 1;
  case EV_TEMPO:
    s->tempo = ev.tempo;
    break;
  case EV_CHAN:
    ch = ev.status & 0x0F;
    switch (ev.status & 0xF0) {
    case 0x90:
      if (ev.d2) NoteOn(s, ctx, ch, ev.d1, ev.d2); else NoteOff(ctx, ch, ev.d1);
      break;
    case 0x80: NoteOff(ctx, ch, ev.d1); break;
    case 0xC0: s->ch[ch].prog = ev.d1; break;
    case 0xE0:
      s->ch[ch].bend = ev.d1 | (ev.d2 << 7);
      ChanUpdateVoices(s, ctx, ch, 0, 1);
      break;
    case 0xB0:
      switch (ev.d1) {
      case 7:  s->ch[ch].vol = ev.d2; break;
      case 11: s->ch[ch].expr = ev.d2; break;
      case 10: s->ch[ch].pan = ev.d2; ChanUpdateVoices(s, ctx, ch, 1, 0); break;
      case 121: s->ch[ch].vol = 100; s->ch[ch].expr = 127; s->ch[ch].pan = 64; s->ch[ch].bend = 8192; break;
      case 123: {
        int i;
        for (i=0;i<MAX_VOICES;i++)
          if (voices[i].phase != P_OFF && voices[i].ctx == ctx && voices[i].chan == ch
              && voices[i].phase != P_RELEASE) EnvSetPhase(&voices[i], P_RELEASE);
        break;
      }
      default: break;
      }
      break;
    default: break;
    }
    break;
  default: break;
  }
  SeqLoadDelta(s);
  return 1;
}

/* ---- mixing ------------------------------------------------------------------------ */

static float mixbuf[2*1024];

static void MixVoices(float *out, int n) {
  int i, k;

  for (i=0;i<MAX_VOICES;i++) {
    voice_t *v = &voices[i];
    const seq_t *s;
    const wave_t *w;
    float amp_l, amp_r, chan_amp;
    int16_t *pcm;

    if (v->phase == P_OFF) continue;
    s = &seqs[v->ctx];
    w = v->wave;
    pcm = w->pcm;
    chan_amp = v->gain * ChanAmp(s, v->chan) * MASTER_GAIN;
    amp_l = chan_amp * v->pan_l * s->vol[0];
    amp_r = chan_amp * v->pan_r * s->vol[1];
    for (k=0;k<n;k++) {
      float smp, e;
      if (v->idx >= w->len) {
        if (w->loop >= 0) v->idx = w->loop + (v->idx - w->len);
        else { v->phase = P_OFF; break; }
      }
      smp = pcm[v->idx] + (pcm[v->idx + 1] - pcm[v->idx]) * v->frac;
      EnvTick(v);
      EnvTick(v);
      if (v->phase == P_OFF) break;
      e = v->level * (1.0f / 32767.0f);
      out[2*k+0] += smp * e * amp_l;
      out[2*k+1] += smp * e * amp_r;
      v->frac += v->step;
      if (v->frac >= 1.0f) {
        int adv = (int)v->frac;
        v->idx += adv;
        v->frac -= adv;
      }
    }
  }
}

static void FadeUpdate(void) {
  int c;
  int now = GetTicksElapsed() / 34;

  for (c=0;c<seq_n;c++) {
    seq_t *s = &seqs[c];
    int ticks;
    if (!s->fading) continue;
    ticks = now - s->fade_start;
    s->vol[0] = s->fade_vol[0] + ticks * s->fade_rate;
    s->vol[1] = s->fade_vol[1] + ticks * s->fade_rate;
    if (s->vol[0] < 0) s->vol[0] = 0;
    if (s->vol[1] < 0) s->vol[1] = 0;
    if (s->vol[0] > 1) s->vol[0] = 1;
    if (s->vol[1] > 1) s->vol[1] = 1;
    if (ticks > s->fade_len) s->fading = 0;
  }
}

void SwMidiProcess(int ch, float amp[2], float freq, int len, int16_t *data) {
  int done = 0, c, i;

  if (len > 1024) len = 1024;
  memset(mixbuf, 0, sizeof(float)*2*len);
  if (!bank.open) { memset(data, 0, len*2*sizeof(int16_t)); return; }
  FadeUpdate();
  while (done < len) {
    int chunk = len - done;
    for (c=0;c<seq_n;c++) {
      seq_t *s = &seqs[c];
      if (s->state != 1) continue;
      while (s->wait <= 0 && s->state == 1) {
        if (!SeqStep(s, c)) break;
      }
      if (s->state == 1) {
        int w = (int)ceil(s->wait);
        if (w < 1) w = 1;
        if (w < chunk) chunk = w;
      }
    }
    MixVoices(&mixbuf[done*2], chunk);
    for (c=0;c<seq_n;c++)
      if (seqs[c].state == 1) seqs[c].wait -= chunk;
    done += chunk;
  }
  for (i=0;i<len*2;i++) {
    float x = mixbuf[i];
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32768.0f) x = -32768.0f;
    data[i] = (int16_t)x;
  }
}

/* ---- engine interface -------------------------------------------------------------- */

void SwMidiInit() {
  memset(seqs, 0, sizeof(seqs));
  memset(voices, 0, sizeof(voices));
  memset(&bank, 0, sizeof(bank));
  seq_n = 0;
}

void SwSepClose(int san) {
  int i;
  for (i=0;i<MAX_VOICES;i++) voices[i].phase = P_OFF;
  for (i=0;i<MAX_CTX;i++) { seqs[i].state = 0; seqs[i].present = 0; seqs[i].fading = 0; }
  seq_n = 0;
  /* the decoded bank stays cached for the next SwSepOpen; the engine frees the
     VAB memory itself, we only keep our own PCM copies */
}

void SwMidiKill() {
  SwSepClose(0);
  BankFree();
}

int16_t SwSepOpen(uint8_t *sep, int vab_id, int count) {
  PThd *pthd;
  uint8_t *p;
  int i;

  SwSepClose(0);
  /* The engine aborts the game if this returns -1, so a bad bank means silence instead */
  if (vab_id < 0 || vab_id >= 16 || !vabs[vab_id]) return 0;
  if (BankOpen(vabs[vab_id]) != 0) { BankFree(); return 0; }
  if (count > MAX_CTX) count = MAX_CTX;
  pthd = (PThd*)sep;
  p = pthd->data;
  for (i=0;i<count;i++) {
    seq_t *s = &seqs[i];
    uint8_t *h = p;                 /* 13 byte sequence header, then the events */
    memset(s, 0, sizeof(*s));
    s->tpqn = (int)rd16be(h + 2);
    s->init_tempo = rd24be(h + 4);
    s->start = h + 13;
    s->present = 1;
    s->vol[0] = s->vol[1] = 1.0f;
    ChanReset(s);
    p = SeqScan(s->start);
    e7_log("midi: seq %d tpqn=%d tempo=%u len=%d", i, s->tpqn, (unsigned)s->init_tempo, (int)(p - h));
  }
  seq_n = count;
  return 0;
}

void SwSepSetVol(int san, int seq_num, uint32_t voll, uint32_t volr) {
  if (seq_num < 0 || seq_num >= MAX_CTX) return;
  seqs[seq_num].vol[0] = voll / 127.0f;
  seqs[seq_num].vol[1] = volr / 127.0f;
  if (seqs[seq_num].vol[0] > 1) seqs[seq_num].vol[0] = 1;
  if (seqs[seq_num].vol[1] > 1) seqs[seq_num].vol[1] = 1;
}

void SwSepPlay(int san, int seq_num, int mode, int loops) {
  seq_t *s;
  if (seq_num < 0 || seq_num >= seq_n || !seqs[seq_num].present) return;
  s = &seqs[seq_num];
  CtxReleaseAll(seq_num, 1);
  ChanReset(s);
  s->loops = mode == 1 ? -1 : (loops > 0 ? loops : 1);
  SeqRestart(s);
  s->state = 1;
}

void SwSepStop(int san, int seq_num) {
  if (seq_num < 0 || seq_num >= MAX_CTX) return;
  seqs[seq_num].state = 0;
  CtxReleaseAll(seq_num, 0);
}

void SwSepPause(int san, int seq_num) {
  if (seq_num < 0 || seq_num >= MAX_CTX) return;
  if (seqs[seq_num].state == 1) seqs[seq_num].state = 2;
  CtxReleaseAll(seq_num, 0);
}

void SwSepReplay(int san, int seq_num) {
  if (seq_num < 0 || seq_num >= MAX_CTX) return;
  if (seqs[seq_num].present && seqs[seq_num].state == 2) seqs[seq_num].state = 1;
}

static void Fade(int seq_num, uint32_t vol, int ticks, int sign) {
  seq_t *s;
  if (seq_num < 0 || seq_num >= MAX_CTX || ticks <= 0) return;
  s = &seqs[seq_num];
  s->fade_start = GetTicksElapsed() / 34;
  s->fade_len = ticks;
  s->fade_vol[0] = s->vol[0];
  s->fade_vol[1] = s->vol[1];
  s->fade_rate = sign * ((float)vol / 127.0f) / (float)ticks;
  s->fading = 1;
}

void SwSepSetCrescendo(int san, int seq_num, uint32_t vol, int ticks) { Fade(seq_num, vol, ticks, 1); }
void SwSepSetDecrescendo(int san, int seq_num, uint32_t vol, int ticks) { Fade(seq_num, vol, ticks, -1); }

/* Larger Win32 layer, part 6: sound output. A Windows program that plays sound through Core Audio
 * (WASAPI) creates an "MMDeviceEnumerator", picks the default output device, gets an IAudioClient
 * and an IAudioRenderClient from it and then, every few milliseconds, writes samples into the
 * device buffer. The sound engine of the game (FMOD, recompiled like the game) does exactly that.
 * Here those COM objects are records whose method tables hold functions of this layer, and the
 * samples go to the sound output of the host:
 *   Android: AAudio (libaaudio.so, looked up at run time)
 *   elsewhere, or when AAudio does not open: no device; the samples are consumed at the right
 *   pace and only measured
 * Either way the log says how much sound arrived and how loud it was ([audio] lines), so a run
 * on a machine without loudspeakers still shows whether the program produces sound.
 *   RECOMP_AUDIO=0      no sound device is reported to the program
 *   RECOMP_AUDIO=null   never open AAudio */
#include "win32_ext.h"
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define S_OK 0u
#define E_NOINTERFACE 0x80004002u
#define E_POINTER 0x80004003u
#define E_INVALIDARG 0x80070057u
#define E_NOTFOUND 0x80070490u
#define AUDCLNT_E_NOT_INITIALIZED 0x88890001u
#define AUDCLNT_E_BUFFER_TOO_LARGE 0x88890006u

enum { K_ENUM = 1, K_COLL, K_DEVICE, K_PROPS, K_CLIENT, K_RENDER };
typedef struct AuObj {
  uint64_t vtbl; int kind; int refs;
  /* an audio client and its render client share this stream */
  struct AuObj *client;
  int rate, channels, bits, is_float, block;
  uint32_t buf_frames, queued;                 /* device buffer size; frames written and not played yet */
  unsigned char *ring, *scratch; uint32_t rd;  /* ring holds buf_frames frames; rd: first frame to play */
  uint64_t event; int started, init, thread_up, count;
  pthread_mutex_t mu; pthread_t th;
} AuObj;

static const char *const m_enum[8] = {"au_QueryInterface", "au_AddRef", "au_Release", "au_EnumAudioEndpoints", "au_GetDefaultAudioEndpoint", "au_GetDevice", "au_Ok", "au_Ok"};
static const char *const m_coll[5] = {"au_QueryInterface", "au_AddRef", "au_Release", "au_CollGetCount", "au_CollItem"};
static const char *const m_dev[7] = {"au_QueryInterface", "au_AddRef", "au_Release", "au_DevActivate", "au_DevOpenPropertyStore", "au_DevGetId", "au_DevGetState"};
static const char *const m_props[8] = {"au_QueryInterface", "au_AddRef", "au_Release", "au_PropGetCount", "au_Invalid", "au_PropGetValue", "au_Ok", "au_Ok"};
static const char *const m_client[15] = {"au_ClientQueryInterface", "au_AddRef", "au_Release", "au_Initialize", "au_GetBufferSize", "au_GetStreamLatency", "au_GetCurrentPadding",
  "au_IsFormatSupported", "au_GetMixFormat", "au_GetDevicePeriod", "au_Start", "au_Stop", "au_Reset", "au_SetEventHandle", "au_GetService"};
static const char *const m_render[5] = {"au_QueryInterface", "au_AddRef", "au_Release", "au_GetBuffer", "au_ReleaseBuffer"};

static int g_said[8];
static void say_once(int k, const char *what) { if (!g_said[k]) { g_said[k] = 1; x_log("audio: %s", what); } }
static uint32_t d1(uint64_t guid) { return guid ? *(u32u *)P(guid) : 0; }

static AuObj *new_obj(int kind) {
  static const char *const *const tabs[] = {0, m_enum, m_coll, m_dev, m_props, m_client, m_render};
  static const unsigned sizes[] = {0, 8, 5, 7, 8, 15, 5};
  AuObj *o = x_alloc(sizeof *o, 1);
  uint64_t *vt = x_alloc(8 * sizes[kind], 1);
  for (unsigned i = 0; i < sizes[kind]; i++) vt[i] = x_proc_address(tabs[kind][i]);
  o->vtbl = (uint64_t)(uintptr_t)vt; o->kind = kind; o->refs = 1;
  if (kind == K_CLIENT) pthread_mutex_init(&o->mu, 0);
  return o;
}
static int audio_off(void) { const char *e = getenv("RECOMP_AUDIO"); return e && !strcmp(e, "0"); }

/* ole32's CoCreateInstance asks here first. Returns 1 when the class is not one of ours. */
uint32_t x_audio_create(const void *clsid, const void *iid, uint64_t *out) {
  (void)iid;
  if (*(const u32u *)clsid != 0xBCDE0395u) return 1;                   /* CLSID_MMDeviceEnumerator */
  if (audio_off()) { say_once(0, "the program asked for the sound devices; RECOMP_AUDIO=0, so none is reported"); return 0x80040154u; }
  say_once(0, "the program asked for the sound devices (Core Audio)");
  *out = (uint64_t)(uintptr_t)new_obj(K_ENUM);
  return S_OK;
}

/* ---- the output of the host ---- */
static struct {
  void *lib, *stream; int tried, ok;
  int (*write)(void *, const void *, int32_t, int64_t);
} A;
static int aaudio_open(int rate, int channels, int is_float) {
  if (A.tried) return A.ok;
  A.tried = 1;
  const char *e = getenv("RECOMP_AUDIO");
  if (e && !strcmp(e, "null")) { x_log("audio: RECOMP_AUDIO=null, samples are measured and not played"); return 0; }
  A.lib = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
  if (!A.lib) { x_log("audio: this system has no AAudio (%s); samples are measured and not played", "libaaudio.so not found"); return 0; }
  int (*create)(void **) = dlsym(A.lib, "AAudio_createStreamBuilder");
  void (*set_fmt)(void *, int32_t) = dlsym(A.lib, "AAudioStreamBuilder_setFormat");
  void (*set_ch)(void *, int32_t) = dlsym(A.lib, "AAudioStreamBuilder_setChannelCount");
  void (*set_rate)(void *, int32_t) = dlsym(A.lib, "AAudioStreamBuilder_setSampleRate");
  int (*open)(void *, void **) = dlsym(A.lib, "AAudioStreamBuilder_openStream");
  int (*del)(void *) = dlsym(A.lib, "AAudioStreamBuilder_delete");
  int (*start)(void *) = dlsym(A.lib, "AAudioStream_requestStart");
  A.write = dlsym(A.lib, "AAudioStream_write");
  void *b = 0;
  if (!create || !set_fmt || !set_ch || !set_rate || !open || !start || !A.write || create(&b) != 0 || !b) { x_log("audio: AAudio is incomplete here; samples are measured and not played"); return 0; }
  set_fmt(b, is_float ? 2 : 1);                       /* AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16 */
  set_ch(b, channels);
  set_rate(b, rate);
  int rc = open(b, &A.stream);
  if (del) del(b);
  if (rc != 0 || !A.stream) { x_log("audio: AAudio did not open an output stream (error %d); samples are measured and not played", rc); A.stream = 0; return 0; }
  rc = start(A.stream);
  if (rc != 0) { x_log("audio: AAudio did not start the stream (error %d); samples are measured and not played", rc); A.stream = 0; return 0; }
  x_log("audio: AAudio output stream open, %d Hz, %d channels, %s samples", rate, channels, is_float ? "float" : "16-bit");
  return A.ok = 1;
}

/* One thread per started stream: every 10 ms it takes what the program wrote, hands it to the output and
 * tells the program (through its event) that there is room again. */
static void *pump(void *arg) {
  AuObj *s = arg;
  int period = s->rate / 100;
  unsigned char *chunk = calloc((size_t)period, (size_t)s->block);
  int have_out = aaudio_open(s->rate, s->channels, s->is_float);
  struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
  unsigned long long played = 0, silent = 0, underruns = 0, last_report = 0;
  double peak = 0, sumsq = 0; unsigned long long nsq = 0;
  while (s->started) {
    pthread_mutex_lock(&s->mu);
    uint32_t n = s->queued < (uint32_t)period ? s->queued : (uint32_t)period;
    for (uint32_t i = 0; i < n; i++) memcpy(chunk + (size_t)i * s->block, s->ring + (size_t)((s->rd + i) % s->buf_frames) * s->block, (size_t)s->block);
    s->rd = (s->rd + n) % s->buf_frames; s->queued -= n;
    pthread_mutex_unlock(&s->mu);
    if (n < (uint32_t)period) { memset(chunk + (size_t)n * s->block, 0, (size_t)(period - n) * s->block); underruns++; silent += period - n; }
    for (uint32_t i = 0; i < n * (uint32_t)s->channels; i++) {
      double v = s->is_float ? ((float *)chunk)[i] : s->bits == 16 ? ((int16_t *)chunk)[i] / 32768.0 : 0;
      if (fabs(v) > peak) peak = fabs(v);
      sumsq += v * v; nsq++;
    }
    played += n;
    if (have_out && A.stream && (s->is_float || s->bits == 16)) A.write(A.stream, chunk, period, 200000000ll);
    else {
      next.tv_nsec += 10000000; if (next.tv_nsec >= 1000000000) { next.tv_nsec -= 1000000000; next.tv_sec++; }
      clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
    }
    if (s->event) x_set_event(s->event, 1);
    if (played + silent - last_report >= (unsigned long long)s->rate * 10) {      /* every 10 s of sound time */
      last_report = played + silent;
      fprintf(stderr, "[audio] %.0f s of sound from the program so far, %.1f s of gaps; last 10 s: peak level %.3f, average level %.4f (1.0 is full scale)%s\n",
              (double)played / s->rate, (double)silent / s->rate, peak, nsq ? sqrt(sumsq / (double)nsq) : 0.0, have_out ? ", played through AAudio" : ", not played (no device)");
      peak = 0; sumsq = 0; nsq = 0;
    }
  }
  free(chunk);
  fprintf(stderr, "[audio] stream stopped: %.2f s of sound from the program, %.2f s of gaps (%llu late periods), peak level since the last report %.3f\n",
          (double)played / s->rate, (double)silent / s->rate, underruns, peak);
  return 0;
}

/* ---- every object ---- */
API(MMDEVAPI, au_Ok) { RET(S_OK); }
API(MMDEVAPI, au_Invalid) { RET(E_INVALIDARG); }
API(MMDEVAPI, au_AddRef) { AuObj *o = P(A0); RET(++o->refs); }
API(MMDEVAPI, au_Release) { AuObj *o = P(A0); int r = --o->refs; if (r < 0) o->refs = r = 0; if (r == 0 && o->kind == K_CLIENT && o->started) { o->started = 0; if (o->thread_up) { o->thread_up = 0; pthread_join(o->th, 0); } } RET(r); }   /* records are small and are kept */
API(MMDEVAPI, au_QueryInterface) { AuObj *o = P(A0); if (!A2) RET(E_POINTER); o->refs++; ST64(A2, A0); RET(S_OK); }
API(MMDEVAPI, au_ClientQueryInterface) {                     /* IAudioClient2/3 and friends are not provided */
  AuObj *o = P(A0);
  if (!A2) RET(E_POINTER);
  uint32_t id = d1(A1);
  if (id == 0x1CB9AD4Cu || id == 0) { o->refs++; ST64(A2, A0); RET(S_OK); }      /* IAudioClient, IUnknown */
  ST64(A2, 0);
  RET(E_NOINTERFACE);
}

/* ---- device enumerator, collection, device ---- */
API(MMDEVAPI, au_EnumAudioEndpoints) {                       /* (this, flow, state mask, out) */
  if (!A3) RET(E_POINTER);
  AuObj *list = new_obj(K_COLL);
  list->count = (uint32_t)A1 == 1 ? 0 : 1;                   /* 1: capture devices; there are none */
  ST64(A3, (uint64_t)(uintptr_t)list);
  RET(S_OK);
}
API(MMDEVAPI, au_GetDefaultAudioEndpoint) {                  /* (this, flow, role, out) */
  if (!A3) RET(E_POINTER);
  if ((uint32_t)A1 == 1) { ST64(A3, 0); RET(E_NOTFOUND); }
  ST64(A3, (uint64_t)(uintptr_t)new_obj(K_DEVICE));
  RET(S_OK);
}
API(MMDEVAPI, au_GetDevice) { if (!A2) RET(E_POINTER); ST64(A2, (uint64_t)(uintptr_t)new_obj(K_DEVICE)); RET(S_OK); }
API(MMDEVAPI, au_CollGetCount) { AuObj *o = P(A0); if (!A1) RET(E_POINTER); ST32(A1, (uint32_t)o->count); RET(S_OK); }
API(MMDEVAPI, au_CollItem) {
  AuObj *o = P(A0);
  if (!A2) RET(E_POINTER);
  if ((uint32_t)A1 >= (uint32_t)o->count) { ST64(A2, 0); RET(E_INVALIDARG); }
  ST64(A2, (uint64_t)(uintptr_t)new_obj(K_DEVICE));
  RET(S_OK);
}
API(MMDEVAPI, au_DevActivate) {                              /* (this, iid, context, params, out) */
  uint64_t out = A4;
  if (!out) RET(E_POINTER);
  if (d1(A1) != 0x1CB9AD4Cu) { x_log("audio: the program asked the device for interface %08X, which is not provided", d1(A1)); ST64(out, 0); RET(E_NOINTERFACE); }
  ST64(out, (uint64_t)(uintptr_t)new_obj(K_CLIENT));
  RET(S_OK);
}
API(MMDEVAPI, au_DevOpenPropertyStore) { if (!A2) RET(E_POINTER); ST64(A2, (uint64_t)(uintptr_t)new_obj(K_PROPS)); RET(S_OK); }
API(MMDEVAPI, au_DevGetId) {
  if (!A1) RET(E_POINTER);
  wch *w = x_alloc(2 * 64, 1);
  x_u2w("{0.0.0.00000000}.{recomp-host-output}", w, 64);
  ST64(A1, (uint64_t)(uintptr_t)w);
  RET(S_OK);
}
API(MMDEVAPI, au_DevGetState) { if (!A1) RET(E_POINTER); ST32(A1, 1); RET(S_OK); }           /* DEVICE_STATE_ACTIVE */

/* the format the device mixes in: 48000 Hz, stereo, 32-bit float (WAVEFORMATEXTENSIBLE, 40 bytes) */
static void mix_format(unsigned char *f) {
  static const unsigned char sub_float[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
  uint16_t tag = 0xFFFE, ch = 2, align = 8, bits = 32, cb = 22, valid = 32;
  uint32_t rate = 48000, avg = 48000 * 8, mask = 3;
  memset(f, 0, 40);
  memcpy(f, &tag, 2); memcpy(f + 2, &ch, 2); memcpy(f + 4, &rate, 4); memcpy(f + 8, &avg, 4); memcpy(f + 12, &align, 2);
  memcpy(f + 14, &bits, 2); memcpy(f + 16, &cb, 2); memcpy(f + 18, &valid, 2); memcpy(f + 20, &mask, 4); memcpy(f + 24, sub_float, 16);
}
API(MMDEVAPI, au_PropGetCount) { if (!A1) RET(E_POINTER); ST32(A1, 0); RET(S_OK); }
API(MMDEVAPI, au_PropGetValue) {                             /* (this, key {GUID, number}, PROPVARIANT out) */
  if (!A1 || !A2) RET(E_POINTER);
  uint32_t g = d1(A1), pid = *(u32u *)P(A1 + 16);
  unsigned char *v = P(A2);
  memset(v, 0, 24);
  if (g == 0xA45C254Eu && (pid == 14 || pid == 2)) {         /* friendly name, description: a wide string */
    wch *w = x_alloc(2 * 48, 1);
    x_u2w("Speakers (host sound output)", w, 48);
    uint16_t vt = 31; uint64_t p = (uint64_t)(uintptr_t)w;
    memcpy(v, &vt, 2); memcpy(v + 8, &p, 8);
  } else if ((g == 0xF19F064Du || g == 0xE4870E26u) && pid == 0) {   /* the device format: a blob holding a WAVEFORMATEXTENSIBLE */
    unsigned char *f = x_alloc(40, 1);
    mix_format(f);
    uint16_t vt = 65; uint32_t n = 40; uint64_t p = (uint64_t)(uintptr_t)f;
    memcpy(v, &vt, 2); memcpy(v + 8, &n, 4); memcpy(v + 16, &p, 8);
  } else if (g == 0x1DA5D803u && (pid == 0 || pid == 3)) {   /* form factor: speakers (1); physical speakers: front left + right (3) */
    uint16_t vt = 19; uint32_t n = pid == 0 ? 1 : 3;
    memcpy(v, &vt, 2); memcpy(v + 8, &n, 4);
  }
  RET(S_OK);
}

/* ---- audio client ---- */
API(MMDEVAPI, au_GetMixFormat) {
  if (!A1) RET(E_POINTER);
  unsigned char *f = x_alloc(40, 1);
  mix_format(f);
  ST64(A1, (uint64_t)(uintptr_t)f);
  RET(S_OK);
}
API(MMDEVAPI, au_IsFormatSupported) { if (A3) ST64(A3, 0); RET(S_OK); }
API(MMDEVAPI, au_GetDevicePeriod) { if (A1) ST64(A1, 100000); if (A2) ST64(A2, 30000); RET(S_OK); }      /* 10 ms, 3 ms, in 100 ns units */
API(MMDEVAPI, au_GetStreamLatency) { if (!A1) RET(E_POINTER); ST64(A1, 100000); RET(S_OK); }
API(MMDEVAPI, au_Initialize) {                               /* (this, share mode, flags, buffer time, period, format, session) */
  AuObj *s = P(A0);
  const unsigned char *f = P(A5);
  if (!f) RET(E_POINTER);
  uint16_t tag, ch, bits; uint32_t rate;
  memcpy(&tag, f, 2); memcpy(&ch, f + 2, 2); memcpy(&rate, f + 4, 4); memcpy(&bits, f + 14, 2);
  if (tag == 0xFFFE) { uint32_t sub; memcpy(&sub, f + 24, 4); tag = (uint16_t)sub; }
  if (!ch || !rate || !bits) RET(E_INVALIDARG);
  s->rate = (int)rate; s->channels = ch; s->bits = bits; s->is_float = tag == 3; s->block = ch * (bits / 8);
  uint64_t want = (uint64_t)((int64_t)A3 * rate / 10000000);
  uint32_t least = rate / 25;                                /* at least 40 ms: four periods of the pump */
  s->buf_frames = want > least ? (uint32_t)want : least;
  if (s->buf_frames > rate * 2) s->buf_frames = rate * 2;
  s->ring = x_alloc((uint64_t)s->buf_frames * s->block, 1);
  s->scratch = x_alloc((uint64_t)s->buf_frames * s->block, 1);
  s->queued = 0; s->rd = 0; s->init = 1;
  x_log("audio: the program opened the output: %u Hz, %u channels, %u-bit %s, buffer of %u frames (%.0f ms), flags %#x",
        rate, ch, bits, s->is_float ? "float" : "integer", s->buf_frames, 1000.0 * s->buf_frames / rate, (unsigned)A2);
  RET(S_OK);
}
API(MMDEVAPI, au_GetBufferSize) { AuObj *s = P(A0); if (!s->init) RET(AUDCLNT_E_NOT_INITIALIZED); ST32(A1, s->buf_frames); RET(S_OK); }
API(MMDEVAPI, au_GetCurrentPadding) { AuObj *s = P(A0); if (!s->init) RET(AUDCLNT_E_NOT_INITIALIZED); ST32(A1, s->queued); RET(S_OK); }
API(MMDEVAPI, au_SetEventHandle) { AuObj *s = P(A0); s->event = A1; RET(S_OK); }
API(MMDEVAPI, au_Start) {
  AuObj *s = P(A0);
  if (!s->init) RET(AUDCLNT_E_NOT_INITIALIZED);
  if (!s->started) {
    s->started = 1;
    if (pthread_create(&s->th, 0, pump, s) == 0) s->thread_up = 1;
    say_once(1, "the program started the output stream");
  }
  RET(S_OK);
}
static void stop_stream(AuObj *s) {                          /* the pump ends within one period (or one write to the device) */
  s->started = 0;
  if (s->thread_up) { s->thread_up = 0; pthread_join(s->th, 0); }
}
API(MMDEVAPI, au_Stop) { stop_stream(P(A0)); RET(S_OK); }
API(MMDEVAPI, au_Reset) { AuObj *s = P(A0); pthread_mutex_lock(&s->mu); s->queued = 0; s->rd = 0; pthread_mutex_unlock(&s->mu); RET(S_OK); }
API(MMDEVAPI, au_GetService) {                               /* (this, iid, out) */
  AuObj *s = P(A0);
  if (!A2) RET(E_POINTER);
  if (d1(A1) != 0xF294ACFCu) { x_log("audio: the program asked the stream for service %08X, which is not provided", d1(A1)); ST64(A2, 0); RET(E_NOINTERFACE); }
  AuObj *r = new_obj(K_RENDER);
  r->client = s;
  ST64(A2, (uint64_t)(uintptr_t)r);
  RET(S_OK);
}

/* ---- render client ---- */
API(MMDEVAPI, au_GetBuffer) {                                /* (this, frames, out data) */
  AuObj *s = ((AuObj *)P(A0))->client;
  if (!A2) RET(E_POINTER);
  uint32_t n = (uint32_t)A1;
  if (n > s->buf_frames - s->queued) { ST64(A2, 0); RET(AUDCLNT_E_BUFFER_TOO_LARGE); }
  ST64(A2, (uint64_t)(uintptr_t)s->scratch);
  RET(S_OK);
}
API(MMDEVAPI, au_ReleaseBuffer) {                            /* (this, frames written, flags; 2: treat as silence) */
  AuObj *s = ((AuObj *)P(A0))->client;
  uint32_t n = (uint32_t)A1;
  pthread_mutex_lock(&s->mu);
  if (n > s->buf_frames - s->queued) n = s->buf_frames - s->queued;
  if ((uint32_t)A2 & 2) memset(s->scratch, 0, (size_t)n * s->block);
  uint32_t wr = (s->rd + s->queued) % s->buf_frames;
  for (uint32_t i = 0; i < n; i++) memcpy(s->ring + (size_t)((wr + i) % s->buf_frames) * s->block, s->scratch + (size_t)i * s->block, (size_t)s->block);
  s->queued += n;
  pthread_mutex_unlock(&s->mu);
  RET(S_OK);
}

API(OLE32, PropVariantClear) { if (A0) memset(P(A0), 0, 24); RET(S_OK); }   /* strings and blobs handed out above are small and are kept */

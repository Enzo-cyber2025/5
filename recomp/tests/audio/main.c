/* Sound test: a Windows program that plays half a second of a triangle wave through Core Audio
 * (WASAPI), the way a sound engine does: device enumerator -> default device -> audio client ->
 * render client, woken by the device's event. What it prints does not depend on timing. */
#include "../src/mini.h"
IMPORT int CoCreateInstance(const void *clsid, void *outer, uint32_t ctx, const void *iid, void **out);
IMPORT void *CreateEventW(void *sa, int manual, int initial, const void *name);

typedef struct { void **vt; } Obj;
#define M(o, n, type) ((type)((Obj *)(o))->vt[n])
typedef int (*f_ptr)(void *, void **);
typedef int (*f_default)(void *, int, int, void **);
typedef int (*f_activate)(void *, const void *, uint32_t, void *, void **);
typedef int (*f_init)(void *, int, uint32_t, int64_t, int64_t, const void *, const void *);
typedef int (*f_u32)(void *, uint32_t *);
typedef int (*f_handle)(void *, void *);
typedef int (*f_service)(void *, const void *, void **);
typedef int (*f_void)(void *);
typedef int (*f_getbuf)(void *, uint32_t, void **);
typedef int (*f_relbuf)(void *, uint32_t, uint32_t);

static const unsigned char CLSID_ENUM[16] = {0x95, 0x03, 0xDE, 0xBC, 0x2F, 0xE5, 0x7C, 0x46, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E};
static const unsigned char IID_ENUM[16] = {0xD2, 0x64, 0x56, 0xA9, 0x14, 0x96, 0x35, 0x4F, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6};
static const unsigned char IID_CLIENT[16] = {0x4C, 0xAD, 0xB9, 0x1C, 0xFA, 0xDB, 0x32, 0x4C, 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2};
static const unsigned char IID_RENDER[16] = {0xFC, 0xAC, 0x94, 0xF2, 0x46, 0x31, 0x83, 0x44, 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2};

static void show(const char *what, int hr) { out_str(what); out_str(": "); out_hex((uint32_t)hr, 8); out_char('\n'); }

int test_main(void) {
  void *en = 0, *dev = 0, *cl = 0, *rc = 0, *ev;
  unsigned char *fmt = 0;
  show("create enumerator", CoCreateInstance(CLSID_ENUM, 0, 23, IID_ENUM, &en));
  if (!en) return 1;
  show("default output", M(en, 4, f_default)(en, 0, 0, &dev));
  if (!dev) return 1;
  show("activate client", M(dev, 3, f_activate)(dev, IID_CLIENT, 23, 0, &cl));
  if (!cl) return 1;
  show("mix format", M(cl, 8, f_ptr)(cl, (void **)&fmt));
  uint32_t rate = *(uint32_t *)(fmt + 4), ch = *(uint16_t *)(fmt + 2), bits = *(uint16_t *)(fmt + 14);
  out_str("format: "); out_u64(rate); out_str(" Hz, "); out_u64(ch); out_str(" channels, "); out_u64(bits); out_str(" bits\n");
  show("initialize", M(cl, 3, f_init)(cl, 0, 0x40000, 400000, 0, fmt, 0));
  uint32_t size = 0;
  show("buffer size", M(cl, 4, f_u32)(cl, &size));
  out_str("buffer frames: "); out_u64(size); out_char('\n');
  ev = CreateEventW(0, 0, 0, 0);
  show("set event", M(cl, 13, f_handle)(cl, ev));
  show("render service", M(cl, 14, f_service)(cl, IID_RENDER, &rc));
  if (!rc) return 1;
  show("start", M(cl, 10, f_void)(cl));
  uint32_t total = 0, phase = 0, woken = 0;
  while (total < rate / 2) {
    if (WaitForSingleObject(ev, 2000) != 0) break;
    woken++;
    uint32_t pad = 0;
    M(cl, 6, f_u32)(cl, &pad);
    uint32_t room = size - pad;
    float *data = 0;
    if (!room || M(rc, 3, f_getbuf)(rc, room, (void **)&data) != 0 || !data) continue;
    for (uint32_t i = 0; i < room; i++, phase++) {
      int t = (int)(phase % 100);                       /* 480 Hz triangle between -0.5 and 0.5 */
      float v = (float)(t < 50 ? t - 25 : 75 - t) / 50.0f;
      for (uint32_t k = 0; k < ch; k++) data[i * ch + k] = v;
    }
    M(rc, 4, f_relbuf)(rc, room, 0);
    total += room;
  }
  show("stop", M(cl, 11, f_void)(cl));
  out_str("wrote half a second of sound: "); out_str(total >= rate / 2 ? "yes" : "no"); out_char('\n');
  out_str("woken by the device: "); out_str(woken >= 5 ? "yes" : "no"); out_char('\n');
  return 0;
}

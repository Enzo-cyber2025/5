/* Larger Win32 layer, part 5: DirectInput 8 (dinput8.dll). Programs reach it with
 * LoadLibrary + GetProcAddress("DirectInput8Create") and then talk to COM objects, so the
 * objects here are records whose method tables hold addresses of functions of this layer.
 * Provided: the system keyboard (state and buffered events, fed by the scripted keys of
 * part 4) and the system mouse (always at rest: the window messages carry the pointer).
 * No game controllers are reported. */
#include "win32_ext.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define DI_OK 0u
#define DI_E_NOINTERFACE 0x80004002u
#define DI_E_UNSUPPORTED 0x80004001u
#define DI_E_NOTREG 0x80040154u
#define DI_E_INVALID 0x80070057u

unsigned x_vk_to_dik(unsigned vk);                    /* part 4: virtual key -> keyboard scan code (bit 7: extended key) */
static const unsigned char GUID_KEYBOARD[16] = {0x61, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
static const unsigned char GUID_MOUSE[16] = {0x60, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
static const unsigned char GUID_KEY[16] = {0x20, 0x82, 0x72, 0x55, 0x3C, 0xD3, 0xCF, 0x11, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};

typedef struct { uint64_t vtbl; int kind; int refs; uint32_t bufsize; int acquired; unsigned next, id; } DiObj;   /* kind 0: DirectInput, 1: keyboard, 2: mouse; next: first event not read yet */
static pthread_mutex_t g_dl = PTHREAD_MUTEX_INITIALIZER;
static unsigned char g_dik[256];                                    /* keys held, by scan code */
static struct { uint8_t code, down; uint32_t time; } g_ev[256];     /* the last 256 key events; event number n is in slot n & 255 */
static unsigned g_seq, g_kbd_devices, g_delivered;                  /* every keyboard device reads the events at its own pace */
static unsigned g_calls[40];

static const char *const g_dev_methods[32] = {
  "di8dev_QueryInterface", "di8_AddRef", "di8_Release", "di8dev_GetCapabilities", "di8dev_EnumObjects", "di8dev_GetProperty", "di8dev_SetProperty",
  "di8dev_Acquire", "di8dev_Unacquire", "di8dev_GetDeviceState", "di8dev_GetDeviceData", "di8dev_SetDataFormat", "di8dev_SetEventNotification",
  "di8dev_SetCooperativeLevel", "di8dev_GetObjectInfo", "di8dev_GetDeviceInfo", "di8_Ok", "di8_Ok", "di8_Unsupported", "di8_Ok", "di8_Unsupported",
  "di8_Unsupported", "di8_Unsupported", "di8_Ok", "di8_Unsupported", "di8_Ok", "di8_Unsupported", "di8_Ok", "di8_Unsupported", "di8_Unsupported",
  "di8_Unsupported", "di8_Unsupported"};
static const char *const g_di_methods[11] = {
  "di8_QueryInterface", "di8_AddRef", "di8_Release", "di8_CreateDevice", "di8_EnumDevices", "di8_GetDeviceStatus", "di8_Ok", "di8_Ok",
  "di8_Unsupported", "di8_Ok", "di8_Ok"};

static DiObj *new_obj(int kind) {
  const char *const *names = kind ? g_dev_methods : g_di_methods;
  unsigned n = kind ? 32 : 11;
  DiObj *o = x_alloc(sizeof *o, 1);
  uint64_t *vt = x_alloc(8 * n, 1);
  for (unsigned i = 0; i < n; i++) vt[i] = x_proc_address(names[i]);
  o->vtbl = (uint64_t)(uintptr_t)vt; o->kind = kind; o->refs = 1;
  return o;
}

/* a scripted or real key changed: part 4 calls this */
void x_di_key(unsigned vk, int down) {
  unsigned code = x_vk_to_dik(vk);
  if (!code) return;
  pthread_mutex_lock(&g_dl);
  g_dik[code] = down ? 0x80 : 0;
  unsigned k = g_seq & 255;
  g_ev[k].code = (uint8_t)code; g_ev[k].down = down ? 0x80 : 0; g_ev[k].time = (uint32_t)(rt_guest_ns() / 1000000ull);
  g_seq++;
  pthread_mutex_unlock(&g_dl);
}

static void wname(wch *out, const char *s) { x_u2w(s, out, 260); }
static void fill_instance(unsigned char *p, int kind) {          /* DIDEVICEINSTANCEW; the caller's dwSize is kept */
  uint32_t size; memcpy(&size, p, 4);
  if (size < 1100) size = 1100;
  memset(p + 4, 0, size - 4);
  memcpy(p + 4, kind == 1 ? GUID_KEYBOARD : GUID_MOUSE, 16);
  memcpy(p + 20, kind == 1 ? GUID_KEYBOARD : GUID_MOUSE, 16);
  uint32_t type = kind == 1 ? 0x413 : 0x112; memcpy(p + 36, &type, 4);
  wname((wch *)(p + 40), kind == 1 ? "Keyboard" : "Mouse");
  wname((wch *)(p + 560), kind == 1 ? "Keyboard" : "Mouse");
}
static void fill_key_object(unsigned char *p, unsigned code) {   /* DIDEVICEOBJECTINSTANCEW for one key */
  uint32_t size; memcpy(&size, p, 4);
  if (size < 576) size = 576;
  memset(p + 4, 0, size - 4);
  memcpy(p + 4, GUID_KEY, 16);
  uint32_t ofs = code, type = 0x04 | (code << 8); memcpy(p + 20, &ofs, 4); memcpy(p + 24, &type, 4);
  char name[32]; snprintf(name, sizeof name, "Key %02X", code);
  wname((wch *)(p + 32), name);
}
static void note(unsigned slot, const char *what) { if (g_calls[slot]++ < 3) x_log("DirectInput: %s", what); }

API(DINPUT8, DirectInput8Create) {
  if (!A3) RET(DI_E_INVALID);
  DiObj *o = new_obj(0);
  ST64(A3, (uint64_t)(uintptr_t)o);
  x_log("DirectInput8Create: version %#x", (unsigned)A1);
  RET(DI_OK);
}
API(DINPUT8, di8_Ok) { RET(DI_OK); }
API(DINPUT8, di8_Unsupported) { note(0, "a method that is not provided was called"); RET(DI_E_UNSUPPORTED); }
API(DINPUT8, di8_AddRef) { DiObj *o = P(A0); RET(++o->refs); }
API(DINPUT8, di8_Release) { DiObj *o = P(A0); int r = --o->refs; if (r < 0) o->refs = r = 0; RET(r); }   /* records are small and are kept */
API(DINPUT8, di8_QueryInterface) { DiObj *o = P(A0); if (!A2) RET(DI_E_INVALID); o->refs++; ST64(A2, A0); RET(DI_OK); }
API(DINPUT8, di8dev_QueryInterface) { DiObj *o = P(A0); if (!A2) RET(DI_E_INVALID); o->refs++; ST64(A2, A0); RET(DI_OK); }
API(DINPUT8, di8_CreateDevice) {
  const unsigned char *g = P(A1);
  if (!g || !A2) RET(DI_E_INVALID);
  int kind = !memcmp(g, GUID_KEYBOARD, 16) ? 1 : !memcmp(g, GUID_MOUSE, 16) ? 2 : 0;
  if (!kind) { x_log("DirectInput CreateDevice: unknown device %02x%02x%02x%02x...", g[3], g[2], g[1], g[0]); ST64(A2, 0); RET(DI_E_NOTREG); }
  DiObj *o = new_obj(kind);
  if (kind == 1) { o->id = ++g_kbd_devices; o->next = g_seq; }
  ST64(A2, (uint64_t)(uintptr_t)o);
  x_log("DirectInput CreateDevice: %s", kind == 1 ? "keyboard" : "mouse");
  RET(DI_OK);
}
API(DINPUT8, di8_EnumDevices) {
  uint32_t cls = (uint32_t)A1 & 0xFF; uint64_t cb = A2, ref = A3;
  x_log("DirectInput EnumDevices: class %u, flags %#x", cls, (unsigned)(uint32_t)A4);
  static unsigned char inst[1100];
  for (int kind = 2; kind >= 1 && cb; kind--) {
    int want = cls == 0 || (cls == 3 && kind == 1) || (cls == 2 && kind == 2) || cls == (kind == 1 ? 0x13u : 0x12u);
    if (!want) continue;
    uint32_t size = 1100; memcpy(inst, &size, 4);
    fill_instance(inst, kind);
    if (!(uint32_t)rt_guest_call(cb, (uint64_t)(uintptr_t)inst, ref, 0, 0)) break;      /* DIENUM_STOP */
  }
  RET(DI_OK);
}
API(DINPUT8, di8_GetDeviceStatus) {
  const unsigned char *g = P(A1);
  RET(g && (!memcmp(g, GUID_KEYBOARD, 16) || !memcmp(g, GUID_MOUSE, 16)) ? DI_OK : 1u);     /* 1: DI_NOTATTACHED */
}
API(DINPUT8, di8dev_GetCapabilities) {
  DiObj *o = P(A0); unsigned char *p = P(A1);
  if (!p) RET(DI_E_INVALID);
  uint32_t v[11]; memcpy(v, p, 4);
  uint32_t size = v[0] >= 24 && v[0] <= 44 ? v[0] : 44;
  memset(v + 1, 0, 40);
  v[1] = 1;                                           /* attached */
  v[2] = o->kind == 1 ? 0x413 : 0x112; v[3] = o->kind == 1 ? 0 : 3; v[4] = o->kind == 1 ? 256 : 8;
  memcpy(p, v, size);
  note(1, "GetCapabilities");
  RET(DI_OK);
}
API(DINPUT8, di8dev_EnumObjects) {
  DiObj *o = P(A0); uint64_t cb = A1, ref = A2; uint32_t flags = (uint32_t)A3;
  x_log("DirectInput EnumObjects: %s, flags %#x", o->kind == 1 ? "keyboard" : "mouse", flags);
  if (o->kind != 1 || !cb || (flags && !(flags & 0x0C))) RET(DI_OK);      /* keys are buttons */
  static unsigned char obj[576];
  for (unsigned code = 1; code < 256; code++) {
    int known = 0;
    for (unsigned vk = 1; vk < 256 && !known; vk++) known = x_vk_to_dik(vk) == code;
    if (!known) continue;
    uint32_t size = 576; memcpy(obj, &size, 4);
    fill_key_object(obj, code);
    if (!(uint32_t)rt_guest_call(cb, (uint64_t)(uintptr_t)obj, ref, 0, 0)) break;
  }
  RET(DI_OK);
}
API(DINPUT8, di8dev_GetProperty) {
  DiObj *o = P(A0); unsigned char *h = P(A2);
  x_vlog("DirectInput GetProperty: %#llx", (unsigned long long)A1);
  if (A1 == 1 && h) { memcpy(h + 16, &o->bufsize, 4); RET(DI_OK); }       /* DIPROP_BUFFERSIZE */
  RET(DI_E_UNSUPPORTED);
}
API(DINPUT8, di8dev_SetProperty) {
  DiObj *o = P(A0); unsigned char *h = P(A2);
  if (A1 == 1 && h) { memcpy(&o->bufsize, h + 16, 4); x_log("DirectInput SetProperty: buffer of %u events", o->bufsize); }
  else x_vlog("DirectInput SetProperty: %#llx", (unsigned long long)A1);
  RET(DI_OK);
}
API(DINPUT8, di8dev_Acquire) { DiObj *o = P(A0); int was = o->acquired; o->acquired = 1; note(2 + o->kind, o->kind == 1 ? "keyboard acquired" : "mouse acquired"); RET(was ? 1u : DI_OK); }
API(DINPUT8, di8dev_Unacquire) { DiObj *o = P(A0); o->acquired = 0; RET(DI_OK); }
API(DINPUT8, di8dev_GetDeviceState) {
  DiObj *o = P(A0); uint32_t n = (uint32_t)A1; unsigned char *p = P(A2);
  if (!p) RET(DI_E_INVALID);
  memset(p, 0, n);
  if (o->kind == 1) {
    pthread_mutex_lock(&g_dl);
    memcpy(p, g_dik, n < 256 ? n : 256);
    pthread_mutex_unlock(&g_dl);
  }
  if (g_calls[6 + o->kind]++ == 0) x_log("DirectInput GetDeviceState: %s, %u bytes", o->kind == 1 ? "keyboard" : "mouse", n);
  if (o->kind == 1 && n >= 256) {                                         /* report the first changes this reader sees */
    static unsigned char seen[256]; static unsigned said;
    for (unsigned i = 0; i < 256 && said < 60; i++) if (seen[i] != p[i]) { seen[i] = p[i]; said++; x_log("DirectInput state read: key code %#x %s", i, p[i] ? "down" : "up"); }
  }
  RET(DI_OK);
}
API(DINPUT8, di8dev_GetDeviceData) {
  DiObj *o = P(A0); uint32_t each = (uint32_t)A1; unsigned char *out = P(A2); u32u *count = P(A3); uint32_t flags = (uint32_t)A4;
  if (!count) RET(DI_E_INVALID);
  if (g_calls[9 + o->kind]++ == 0) x_log("DirectInput GetDeviceData: %s, %u bytes per event, room for %u, flags %#x", o->kind == 1 ? "keyboard" : "mouse", each, (unsigned)*count, flags);
  uint32_t room = *count, n = 0;
  if (o->kind != 1 || each < 16) { *count = 0; RET(DI_OK); }
  int lost = 0;
  pthread_mutex_lock(&g_dl);
  if (g_seq - o->next > 256) { o->next = g_seq - 256; lost = 1; }
  if (o->bufsize && g_seq - o->next > o->bufsize) { o->next = g_seq - o->bufsize; lost = 1; }
  while (n < room && o->next + n != g_seq) {
    unsigned q = o->next + n, k = q & 255;
    if (out) {
      unsigned char *e = out + (size_t)n * each;
      uint32_t v[4] = {g_ev[k].code, g_ev[k].down, g_ev[k].time, q};
      memset(e, 0, each); memcpy(e, v, 16);
      if (g_delivered++ < 80) x_log("DirectInput event to keyboard %u: key code %#x %s%s", o->id, g_ev[k].code, g_ev[k].down ? "down" : "up", (flags & 1) ? " (peek)" : "");
    }
    n++;
  }
  if (!(flags & 1)) o->next += n;                                         /* 1: DIGDD_PEEK */
  pthread_mutex_unlock(&g_dl);
  *count = n;
  RET(lost ? 1u : DI_OK);                                                  /* 1: DI_BUFFEROVERFLOW */
}
API(DINPUT8, di8dev_SetDataFormat) {
  DiObj *o = P(A0); u32u *f = P(A1);
  if (f) x_log("DirectInput SetDataFormat: %s, %u bytes of state, %u objects", o->kind == 1 ? "keyboard" : "mouse", (unsigned)f[3], (unsigned)f[4]);
  RET(DI_OK);
}
API(DINPUT8, di8dev_SetEventNotification) { note(12, "SetEventNotification (events are not signalled; poll the device)"); RET(DI_OK); }
API(DINPUT8, di8dev_SetCooperativeLevel) { x_log("DirectInput SetCooperativeLevel: flags %#x", (unsigned)(uint32_t)A2); RET(DI_OK); }
API(DINPUT8, di8dev_GetObjectInfo) {
  DiObj *o = P(A0); unsigned char *p = P(A1); uint32_t obj = (uint32_t)A2, how = (uint32_t)A3;
  if (!p || o->kind != 1) RET(DI_E_UNSUPPORTED);
  unsigned code = how == 2 ? (obj >> 8) & 0xFF : obj & 0xFF;               /* 2: by id, 1: by offset */
  fill_key_object(p, code);
  RET(DI_OK);
}
API(DINPUT8, di8dev_GetDeviceInfo) {
  DiObj *o = P(A0); unsigned char *p = P(A1);
  if (!p) RET(DI_E_INVALID);
  fill_instance(p, o->kind);
  RET(DI_OK);
}

/* Controller test: a Windows program that reads a controller through XInput the way games do
 * (LoadLibrary + GetProcAddress, then XInputGetCapabilities and XInputGetState). */
#include "../src/mini.h"
IMPORT void *LoadLibraryA(const char *name);
IMPORT void *GetProcAddress(void *module, const char *name);
typedef uint32_t (*f_state)(uint32_t, void *);
typedef uint32_t (*f_caps)(uint32_t, uint32_t, void *);
#pragma pack(push, 1)
typedef struct { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; } Pad;
typedef struct { uint32_t packet; Pad pad; } State;
typedef struct { uint8_t type, subtype; uint16_t flags; Pad pad; uint16_t left_motor, right_motor; } Caps;
#pragma pack(pop)

int test_main(void) {
  static const char *const names[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll", "xinput_none.dll"};
  void *lib = 0;
  for (int i = 0; i < 4; i++) {
    void *h = LoadLibraryA(names[i]);
    out_str(names[i]); out_str(h ? ": loaded\n" : ": not there\n");
    if (h && !lib) lib = h;
  }
  if (!lib) return 1;
  f_state get = (f_state)GetProcAddress(lib, "XInputGetState");
  f_caps caps = (f_caps)GetProcAddress(lib, "XInputGetCapabilities");
  out_str("functions: "); out_str(get && caps ? "found\n" : "missing\n");
  if (!get || !caps) return 1;
  for (uint32_t n = 0; n < 5; n++) {
    State s; Caps k;
    memset(&s, 0, sizeof s); memset(&k, 0, sizeof k);
    uint32_t rc = caps(n, 0, &k), rs = get(n, &s);
    out_str("controller "); out_i64(n); out_str(": capabilities "); out_i64(rc); out_str(", state "); out_i64(rs);
    if (!rs) {
      out_str(", type "); out_i64(k.type); out_str(", buttons "); out_hex(s.pad.buttons, 4); out_str(", triggers "); out_i64(s.pad.lt); out_char(' '); out_i64(s.pad.rt);
      out_str(", left stick "); out_i64(s.pad.lx); out_char(' '); out_i64(s.pad.ly); out_str(", right stick "); out_i64(s.pad.rx); out_char(' '); out_i64(s.pad.ry);
      out_str(", packet "); out_i64(s.packet);
    }
    out_char('\n');
  }
  return 0;
}

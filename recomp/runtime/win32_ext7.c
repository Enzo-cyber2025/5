/* Larger Win32 layer, part 7: XInput (xinput1_4.dll, xinput1_3.dll, xinput9_1_0.dll), written natively.
 * The program asks for controller number 0..3 and gets its buttons, triggers and sticks. Here there is
 * one controller, number 0, fed by the host: the Android app passes on what a Bluetooth/USB controller
 * sends (x_host_pad_button, x_host_pad_axes). Until the host reports one, the answer is "not connected".
 *   RECOMP_PAD=both     (default) the controller is reported here and the app also presses keys for it
 *   RECOMP_PAD=xinput   reported here only          RECOMP_PAD=keys   keys only, nothing reported here
 *   RECOMP_PAD=test     a controller that is always connected and holds fixed values (tests) */
#include "win32_ext.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ERROR_DEVICE_NOT_CONNECTED 1167
#define ERROR_EMPTY 4306
static struct { int connected; unsigned buttons; int lt, rt, lx, ly, rx, ry; unsigned packet; } g_pad;   /* written by the host thread, read by the program's */
static int g_pad_mode = -1;                      /* 0 both, 1 xinput, 2 keys, 3 test */
static int pad_mode(void) {
  if (g_pad_mode < 0) {
    const char *e = getenv("RECOMP_PAD");
    g_pad_mode = !e || !*e || !strcmp(e, "both") ? 0 : !strcmp(e, "xinput") ? 1 : !strcmp(e, "keys") ? 2 : !strcmp(e, "test") ? 3 : 0;
    if (g_pad_mode == 3) { g_pad.connected = 1; g_pad.buttons = 0x1001; g_pad.lt = 64; g_pad.rt = 255; g_pad.lx = -32768; g_pad.ly = 12345; g_pad.rx = 32767; g_pad.ry = -1; g_pad.packet = 7; }
  }
  return g_pad_mode;
}
int x_pad_keys(void) { int m = pad_mode(); return m == 0 || m == 2; }       /* should the host also press keys for the controller? */
static int clamp16(float v) { int i = (int)(v * 32767.0f); return i > 32767 ? 32767 : i < -32768 ? -32768 : i; }
static int clamp8(float v) { int i = (int)(v * 255.0f + 0.5f); return i > 255 ? 255 : i < 0 ? 0 : i; }
static void pad_seen(void) {
  if (!g_pad.connected) { g_pad.connected = 1; x_log("xinput: a controller is connected (number 0)"); }
  g_pad.packet++;
}
/* mask: XInput button bits (A 0x1000, B 0x2000, X 0x4000, Y 0x8000, shoulders 0x100/0x200, thumbs 0x40/0x80, start 0x10, back 0x20, d-pad 1/2/4/8) */
void x_host_pad_button(unsigned mask, int down) { if (pad_mode() >= 2) return; if (down) g_pad.buttons |= mask; else g_pad.buttons &= ~mask; pad_seen(); }
/* sticks -1..1 with up positive, triggers 0..1 */
void x_host_pad_axes(float lx, float ly, float rx, float ry, float lt, float rt) {
  if (pad_mode() >= 2) return;
  int v[6] = {clamp16(lx), clamp16(ly), clamp16(rx), clamp16(ry), clamp8(lt), clamp8(rt)};
  if (g_pad.connected && v[0] == g_pad.lx && v[1] == g_pad.ly && v[2] == g_pad.rx && v[3] == g_pad.ry && v[4] == g_pad.lt && v[5] == g_pad.rt) return;
  g_pad.lx = v[0]; g_pad.ly = v[1]; g_pad.rx = v[2]; g_pad.ry = v[3]; g_pad.lt = v[4]; g_pad.rt = v[5];
  pad_seen();
}
void x_host_pad_gone(void) { if (g_pad.connected && pad_mode() < 2) { memset(&g_pad, 0, sizeof g_pad); x_log("xinput: the controller is gone"); } }

static int pad_there(uint64_t index) { int m = pad_mode(); return index == 0 && m != 2 && g_pad.connected; }
static void pad_asked(const char *what) {
  static int told;
  if (!told) { told = 1; x_log("xinput: the program uses XInput (first call: %s); controller connected: %s", what, g_pad.connected && pad_mode() != 2 ? "yes" : "no"); }
}
static void put_gamepad(unsigned char *p, unsigned buttons, int lt, int rt, int lx, int ly, int rx, int ry) {   /* XINPUT_GAMEPAD, 12 bytes */
  uint16_t b = (uint16_t)buttons; int16_t s[4] = {(int16_t)lx, (int16_t)ly, (int16_t)rx, (int16_t)ry};
  memcpy(p, &b, 2); p[2] = (unsigned char)lt; p[3] = (unsigned char)rt; memcpy(p + 4, s, 8);
}
static uint32_t get_state(uint64_t index, uint64_t out) {
  pad_asked("XInputGetState");
  if (index > 3) return 160;                                     /* ERROR_BAD_ARGUMENTS */
  if (!pad_there(index)) return ERROR_DEVICE_NOT_CONNECTED;
  unsigned char *p = P(out);
  uint32_t n = g_pad.packet;
  memcpy(p, &n, 4);
  put_gamepad(p + 4, g_pad.buttons, g_pad.lt, g_pad.rt, g_pad.lx, g_pad.ly, g_pad.rx, g_pad.ry);
  return 0;
}
static uint32_t get_caps(uint64_t index, uint64_t out) {
  pad_asked("XInputGetCapabilities");
  if (index > 3) return 160;
  if (!pad_there(index)) return ERROR_DEVICE_NOT_CONNECTED;
  unsigned char *p = P(out);                                     /* XINPUT_CAPABILITIES, 20 bytes */
  memset(p, 0, 20);
  p[0] = 1; p[1] = 1;                                            /* a gamepad */
  put_gamepad(p + 4, 0xF3FF, 255, 255, 32767, 32767, 32767, 32767);   /* everything it has, as resolution */
  return 0;
}
static uint32_t set_state(uint64_t index) { if (index > 3) return 160; return pad_there(index) ? 0 : ERROR_DEVICE_NOT_CONNECTED; }   /* no vibration motor is driven */
static uint32_t battery(uint64_t index, uint64_t out) {
  if (index > 3) return 160;
  if (!pad_there(index)) return ERROR_DEVICE_NOT_CONNECTED;
  unsigned char *p = P(out); p[0] = 1; p[1] = 3;                 /* wired, full */
  return 0;
}
#define XI(dll) \
  API(dll, XInputGetState) { RET(get_state(A0, A1)); } \
  API(dll, XInputSetState) { RET(set_state(A0)); } \
  API(dll, XInputGetCapabilities) { RET(get_caps(A0, A2)); } \
  API(dll, XInputEnable) { RET(0); } \
  API(dll, XInputGetBatteryInformation) { RET(battery(A0, A2)); } \
  API(dll, XInputGetKeystroke) { RET(A0 <= 3 || A0 == 255 ? (g_pad.connected ? ERROR_EMPTY : ERROR_DEVICE_NOT_CONNECTED) : 160); } \
  API(dll, XInputGetDSoundAudioDeviceGuids) { RET(ERROR_DEVICE_NOT_CONNECTED); } \
  API(dll, XInputGetAudioDeviceIds) { RET(ERROR_DEVICE_NOT_CONNECTED); }
XI(XINPUT1_4)

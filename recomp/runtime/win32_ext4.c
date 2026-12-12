/* Larger Win32 layer, part 4: windows and messages. There is no desktop: windows are
 * records, a window procedure is called for the messages a program needs to see while it
 * creates and shows its window, and posted messages go through one queue filtered by the
 * thread that owns the target window. */
#include "win32_ext.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define MAXCLS 128
#define MAXWND 512
typedef struct { char name[96]; uint64_t proc; int extra; } WClass;
typedef struct {
  int used; WClass *cls; uint64_t proc, userdata, style, exstyle, id, parent, hinst;
  int x, y, w, h, visible; uint32_t tid; unsigned char extra[128];
} Wnd;
typedef struct QMsg { struct QMsg *next; uint64_t hwnd; uint32_t msg, tid; uint64_t wp, lp; int32_t px, py; uint32_t time, posted; int scripted; } QMsg;
static int g_cur_x = -1, g_cur_y, g_lbutton, g_rbutton;   /* pointer position on the screen, buttons held */
static uint32_t g_msgpos;                                 /* pointer position of the message taken last */
static uint64_t g_capture;
static uint32_t g_msgtime;                                /* time of the message taken last */
static int g_scripted;                                    /* set while the input script posts */
static unsigned g_in_taken, g_in_wait_max, g_pumps, g_pump_tid;   /* scripted messages taken, longest wait in the queue (ms), empty polls */
static int g_pace;                                        /* "pace N": message polls may lead presented frames by N at most */
unsigned long rt_frames_presented; unsigned rt_present_tid;       /* kept by the OpenGL layer */
static uint32_t now_ms(void) { return (uint32_t)(rt_guest_ns() / 1000000ull); }   /* message times are on the program's clock */
static uint32_t host_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint32_t)((uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000); }
static unsigned g_n_getpos, g_n_setpos, g_n_msgpos, g_n_curinfo, g_n_capture, g_n_keystate, g_n_kbstate;   /* how the program reads the pointer and keys */
static int g_set_x, g_set_y;
static WClass g_cls[MAXCLS]; static int g_ncls;
static Wnd g_wnd[MAXWND];
static QMsg *g_qh, *g_qt;
static pthread_mutex_t g_ql = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qc = PTHREAD_COND_INITIALIZER;
static uint64_t g_focus;

static int screen_w(void) { const char *e = getenv("RECOMP_WIDTH"); return e ? atoi(e) : 1280; }
static int screen_h(void) { const char *e = getenv("RECOMP_HEIGHT"); return e ? atoi(e) : 720; }
static uint32_t my_tid(void) { return (uint32_t)w32_GetCurrentThreadId(); }
#define HWND_OF(i) (0x00010100ull + (uint64_t)(i) * 4)
static Wnd *wnd(uint64_t h) {
  if (h < 0x10100 || h >= HWND_OF(MAXWND) || (h & 3)) return 0;
  Wnd *w = &g_wnd[(h - 0x10100) / 4];
  return w->used ? w : 0;
}
static uint64_t call_proc(uint64_t proc, uint64_t hwnd, uint64_t msg, uint64_t wp, uint64_t lp) {
  if (!proc) return 0;
  return w32_host_call(proc, hwnd, msg, wp, lp);
}
static uint64_t send(uint64_t hwnd, uint64_t msg, uint64_t wp, uint64_t lp) { Wnd *w = wnd(hwnd); return w ? call_proc(w->proc, hwnd, msg, wp, lp) : 0; }

/* ---- classes ---- */
static void cls_name(uint64_t p, int wide, char *out, size_t n) {
  if (p < 0x10000) snprintf(out, n, "#%u", (unsigned)p);
  else if (wide) x_w2u(P(p), -1, out, n);
  else snprintf(out, n, "%s", (const char *)P(p));
}
static WClass *cls_find(const char *name) {
  for (int i = 0; i < g_ncls; i++) if (!strcasecmp(g_cls[i].name, name)) return &g_cls[i];
  if (name[0] == '#') { unsigned a = (unsigned)atoi(name + 1); if (a >= 0xC000 && a < 0xC000u + (unsigned)g_ncls) return &g_cls[a - 0xC000]; }
  return 0;
}
static uint64_t cls_register(uint64_t name, int wide, uint64_t proc, int extra) {
  char nm[96];
  cls_name(name, wide, nm, sizeof nm);
  if (cls_find(nm)) { x_seterr(1410); return 0; }
  if (g_ncls >= MAXCLS) return 0;
  WClass *k = &g_cls[g_ncls];
  snprintf(k->name, sizeof k->name, "%s", nm); k->proc = proc; k->extra = extra;
  x_log("window class \"%s\" registered", nm);
  return 0xC000u + (unsigned)g_ncls++;
}
API(USER32, RegisterClassExW) { unsigned char *k = P(A0); RET(cls_register(*(u64u *)(k + 64), 1, *(u64u *)(k + 8), (int)*(u32u *)(k + 20))); }
API(USER32, RegisterClassExA) { unsigned char *k = P(A0); RET(cls_register(*(u64u *)(k + 64), 0, *(u64u *)(k + 8), (int)*(u32u *)(k + 20))); }
API(USER32, RegisterClassW) { unsigned char *k = P(A0); RET(cls_register(*(u64u *)(k + 64), 1, *(u64u *)(k + 8), (int)*(u32u *)(k + 20))); }
API(USER32, RegisterClassA) { unsigned char *k = P(A0); RET(cls_register(*(u64u *)(k + 64), 0, *(u64u *)(k + 8), (int)*(u32u *)(k + 20))); }
API(USER32, UnregisterClassW) { char nm[96]; cls_name(A0, 1, nm, sizeof nm); WClass *k = cls_find(nm); if (k) k->name[0] = 0; RET(k != 0); }
API(USER32, UnregisterClassA) { char nm[96]; cls_name(A0, 0, nm, sizeof nm); WClass *k = cls_find(nm); if (k) k->name[0] = 0; RET(k != 0); }
API(USER32, GetClassInfoW) { char nm[96]; cls_name(A1, 1, nm, sizeof nm); WClass *k = cls_find(nm); if (!k) { x_seterr(1411); RET(0); } memset(P(A2), 0, 72); *(u64u *)((char *)P(A2) + 8) = k->proc; RET(1); }
API(USER32, GetClassInfoExW) { char nm[96]; cls_name(A1, 1, nm, sizeof nm); WClass *k = cls_find(nm); if (!k) { x_seterr(1411); RET(0); } *(u64u *)((char *)P(A2) + 8) = k->proc; RET(1); }
API(USER32, GetClassNameW) { Wnd *w = wnd(A0); if (!w || !w->cls) { if (A2) *(wch *)P(A1) = 0; RET(0); } RET(x_u2w(w->cls->name, P(A1), A2)); }

/* ---- windows ---- */
static void show(uint64_t h, Wnd *w) {
  if (w->visible) return;
  w->visible = 1;
  send(h, 0x18, 1, 0);                                      /* WM_SHOWWINDOW */
  if (!w->parent) {
    g_focus = h;
    send(h, 0x1C, 1, 0);                                    /* WM_ACTIVATEAPP */
    send(h, 0x86, 1, 0);                                    /* WM_NCACTIVATE */
    send(h, 0x06, 1, 0);                                    /* WM_ACTIVATE */
    send(h, 0x07, 0, 0);                                    /* WM_SETFOCUS */
  }
  send(h, 0x05, 0, ((uint64_t)(uint16_t)w->h << 16) | (uint16_t)w->w);   /* WM_SIZE */
  send(h, 0x03, 0, 0);                                      /* WM_MOVE */
}
static uint64_t create_window(CPU *c, int wide) {
  char cn[96], title[200] = "";
  cls_name(A1, wide, cn, sizeof cn);
  if (A2) { if (wide) x_w2u(P(A2), -1, title, sizeof title); else snprintf(title, sizeof title, "%s", (const char *)P(A2)); }
  int i = 0;
  while (i < MAXWND && g_wnd[i].used) i++;
  if (i == MAXWND) return 0;
  Wnd *w = &g_wnd[i];
  memset(w, 0, sizeof *w);
  w->used = 1; w->cls = cls_find(cn); w->proc = w->cls ? w->cls->proc : 0;
  w->exstyle = A0; w->style = A3; w->parent = A8; w->id = A9; w->hinst = A10; w->tid = my_tid();
  int32_t x = (int32_t)A4, y = (int32_t)A5, cw = (int32_t)A6, ch = (int32_t)A7;
  w->x = x == (int32_t)0x80000000 || !w->parent ? 0 : x; w->y = y == (int32_t)0x80000000 || !w->parent ? 0 : y;   /* a top-level window sits at the screen origin */
  w->w = cw == (int32_t)0x80000000 || cw <= 0 ? screen_w() : cw; w->h = ch == (int32_t)0x80000000 || ch <= 0 ? screen_h() : ch;
  uint64_t h = HWND_OF(i);
  x_log("CreateWindowEx class \"%s\" title \"%s\" %dx%d style %#x%s -> %#llx", cn, title, w->w, w->h, (unsigned)w->style, w->cls ? "" : " (system class, no window procedure)", (unsigned long long)h);
  uint64_t cs[10];                                           /* CREATESTRUCT */
  cs[0] = A11; cs[1] = A10; cs[2] = A9; cs[3] = A8;
  cs[4] = ((uint64_t)(uint32_t)w->w << 32) | (uint32_t)w->h; cs[5] = ((uint64_t)(uint32_t)w->x << 32) | (uint32_t)w->y;
  cs[6] = (uint32_t)A3; cs[7] = A2; cs[8] = A1; cs[9] = (uint32_t)A0;
  if (w->proc) {
    if (!call_proc(w->proc, h, 0x81, 0, (uint64_t)cs)) { x_log("window refused in WM_NCCREATE"); w->used = 0; return 0; }
    if ((int64_t)call_proc(w->proc, h, 0x01, 0, (uint64_t)cs) == -1) { x_log("window refused in WM_CREATE"); w->used = 0; return 0; }
  }
  if (w->style & 0x10000000u) show(h, w);                    /* WS_VISIBLE */
  return h;
}
API(USER32, CreateWindowExW) { RET(create_window(c, 1)); }
API(USER32, CreateWindowExA) { RET(create_window(c, 0)); }
API(USER32, ShowWindow) { Wnd *w = wnd(A0); if (!w) RET(0); int was = w->visible; if ((uint32_t)A1) show(A0, w); else w->visible = 0; RET(was); }
API(USER32, DestroyWindow) {
  Wnd *w = wnd(A0);
  if (!w) RET(0);
  send(A0, 0x02, 0, 0); send(A0, 0x82, 0, 0);                /* WM_DESTROY, WM_NCDESTROY */
  w->used = 0;
  if (g_focus == A0) g_focus = 0;
  RET(1);
}
API(USER32, IsWindow) { RET(wnd(A0) != 0); }
API(USER32, IsWindowVisible) { Wnd *w = wnd(A0); RET(w && w->visible); }
API(USER32, GetParent) { Wnd *w = wnd(A0); RET(w ? w->parent : 0); }
API(USER32, GetAncestor) { Wnd *w = wnd(A0); uint64_t h = A0; while (w && w->parent && wnd(w->parent)) { h = w->parent; w = wnd(h); } RET(h); }
API(USER32, GetWindow) { RET(0); }
API(USER32, BringWindowToTop) { RET(1); }
API(USER32, SetForegroundWindow) { if (wnd(A0)) g_focus = A0; RET(1); }
API(USER32, SetFocus) { uint64_t old = g_focus; if (wnd(A0)) g_focus = A0; RET(old); }
API(USER32, SetActiveWindow) { uint64_t old = g_focus; if (wnd(A0)) g_focus = A0; RET(old); }
API(USER32, GetForegroundWindow) { RET(g_focus); }
API(USER32, GetActiveWindow) { RET(g_focus); }
API(USER32, GetFocus) { RET(g_focus); }
API(USER32, GetWindowThreadProcessId) { Wnd *w = wnd(A0); if (A1) *(u32u *)P(A1) = (uint32_t)getpid(); RET(w ? w->tid : 0); }
static uint64_t long_ptr(Wnd *w, int idx, uint64_t *set) {
  uint64_t *slot = 0, old;
  switch (idx) {
    case -4: slot = &w->proc; break; case -6: slot = &w->hinst; break; case -8: slot = &w->parent; break; case -12: slot = &w->id; break;
    case -16: slot = &w->style; break; case -20: slot = &w->exstyle; break; case -21: slot = &w->userdata; break;
  }
  if (slot) { old = *slot; if (set) *slot = *set; return old; }
  if (idx < 0 || idx + 8 > (int)sizeof w->extra) return 0;
  memcpy(&old, w->extra + idx, 8);
  if (set) memcpy(w->extra + idx, set, 8);
  return old;
}
API(USER32, GetWindowLongPtrW) { Wnd *w = wnd(A0); RET(w ? long_ptr(w, (int32_t)A1, 0) : 0); }
API(USER32, GetWindowLongPtrA) { Wnd *w = wnd(A0); RET(w ? long_ptr(w, (int32_t)A1, 0) : 0); }
API(USER32, SetWindowLongPtrW) { Wnd *w = wnd(A0); uint64_t v = A2; RET(w ? long_ptr(w, (int32_t)A1, &v) : 0); }
API(USER32, SetWindowLongPtrA) { Wnd *w = wnd(A0); uint64_t v = A2; RET(w ? long_ptr(w, (int32_t)A1, &v) : 0); }
API(USER32, GetWindowLongW) { Wnd *w = wnd(A0); RET(w ? (uint32_t)long_ptr(w, (int32_t)A1, 0) : 0); }
API(USER32, GetWindowLongA) { Wnd *w = wnd(A0); RET(w ? (uint32_t)long_ptr(w, (int32_t)A1, 0) : 0); }
API(USER32, SetWindowLongW) { Wnd *w = wnd(A0); if (!w) RET(0); uint64_t v = (long_ptr(w, (int32_t)A1, 0) & ~0xFFFFFFFFull) | (uint32_t)A2; RET((uint32_t)long_ptr(w, (int32_t)A1, &v)); }
API(USER32, SetWindowLongA) { imp_USER32_SetWindowLongW(c); }
static void put_rect(uint64_t p, int l, int t, int r, int b) { u32u *q = P(p); q[0] = (uint32_t)l; q[1] = (uint32_t)t; q[2] = (uint32_t)r; q[3] = (uint32_t)b; }
API(USER32, GetClientRect) { Wnd *w = wnd(A0); if (w) put_rect(A1, 0, 0, w->w, w->h); else put_rect(A1, 0, 0, screen_w(), screen_h()); RET(1); }
API(USER32, GetWindowRect) { Wnd *w = wnd(A0); if (w) put_rect(A1, w->x, w->y, w->x + w->w, w->y + w->h); else put_rect(A1, 0, 0, screen_w(), screen_h()); RET(1); }
static void resize(uint64_t h, Wnd *w, int x, int y, int cw, int ch, int move, int size) {
  if (move && w->parent) { w->x = x; w->y = y; }
  if (size && (cw != w->w || ch != w->h)) {
    w->w = cw; w->h = ch;
    if (w->visible) send(h, 0x05, 0, ((uint64_t)(uint16_t)ch << 16) | (uint16_t)cw);
  }
}
API(USER32, SetWindowPos) {
  Wnd *w = wnd(A0);
  if (!w) RET(0);
  uint32_t fl = (uint32_t)AN(6);
  resize(A0, w, (int32_t)A2, (int32_t)A3, (int32_t)AN(4), (int32_t)AN(5), !(fl & 2), !(fl & 1));
  if (fl & 0x40) show(A0, w);
  if (fl & 0x80) w->visible = 0;
  RET(1);
}
API(USER32, MoveWindow) { Wnd *w = wnd(A0); if (!w) RET(0); resize(A0, w, (int32_t)A1, (int32_t)A2, (int32_t)A3, (int32_t)AN(4), 1, 1); RET(1); }

/* ---- messages ---- */
static void post(uint64_t hwnd, uint32_t tid, uint32_t msg, uint64_t wp, uint64_t lp) {
  QMsg *m = calloc(1, sizeof *m);
  m->hwnd = hwnd; m->tid = tid; m->msg = msg; m->wp = wp; m->lp = lp; m->px = g_cur_x < 0 ? 0 : g_cur_x; m->py = g_cur_y;
  m->time = now_ms(); m->posted = host_ms(); m->scripted = g_scripted;
  pthread_mutex_lock(&g_ql);
  if (msg == 0x200 && g_qt && g_qt->msg == 0x200 && g_qt->hwnd == hwnd && g_qt->tid == tid) {   /* pointer moves do not pile up: the newest position replaces the waiting one */
    g_qt->wp = wp; g_qt->lp = lp; g_qt->px = m->px; g_qt->py = m->py;
    pthread_mutex_unlock(&g_ql);
    free(m);
    return;
  }
  if (g_qt) g_qt->next = m; else g_qh = m;
  g_qt = m;
  pthread_cond_broadcast(&g_qc);
  pthread_mutex_unlock(&g_ql);
}
/* ---- pointer, keyboard and scripted input ----
 * Unattended runs feed input as text commands, one per line (or separated by ';'):
 *   click X Y | click | move X Y | rel DX DY | sync X Y | press | release | rpress | rrelease | wheel N | tap X Y | hkey VK |
 *   key VK | down VK | up VK | text some words | wait SECONDS | stat | clock RATE | minfps N | pace N
 * RECOMP_INPUT holds commands to run from the start; RECOMP_INPUT_FILE names a file that
 * is followed while the program runs, so commands can be added live. */
static unsigned char g_keys[256];
static const struct { unsigned char vk, scan, ext; } g_scan[] = {
  {0x1B, 0x01, 0}, {0x08, 0x0E, 0}, {0x09, 0x0F, 0}, {0x0D, 0x1C, 0}, {0x20, 0x39, 0}, {0x10, 0x2A, 0}, {0x11, 0x1D, 0}, {0x12, 0x38, 0},
  {0xA0, 0x2A, 0}, {0xA1, 0x36, 0}, {0xA2, 0x1D, 0}, {0xA3, 0x1D, 1}, {0x14, 0x3A, 0},
  {'1', 0x02, 0}, {'2', 0x03, 0}, {'3', 0x04, 0}, {'4', 0x05, 0}, {'5', 0x06, 0}, {'6', 0x07, 0}, {'7', 0x08, 0}, {'8', 0x09, 0}, {'9', 0x0A, 0}, {'0', 0x0B, 0},
  {'Q', 0x10, 0}, {'W', 0x11, 0}, {'E', 0x12, 0}, {'R', 0x13, 0}, {'T', 0x14, 0}, {'Y', 0x15, 0}, {'U', 0x16, 0}, {'I', 0x17, 0}, {'O', 0x18, 0}, {'P', 0x19, 0},
  {'A', 0x1E, 0}, {'S', 0x1F, 0}, {'D', 0x20, 0}, {'F', 0x21, 0}, {'G', 0x22, 0}, {'H', 0x23, 0}, {'J', 0x24, 0}, {'K', 0x25, 0}, {'L', 0x26, 0},
  {'Z', 0x2C, 0}, {'X', 0x2D, 0}, {'C', 0x2E, 0}, {'V', 0x2F, 0}, {'B', 0x30, 0}, {'N', 0x31, 0}, {'M', 0x32, 0},
  {0x70, 0x3B, 0}, {0x71, 0x3C, 0}, {0x72, 0x3D, 0}, {0x73, 0x3E, 0}, {0x74, 0x3F, 0}, {0x75, 0x40, 0}, {0x76, 0x41, 0}, {0x77, 0x42, 0}, {0x78, 0x43, 0}, {0x79, 0x44, 0}, {0x7A, 0x57, 0}, {0x7B, 0x58, 0},
  {0x26, 0x48, 1}, {0x25, 0x4B, 1}, {0x27, 0x4D, 1}, {0x28, 0x50, 1}, {0x21, 0x49, 1}, {0x22, 0x51, 1}, {0x24, 0x47, 1}, {0x23, 0x4F, 1}, {0x2D, 0x52, 1}, {0x2E, 0x53, 1},
  {0xBD, 0x0C, 0}, {0xBB, 0x0D, 0}, {0xDB, 0x1A, 0}, {0xDD, 0x1B, 0}, {0xBA, 0x27, 0}, {0xDE, 0x28, 0}, {0xC0, 0x29, 0}, {0xDC, 0x2B, 0}, {0xBC, 0x33, 0}, {0xBE, 0x34, 0}, {0xBF, 0x35, 0},
  /* the rest of a PC keyboard (the app's on-screen keyboard has every key): Alt left and right, the Windows and menu keys, Print Screen,
     Scroll Lock, Pause, Num Lock and the number pad */
  {0xA4, 0x38, 0}, {0xA5, 0x38, 1}, {0x5B, 0x5B, 1}, {0x5C, 0x5C, 1}, {0x5D, 0x5D, 1}, {0x2C, 0x37, 1}, {0x91, 0x46, 0}, {0x13, 0x45, 1}, {0x90, 0x45, 0},
  {0x6A, 0x37, 0}, {0x6D, 0x4A, 0}, {0x6B, 0x4E, 0}, {0x6F, 0x35, 1}, {0x6E, 0x53, 0},
  {0x67, 0x47, 0}, {0x68, 0x48, 0}, {0x69, 0x49, 0}, {0x64, 0x4B, 0}, {0x65, 0x4C, 0}, {0x66, 0x4D, 0}, {0x61, 0x4F, 0}, {0x62, 0x50, 0}, {0x63, 0x51, 0}, {0x60, 0x52, 0},
};
static uint32_t vk_char(uint32_t vk) {                 /* the character a key types without Shift (MapVirtualKey, type 2); 0: none */
  static const struct { unsigned char vk; char ch; } t[] = {{0xBA, ';'}, {0xBB, '='}, {0xBC, ','}, {0xBD, '-'}, {0xBE, '.'}, {0xBF, '/'}, {0xC0, '`'}, {0xDB, '['}, {0xDC, '\\'}, {0xDD, ']'}, {0xDE, '\''},
                                                    {0x6A, '*'}, {0x6B, '+'}, {0x6D, '-'}, {0x6E, '.'}, {0x6F, '/'}};
  if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == ' ') return vk;
  if (vk >= 0x60 && vk <= 0x69) return '0' + (vk - 0x60);
  for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i].vk == vk) return (uint32_t)(unsigned char)t[i].ch;
  return 0;
}
static uint32_t key_lparam(unsigned vk, int up) {
  uint32_t lp = 1;
  for (unsigned i = 0; i < sizeof g_scan / sizeof g_scan[0]; i++)
    if (g_scan[i].vk == vk) { lp |= (uint32_t)g_scan[i].scan << 16 | (uint32_t)g_scan[i].ext << 24; break; }
  return up ? lp | 0xC0000000u : lp;
}
API(USER32, MapVirtualKeyW) {
  uint32_t code = (uint32_t)A0, type = (uint32_t)A1;
  for (unsigned i = 0; i < sizeof g_scan / sizeof g_scan[0]; i++) {
    if ((type == 0 || type == 4) && g_scan[i].vk == code) RET(g_scan[i].scan);
    if ((type == 1 || type == 3) && g_scan[i].scan == (code & 0xFF) && g_scan[i].vk < 0xA0 && !g_scan[i].ext && !(g_scan[i].vk >= 0x60 && g_scan[i].vk <= 0x69) && g_scan[i].vk != 0x6E) RET(g_scan[i].vk);
  }
  if (type == 2) RET(vk_char(code));
  RET(0);
}
unsigned x_vk_to_dik(unsigned vk) {                     /* DirectInput key code: scan code, bit 7 set for extended keys */
  for (unsigned i = 0; i < sizeof g_scan / sizeof g_scan[0]; i++)
    if (g_scan[i].vk == vk) return g_scan[i].scan | (g_scan[i].ext ? 0x80u : 0u);
  return 0;
}
void x_di_key(unsigned vk, int down);                  /* part 5: DirectInput keyboard */
static void input_key(uint64_t h, Wnd *w, unsigned vk, int down, int up) {
  unsigned side = vk >= 0x10 && vk <= 0x12 ? 0xA0 + (vk - 0x10) * 2 : 0;   /* Shift, Ctrl, Alt: Windows also shows the left key of the pair as held */
  if (down) { g_keys[vk & 255] = 1; if (side) g_keys[side] = 1; x_di_key(vk, 1); post(h, w->tid, 0x100, vk, key_lparam(vk, 0)); }
  if (down && up) usleep(350000);
  if (up) { g_keys[vk & 255] = 0; if (side) g_keys[side] = 0; x_di_key(vk, 0); post(h, w->tid, 0x101, vk, key_lparam(vk, 1)); }
}
API(USER32, keybd_event) {                             /* a program presses a key itself */
  unsigned vk = (unsigned)A0 & 255; int up = ((uint32_t)A2 & 2) != 0;
  Wnd *w = wnd(g_focus);
  g_keys[vk] = !up; x_di_key(vk, !up);
  if (w) post(g_focus, w->tid, up ? 0x101 : 0x100, vk, key_lparam(vk, up));
  RET(0);
}
static uint32_t g_t0, g_t0v;
static int g_game_x, g_game_y, g_game_known;           /* where the program draws its own pointer, as far as the script can tell */
void x_host_key(unsigned vk, int down);
void x_host_touch(int action, int x, int y);
static void input_do(char *cmd) {
  while (*cmd == ' ') cmd++;
  char *end = cmd + strlen(cmd);
  while (end > cmd && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) *--end = 0;
  if (!*cmd || *cmd == '#') return;
  double secs = 0; int x = 0, y = 0, vk = 0;
  if (sscanf(cmd, "wait %lf", &secs) == 1) { usleep((useconds_t)(secs * 1e6)); return; }
  uint64_t h = g_focus;
  Wnd *w = wnd(h);
  if (!w) { x_log("input \"%s\": no window has the focus", cmd); return; }
  {
    int waiting = 0;
    pthread_mutex_lock(&g_ql);
    for (QMsg *m = g_qh; m; m = m->next) waiting++;
    pthread_mutex_unlock(&g_ql);
    x_log("input: %s   [second %.1f; program clock %.1f s; pointer %d,%d (program's %d,%d); frames %lu; since the last command: messages taken %u, longest wait %u ms, waiting %d; "
          "SetCursorPos %u, GetCursorInfo %u, message pos/time %u, SetCapture %u, key state %u]",
          cmd, (double)(host_ms() - g_t0) / 1000.0, (double)(now_ms() - g_t0v) / 1000.0, g_cur_x, g_cur_y, g_game_x, g_game_y, rt_frames_presented, g_in_taken, g_in_wait_max, waiting,
          g_n_setpos, g_n_curinfo, g_n_msgpos, g_n_capture, g_n_keystate + g_n_kbstate + g_n_getpos);
  }
  g_n_getpos = g_n_setpos = g_n_msgpos = g_n_curinfo = g_n_capture = g_n_keystate = g_n_kbstate = 0; g_in_taken = g_in_wait_max = 0;
  if (sscanf(cmd, "pace %d", &vk) == 1) { g_pace = vk; return; }
  if (sscanf(cmd, "clock %lf", &secs) == 1) { rt_guest_clock_rate(secs, 0); return; }      /* fixed rate of the program's clock */
  if (sscanf(cmd, "minfps %lf", &secs) == 1) { rt_guest_clock_rate(0, secs); return; }     /* slow the clock so the program sees at least this many frames per second */
  if (!strcmp(cmd, "stat")) return;
  if (sscanf(cmd, "tap %d %d", &x, &y) == 2) { x_host_touch(0, x, y); usleep(120000); x_host_touch(2, x, y); return; }   /* as a finger on a touch screen */
  if (sscanf(cmd, "hkey %i", &vk) == 1) { x_host_key((unsigned)vk, 1); usleep(60000); x_host_key((unsigned)vk, 0); return; }  /* as a short press of an on-screen key */
  if (sscanf(cmd, "key %i", &vk) == 1) { input_key(h, w, (unsigned)vk, 1, 1); return; }
  if (sscanf(cmd, "down %i", &vk) == 1) { input_key(h, w, (unsigned)vk, 1, 0); return; }
  if (sscanf(cmd, "up %i", &vk) == 1) { input_key(h, w, (unsigned)vk, 0, 1); return; }
  if (!strncmp(cmd, "text ", 5)) {
    for (const unsigned char *t = (const unsigned char *)cmd + 5; *t; t++) {
      unsigned ch = *t, k = ch >= 'a' && ch <= 'z' ? ch - 32 : ch;
      post(h, w->tid, 0x100, k, key_lparam(k, 0));
      post(h, w->tid, 0x102, ch, key_lparam(k, 0));
      usleep(120000);
      post(h, w->tid, 0x101, k, key_lparam(k, 1));
      usleep(120000);
    }
    return;
  }
  uint64_t held = (g_lbutton ? 1 : 0) | (g_rbutton ? 2 : 0);
  #define LP_AT(px, py) (((uint64_t)(uint16_t)(py) << 16) | (uint16_t)(px))
  if (!strcmp(cmd, "press")) { g_lbutton = 1; post(h, w->tid, 0x201, 1, LP_AT(g_cur_x, g_cur_y)); return; }
  if (!strcmp(cmd, "release")) { g_lbutton = 0; post(h, w->tid, 0x202, 0, LP_AT(g_cur_x, g_cur_y)); return; }
  if (!strcmp(cmd, "rpress")) { g_rbutton = 1; post(h, w->tid, 0x204, 2, LP_AT(g_cur_x, g_cur_y)); return; }
  if (!strcmp(cmd, "rrelease")) { g_rbutton = 0; post(h, w->tid, 0x205, 0, LP_AT(g_cur_x, g_cur_y)); return; }
  if (sscanf(cmd, "wheel %d", &x) == 1) { post(h, w->tid, 0x20A, (uint64_t)(uint32_t)((x * 120) << 16), LP_AT(g_cur_x, g_cur_y)); return; }
  int click = !strcmp(cmd, "click"), moving = 0;
  if (!g_game_known) { g_game_known = 1; g_game_x = g_cur_x; g_game_y = g_cur_y; }
  if (sscanf(cmd, "sync %d %d", &x, &y) == 2) { g_game_x = x; g_game_y = y; return; }   /* tell where the program draws its pointer */
  if (sscanf(cmd, "click %d %d", &x, &y) == 2) click = moving = 1;
  else if (sscanf(cmd, "move %d %d", &x, &y) == 2) moving = 1;
  else if (sscanf(cmd, "rel %d %d", &x, &y) == 2) { x += g_game_x; y += g_game_y; moving = 1; }
  if (!click && !moving) { x_log("input: command not understood"); return; }
  if (moving) {
    /* X Y is where the program's own pointer should go. A program that warps the system pointer (back to the
     * centre, say) follows the movement, not the position, so the pointer is moved by the difference. */
    int dx = x - g_game_x, dy = y - g_game_y;
    int steps = (abs(dx) > abs(dy) ? abs(dx) : abs(dy)) / 40 + 1;
    for (int i = 1; i <= steps; i++) {                 /* in steps, as a hand would */
      int sx = dx * i / steps - dx * (i - 1) / steps, sy = dy * i / steps - dy * (i - 1) / steps;
      g_cur_x += sx; g_cur_y += sy;
      g_game_x += sx; g_game_y += sy;
      post(h, w->tid, 0x200, held, LP_AT(g_cur_x, g_cur_y));
      usleep(60000);
    }
    if (g_game_x < 0) g_game_x = 0; if (g_game_y < 0) g_game_y = 0;
    if (g_game_x >= screen_w()) g_game_x = screen_w() - 1; if (g_game_y >= screen_h()) g_game_y = screen_h() - 1;
  }
  if (click) {
    usleep(1200000);
    g_lbutton = 1; post(h, w->tid, 0x201, 1, LP_AT(g_cur_x, g_cur_y));
    usleep(900000);
    g_lbutton = 0; post(h, w->tid, 0x202, 0, LP_AT(g_cur_x, g_cur_y));
    usleep(600000);
  }
  #undef LP_AT
}
/* ---- input from the host application (touch screen, keyboard, controller) ----
 * The application calls x_host_* from its own event thread; the events are carried out in order
 * by one worker thread, which may wait (the program has to see a press for a frame or two).
 *   pointer: the program draws its own pointer from pointer MOVEMENT and warps the system pointer
 *   back to the middle. A touch names an absolute place, so on touch-down the program's pointer is
 *   first pushed into the top-left corner (a move far larger than the screen) and then moved by X,Y. */
enum { HK_KEY, HK_CHAR, HK_DOWN, HK_MOVE, HK_UP, HK_REL, HK_BUTTON, HK_WHEEL };
typedef struct { int kind, a, b, c; } HostEv;
static HostEv g_hq[512];
static unsigned g_hq_r, g_hq_w;
static pthread_mutex_t g_hl = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_hc = PTHREAD_COND_INITIALIZER;
static volatile unsigned g_warps;                      /* SetCursorPos calls by the program */
static int g_touch_x, g_touch_y;
static void host_wait_warp(unsigned before, int ms) {  /* until the program has taken the move and warped the pointer back */
  for (int i = 0; i < ms / 5 && g_warps == before; i++) usleep(5000);
}
static void host_hold(uint32_t since, unsigned long frame) {   /* a press lasts 180 ms and two frames at least (2 s at most) */
  for (int i = 0; i < 400; i++) {
    if (host_ms() - since >= 180 && rt_frames_presented >= frame + 2) break;
    usleep(5000);
  }
}
static void host_move_by(uint64_t h, Wnd *w, int dx, int dy) {
  unsigned before = g_warps;
  g_cur_x += dx; g_cur_y += dy;
  post(h, w->tid, 0x200, (g_lbutton ? 1 : 0) | (g_rbutton ? 2 : 0), ((uint64_t)(uint16_t)g_cur_y << 16) | (uint16_t)g_cur_x);
  host_wait_warp(before, 400);
}
static void *host_worker(void *arg) {
  (void)arg;
  static uint32_t key_t[256], btn_t[3]; static unsigned long key_f[256], btn_f[3];
  unsigned last_vk = 0;
  for (;;) {
    pthread_mutex_lock(&g_hl);
    while (g_hq_r == g_hq_w) pthread_cond_wait(&g_hc, &g_hl);
    HostEv e = g_hq[g_hq_r++ % 512];
    pthread_mutex_unlock(&g_hl);
    uint64_t h = g_focus;
    Wnd *w = wnd(h);
    if (!w) continue;
    #define LP_NOW (((uint64_t)(uint16_t)g_cur_y << 16) | (uint16_t)g_cur_x)
    switch (e.kind) {
      case HK_KEY: {
        unsigned vk = (unsigned)e.a & 255;
        if (e.b) { last_vk = vk; if (g_keys[vk]) break; key_t[vk] = host_ms(); key_f[vk] = rt_frames_presented; input_key(h, w, vk, 1, 0); }
        else { if (!g_keys[vk]) break; host_hold(key_t[vk], key_f[vk]); input_key(h, w, vk, 0, 1); }
        break;
      }
      case HK_CHAR:                                    /* the character a key typed (the key itself comes as HK_KEY) */
        {                                              /* the message names the KEY that typed it: 'p' is not key 0x70 (F1) */
          unsigned ch = (unsigned)e.a, k = last_vk ? last_vk : ch >= 'a' && ch <= 'z' ? ch - 32 : ch & 255;
          post(h, w->tid, 0x102, ch, key_lparam(k, 0));
        }
        break;
      case HK_DOWN:
        host_move_by(h, w, -4 * screen_w(), -4 * screen_h());
        host_move_by(h, w, e.a, e.b);
        g_game_known = 1; g_game_x = e.a; g_game_y = e.b; g_touch_x = e.a; g_touch_y = e.b;
        usleep(30000);
        btn_t[0] = host_ms(); btn_f[0] = rt_frames_presented;
        g_lbutton = 1; post(h, w->tid, 0x201, 1, LP_NOW);
        break;
      case HK_MOVE: {
        int dx = e.a - g_touch_x, dy = e.b - g_touch_y;
        g_touch_x = e.a; g_touch_y = e.b; g_game_x += dx; g_game_y += dy;
        g_cur_x += dx; g_cur_y += dy;
        post(h, w->tid, 0x200, (g_lbutton ? 1 : 0) | (g_rbutton ? 2 : 0), LP_NOW);
        break;
      }
      case HK_UP:
        if (!g_lbutton) break;
        host_hold(btn_t[0], btn_f[0]);
        g_lbutton = 0; post(h, w->tid, 0x202, 0, LP_NOW);
        break;
      case HK_REL:
        g_cur_x += e.a; g_cur_y += e.b;
        post(h, w->tid, 0x200, (g_lbutton ? 1 : 0) | (g_rbutton ? 2 : 0), LP_NOW);
        break;
      case HK_BUTTON: {                                /* a: 0 left, 1 right; b: down */
        int r = e.a == 1;
        if (e.b) { btn_t[r] = host_ms(); btn_f[r] = rt_frames_presented; if (r) g_rbutton = 1; else g_lbutton = 1; post(h, w->tid, r ? 0x204 : 0x201, r ? 2 : 1, LP_NOW); }
        else { host_hold(btn_t[r], btn_f[r]); if (r) g_rbutton = 0; else g_lbutton = 0; post(h, w->tid, r ? 0x205 : 0x202, 0, LP_NOW); }
        break;
      }
      case HK_WHEEL: post(h, w->tid, 0x20A, (uint64_t)(uint32_t)((e.a * 120) << 16), LP_NOW); break;
    }
    #undef LP_NOW
  }
  return 0;
}
static void host_push(int kind, int a, int b) {
  static int started;
  pthread_mutex_lock(&g_hl);
  if (!started) { started = 1; pthread_t th; if (!pthread_create(&th, 0, host_worker, 0)) pthread_detach(th); }
  if (g_hq_w - g_hq_r < 512) {
    HostEv *last = g_hq_w != g_hq_r ? &g_hq[(g_hq_w - 1) % 512] : 0;
    if (kind == HK_MOVE && last && last->kind == HK_MOVE) { last->a = a; last->b = b; }                 /* waiting moves merge */
    else if (kind == HK_REL && last && last->kind == HK_REL) { last->a += a; last->b += b; }
    else { HostEv *e = &g_hq[g_hq_w++ % 512]; e->kind = kind; e->a = a; e->b = b; e->c = 0; }
  }
  pthread_cond_signal(&g_hc);
  pthread_mutex_unlock(&g_hl);
}
void x_host_key(unsigned vk, int down) { host_push(HK_KEY, (int)vk, down); }
void x_host_char(unsigned ch) { host_push(HK_CHAR, (int)ch, 0); }
void x_host_touch(int action, int x, int y) { host_push(action == 0 ? HK_DOWN : action == 1 ? HK_MOVE : HK_UP, x, y); }   /* 0 down, 1 move, 2 up */
void x_host_rel(int dx, int dy) { host_push(HK_REL, dx, dy); }
void x_host_button(int button, int down) { host_push(HK_BUTTON, button, down); }
void x_host_wheel(int notches) { host_push(HK_WHEEL, notches, 0); }
int x_host_ready(void) { return wnd(g_focus) != 0; }

static void *input_script(void *arg) {
  (void)arg;
  g_scripted = 1;                                      /* only this thread posts while the flag matters: it marks its own messages */
  { const char *pe = getenv("RECOMP_PACE"); if (pe) g_pace = atoi(pe); }
  const char *e = getenv("RECOMP_INPUT");
  if (e && *e) {
    char *s = strdup(e), *save = 0;
    for (char *tok = strtok_r(s, ";", &save); tok; tok = strtok_r(0, ";", &save)) input_do(tok);
    free(s);
  }
  const char *path = getenv("RECOMP_INPUT_FILE");
  if (!path || !*path) return 0;
  long pos = 0;
  char line[1024];
  for (;;) {                                           /* follow the file: run each complete line once */
    FILE *f = fopen(path, "r");
    if (f) {
      int ran = 0;
      fseek(f, pos, SEEK_SET);
      while (fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n')) break;                /* still being written */
        pos = ftell(f);
        input_do(line);
        ran++;
      }
      fclose(f);
      if (ran) x_log("input: all %d commands done, pointer %d,%d", ran, g_cur_x, g_cur_y);
    }
    usleep(300000);
  }
  return 0;
}
static void input_start(void) {
  static int started;
  if (__sync_lock_test_and_set(&started, 1)) return;
  if (g_cur_x < 0) { g_cur_x = screen_w() / 2; g_cur_y = screen_h() / 2; }
  g_t0 = host_ms(); g_t0v = now_ms();
  const char *e = getenv("RECOMP_INPUT"), *f = getenv("RECOMP_INPUT_FILE");
  if (!(e && *e) && !(f && *f)) return;
  pthread_t th;
  if (!pthread_create(&th, 0, input_script, 0)) pthread_detach(th);
}
API(USER32, GetCursorPos) { input_start(); u32u *p = P(A0); p[0] = (uint32_t)g_cur_x; p[1] = (uint32_t)g_cur_y; g_n_getpos++; RET(1); }
API(USER32, GetCursorInfo) { input_start(); u32u *p = P(A0); p[1] = 1; p[2] = 0x10003; p[3] = 0; p[4] = (uint32_t)g_cur_x; p[5] = (uint32_t)g_cur_y; g_n_curinfo++; RET(1); }
API(USER32, GetMessagePos) { g_n_msgpos++; RET(g_msgpos); }
API(USER32, GetMessageTime) { g_n_msgpos++; RET(g_msgtime); }
API(USER32, SetCapture) { uint64_t old = g_capture; g_capture = A0; g_n_capture++; RET(old); }
API(USER32, ReleaseCapture) { g_capture = 0; RET(1); }
API(USER32, GetCapture) { RET(g_capture); }
API(USER32, GetKeyboardState) { unsigned char *k = P(A0); g_n_kbstate++; for (int i = 0; i < 256; i++) k[i] = g_keys[i] ? 0x80 : 0; if (g_lbutton) k[1] = 0x80; if (g_rbutton) k[2] = 0x80; RET(1); }
API(USER32, SetCursorPos) {                            /* programs warp the pointer: to a control, or back to the centre while steering */
  input_start();
  static int shown;
  if ((int32_t)A0 != g_cur_x || (int32_t)A1 != g_cur_y) if (shown++ < 60) x_log("SetCursorPos %d,%d (pointer was at %d,%d)", (int32_t)A0, (int32_t)A1, g_cur_x, g_cur_y);
  g_n_setpos++; g_warps++; g_set_x = (int32_t)A0; g_set_y = (int32_t)A1;
  int moved = (int32_t)A0 != g_cur_x || (int32_t)A1 != g_cur_y;
  g_cur_x = (int32_t)A0; g_cur_y = (int32_t)A1;
  Wnd *w = wnd(g_focus);
  if (moved && w)                                      /* as on Windows: a warp is followed by a pointer-move message at the new place */
    post(g_focus, w->tid, 0x200, (g_lbutton ? 1 : 0) | (g_rbutton ? 2 : 0), ((uint64_t)(uint16_t)g_cur_y << 16) | (uint16_t)g_cur_x);
  RET(1);
}   /* programs warp the pointer (to a control, or back to the centre while steering) */
API(USER32, GetKeyState) { uint32_t k = (uint32_t)A0 & 255; g_n_keystate++; RET(k == 1 ? (g_lbutton ? 0x8000 : 0) : k == 2 ? (g_rbutton ? 0x8000 : 0) : g_keys[k] ? 0x8000 : 0); }
API(USER32, GetAsyncKeyState) { uint32_t k = (uint32_t)A0 & 255; g_n_keystate++; RET(k == 1 ? (g_lbutton ? 0x8000 : 0) : k == 2 ? (g_rbutton ? 0x8000 : 0) : g_keys[k] ? 0x8000 : 0); }

/* with g_ql held */
static int take(uint64_t out, uint64_t filter, uint32_t lo, uint32_t hi, int remove) {
  uint32_t me = my_tid();
  QMsg *prev = 0;
  for (QMsg *m = g_qh; m; prev = m, m = m->next) {
    if (m->tid != me) continue;
    if (filter && filter != (uint64_t)-1 && m->hwnd != filter) continue;
    if ((lo || hi) && (m->msg < lo || m->msg > hi)) continue;
    unsigned char *o = P(out);
    memset(o, 0, 48);
    *(u64u *)o = m->hwnd; *(u32u *)(o + 8) = m->msg; *(u64u *)(o + 16) = m->wp; *(u64u *)(o + 24) = m->lp;
    *(u32u *)(o + 32) = m->time;
    *(u32u *)(o + 36) = (uint32_t)m->px; *(u32u *)(o + 40) = (uint32_t)m->py;
    if (remove) {
      g_msgpos = ((uint32_t)(uint16_t)m->py << 16) | (uint16_t)m->px; g_msgtime = m->time;
      if (m->scripted) { uint32_t waited = host_ms() - m->posted; g_in_taken++; if (waited > g_in_wait_max) g_in_wait_max = waited; }
    }
    if (remove) {
      if (prev) prev->next = m->next; else g_qh = m->next;
      if (g_qt == m) g_qt = prev;
      free(m);
    }
    return 1;
  }
  return 0;
}
static uint64_t peek(CPU *c) {
  pthread_mutex_lock(&g_ql);
  int r = take(A0, A1, (uint32_t)A2, (uint32_t)A3, (int)(AN(4) & 1));
  pthread_mutex_unlock(&g_ql);
  if (!r) {                                                /* the queue is empty: one turn of the program's main loop */
    static unsigned long lead_base, pump_base; static int was;
    g_pumps++; g_pump_tid = my_tid();
    if (g_pace > 0 && rt_present_tid && rt_present_tid != g_pump_tid) {
      /* The main loop hands frames to another thread. When drawing is slow (software OpenGL) the loop can
       * run ahead of what is on the screen; hold it until the presented frames catch up. */
      if (!was) { was = 1; lead_base = rt_frames_presented; pump_base = g_pumps; }
      for (int i = 0; i < 100 && (long)(g_pumps - pump_base) - (long)(rt_frames_presented - lead_base) > g_pace; i++) usleep(5000);
      if ((long)(g_pumps - pump_base) - (long)(rt_frames_presented - lead_base) > g_pace) { lead_base = rt_frames_presented; pump_base = g_pumps; }   /* no frames (loading): start over */
    } else was = 0;
  }
  return (uint64_t)r;
}
static uint64_t get(CPU *c) {
  pthread_mutex_lock(&g_ql);
  while (!take(A0, A1, (uint32_t)A2, (uint32_t)A3, 1)) {
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += 20000000; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&g_qc, &g_ql, &ts);
  }
  pthread_mutex_unlock(&g_ql);
  return *(u32u *)((char *)P(A0) + 8) != 0x12;              /* WM_QUIT ends the loop */
}
API(USER32, PeekMessageW) { input_start(); RET(peek(c)); }
API(USER32, PeekMessageA) { RET(peek(c)); }
API(USER32, GetMessageW) { RET(get(c)); }
API(USER32, GetMessageA) { RET(get(c)); }
API(USER32, TranslateMessage) { RET(0); }
static uint64_t dispatch(CPU *c) { unsigned char *m = P(A0); return send(*(u64u *)m, *(u32u *)(m + 8), *(u64u *)(m + 16), *(u64u *)(m + 24)); }
API(USER32, DispatchMessageW) { RET(dispatch(c)); }
API(USER32, DispatchMessageA) { RET(dispatch(c)); }
static uint64_t post_to_window(CPU *c) { Wnd *w = wnd(A0); post(A0, w ? w->tid : my_tid(), (uint32_t)A1, A2, A3); return 1; }
API(USER32, PostMessageW) { RET(post_to_window(c)); }
API(USER32, PostMessageA) { RET(post_to_window(c)); }
API(USER32, PostThreadMessageW) { post(0, (uint32_t)A0, (uint32_t)A1, A2, A3); RET(1); }
API(USER32, PostThreadMessageA) { post(0, (uint32_t)A0, (uint32_t)A1, A2, A3); RET(1); }
API(USER32, PostQuitMessage) { post(0, my_tid(), 0x12, A0, 0); RET(0); }
API(USER32, SendMessageW) { RET(send(A0, (uint32_t)A1, A2, A3)); }
API(USER32, SendMessageA) { RET(send(A0, (uint32_t)A1, A2, A3)); }
API(USER32, SendMessageTimeoutW) { uint64_t r = send(A0, (uint32_t)A1, A2, A3); if (AN(6)) *(u64u *)P(AN(6)) = r; RET(1); }
API(USER32, SendNotifyMessageW) { send(A0, (uint32_t)A1, A2, A3); RET(1); }
API(USER32, CallWindowProcW) { RET(A0 > 0x10000 ? call_proc(A0, A1, (uint32_t)A2, A3, AN(4)) : 0); }
API(USER32, CallWindowProcA) { RET(A0 > 0x10000 ? call_proc(A0, A1, (uint32_t)A2, A3, AN(4)) : 0); }
static uint64_t def_proc(CPU *c) {
  switch ((uint32_t)A1) {
    case 0x81: return 1;                                     /* WM_NCCREATE */
    case 0x84: return 1;                                     /* WM_NCHITTEST: client area */
    case 0x14: return 1;                                     /* WM_ERASEBKGND */
    case 0x10: { Wnd *w = wnd(A0); if (w) { send(A0, 0x02, 0, 0); send(A0, 0x82, 0, 0); w->used = 0; } return 0; }   /* WM_CLOSE */
  }
  return 0;
}
API(USER32, DefWindowProcW) { RET(def_proc(c)); }
API(USER32, DefWindowProcA) { RET(def_proc(c)); }
API(USER32, GetQueueStatus) { RET(0); }
API(USER32, WaitMessage) { usleep(5000); RET(1); }
API(USER32, InSendMessage) { RET(0); }

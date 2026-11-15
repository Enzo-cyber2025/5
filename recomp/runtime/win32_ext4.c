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
typedef struct QMsg { struct QMsg *next; uint64_t hwnd; uint32_t msg, tid; uint64_t wp, lp; } QMsg;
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
  w->x = x == (int32_t)0x80000000 ? 0 : x; w->y = y == (int32_t)0x80000000 ? 0 : y;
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
  if (move) { w->x = x; w->y = y; }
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
  m->hwnd = hwnd; m->tid = tid; m->msg = msg; m->wp = wp; m->lp = lp;
  pthread_mutex_lock(&g_ql);
  if (g_qt) g_qt->next = m; else g_qh = m;
  g_qt = m;
  pthread_cond_broadcast(&g_qc);
  pthread_mutex_unlock(&g_ql);
}
/* ---- pointer and scripted input ----
 * RECOMP_INPUT="seconds:x:y:click;seconds:x:y:move;seconds:key:code;..." replays input for
 * unattended runs: times count from the first time the program asks for messages. */
static int g_cur_x = -1, g_cur_y, g_lbutton;
static unsigned char g_keys[256];
static void *input_script(void *arg) {
  char *s = strdup((const char *)arg), *save = 0;
  struct timespec t0;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  for (char *tok = strtok_r(s, ";", &save); tok; tok = strtok_r(0, ";", &save)) {
    double at = 0; int x = 0, y = 0; char what[16] = "";
    int key = 0;
    if (sscanf(tok, "%lf:key:%i", &at, &key) != 2) { key = 0; if (sscanf(tok, "%lf:%d:%d:%15s", &at, &x, &y, what) < 3) continue; }
    for (;;) {
      struct timespec now;
      clock_gettime(CLOCK_MONOTONIC, &now);
      double el = (double)(now.tv_sec - t0.tv_sec) + (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
      if (el >= at) break;
      usleep(50000);
    }
    uint64_t h = g_focus;
    Wnd *w = wnd(h);
    if (!w) { x_log("scripted input at %.0f s: no window has the focus", at); continue; }
    if (key) {
      x_log("scripted input at %.0f s: key %#x", at, key);
      g_keys[key & 255] = 1;
      post(h, w->tid, 0x100, (uint64_t)key, 1);
      usleep(150000);
      g_keys[key & 255] = 0;
      post(h, w->tid, 0x101, (uint64_t)key, 0xC0000001u);
      continue;
    }
    uint64_t lp = ((uint64_t)(uint16_t)y << 16) | (uint16_t)x;
    x_log("scripted input at %.0f s: pointer %d,%d %s", at, x, y, what);
    for (int i = 1; i <= 8; i++) {                     /* approach in steps, as a hand would */
      int px = g_cur_x + (x - g_cur_x) * i / 8, py = g_cur_y + (y - g_cur_y) * i / 8;
      post(h, w->tid, 0x200, 0, ((uint64_t)(uint16_t)py << 16) | (uint16_t)px);
      usleep(60000);
    }
    g_cur_x = x; g_cur_y = y;
    post(h, w->tid, 0x200, 0, lp);
    if (!strcmp(what, "click")) {
      usleep(700000);
      g_lbutton = 1; post(h, w->tid, 0x201, 1, lp);
      usleep(400000);
      g_lbutton = 0; post(h, w->tid, 0x202, 0, lp);
    }
  }
  free(s);
  return 0;
}
static void input_start(void) {
  static int started;
  if (__sync_lock_test_and_set(&started, 1)) return;
  if (g_cur_x < 0) { g_cur_x = screen_w() / 2; g_cur_y = screen_h() / 2; }
  const char *e = getenv("RECOMP_INPUT");
  if (!e || !*e) return;
  pthread_t th;
  if (!pthread_create(&th, 0, input_script, (void *)e)) pthread_detach(th);
}
API(USER32, GetCursorPos) { input_start(); u32u *p = P(A0); p[0] = (uint32_t)g_cur_x; p[1] = (uint32_t)g_cur_y; RET(1); }
API(USER32, SetCursorPos) { RET(1); }                  /* the pointer stays where the input put it */
API(USER32, GetKeyState) { uint32_t k = (uint32_t)A0 & 255; RET(k == 1 ? (g_lbutton ? 0x8000 : 0) : g_keys[k] ? 0x8000 : 0); }
API(USER32, GetAsyncKeyState) { uint32_t k = (uint32_t)A0 & 255; RET(k == 1 ? (g_lbutton ? 0x8000 : 0) : g_keys[k] ? 0x8000 : 0); }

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
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    *(u32u *)(o + 32) = (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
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

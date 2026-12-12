/* Shared helpers of the larger Win32 layer (win32_ext*.c), used by recompiled real programs. */
#ifndef RECOMP_WIN32_EXT_H
#define RECOMP_WIN32_EXT_H
#define _GNU_SOURCE
#include <stddef.h>
#include <stdint.h>
#include "rt_host.h"
#include "win32.h"

/* API(DLL, Name) { ... RET(value); } defines a Windows function. It overrides the weak shim of
 * the small layer and is entered in a name table, so GetProcAddress finds it even when the
 * program does not import it. */
void x_register(const char *dll, const char *name, rt_fn fn);
int x_glmap_values(const char *function, uint32_t *out, int cap);   /* RECOMP_GL_MAP: the different first arguments the program gave to this OpenGL function */
void x_glmap_dump(void);                   /* RECOMP_GL_MAP: logs how often each place of the program called OpenGL so far */
#define API(dll, name) \
  void imp_##dll##_##name(CPU *c); \
  static void __attribute__((constructor)) reg_##dll##_##name(void) { x_register(#dll, #name, imp_##dll##_##name); } \
  void imp_##dll##_##name(CPU *c)
#define RET(v) do { c->r[RAX] = (uint64_t)(v); c->r[RSP] += 8; return; } while (0)
#define A0 c->r[RCX]
#define A1 c->r[RDX]
#define A2 c->r[R8]
#define A3 c->r[R9]
#define AN(n) LD64(c->r[RSP] + 0x28 + 8 * ((n) - 4))
#define A4 AN(4)
#define A5 AN(5)
#define A6 AN(6)
#define A7 AN(7)
#define A8 AN(8)
#define A9 AN(9)
#define A10 AN(10)
#define A11 AN(11)
#define P(x) ((void *)(uintptr_t)(x))

typedef uint16_t __attribute__((aligned(1))) wch;      /* guest UTF-16 unit, possibly unaligned */
typedef uint32_t __attribute__((aligned(1))) u32u;
typedef uint64_t __attribute__((aligned(1))) u64u;
typedef uint16_t __attribute__((aligned(1))) u16u;

#define INVALID_HANDLE ((uint64_t)-1)
#define HWND_MAIN 0x57494E31ull

void x_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint64_t rt_guest_ns(void);                          /* the clock the program sees (win32.c) */
void rt_guest_clock_rate(double rate, double min_fps);
double rt_guest_clock_frame(void);
void x_vlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* RECOMP_LOG=2: detail, first lines only */
void x_seterr(uint32_t e);
size_t x_wlen(const wch *w);
/* UTF-16 -> UTF-8. wn < 0: NUL terminated. Always terminates out. Returns bytes written (without NUL). */
size_t x_w2u(const wch *w, long wn, char *out, size_t n);
/* UTF-8 -> UTF-16. Returns units needed/written without NUL; terminates when there is room. */
size_t x_u2w(const char *s, wch *out, size_t n);
const char *x_wtmp(uint64_t wptr);                      /* short-lived UTF-8 copy for logging */
/* Windows path (UTF-8, any form) -> absolute Windows path and host path */
void x_winpath(const char *in, char *out, size_t n);
void x_hostpath(const char *win_abs, char *out, size_t n);
void x_hostpath_any(const char *in, char *out, size_t n);
const char *x_cwd(void);
void x_set_cwd(const char *win_abs);
uint64_t x_unix_to_filetime(int64_t sec, long nsec);
void *x_alloc(uint64_t size, int zero);
void x_free(void *p);
uint64_t x_size(void *p);
void *x_realloc(void *p, uint64_t size, int zero, int in_place);
uint64_t x_fake_module(const char *name_utf8);          /* 0 when the DLL is not provided */
uint64_t x_proc_address(const char *name);              /* guest-callable address of a provided function, or 0 */
/* Files kept inside another file (the game's data inside the Android package), win32_ext8.c.
 * A file can be there in several pieces (no entry of the package may reach 4 GiB): `len` bytes of the file,
 * starting at its position `at`, are found at `off` of the package.
 * x_embed_add: the file at `standin` (an empty file of the right length) stands for these pieces of `box`.
 * x_embed_find: is the file with this device and inode numbers such a stand-in?
 * x_embed_pread: up to `n` bytes at position `at` of such a file, through `fd` (the package, open); bytes read, -1 on error.
 * x_embed_map: `n` bytes at position `at` as read-only memory (mapped where the package allows it, copied otherwise); MAP_FAILED on error.
 * x_embed_mount: every entry of the ZIP file `box` whose name starts with `prefix` and that is stored without
 *   compression gets a stand-in under `dir` (entries <name>.piece000, .piece001, ... make one file <name>);
 *   returns how many files (negative: the ZIP could not be used), `total` their bytes. */
typedef struct { uint64_t at, off, len; } XExtent;
typedef struct XEmbed { uint64_t dev, ino, size; char *box; int n; XExtent *ext; char *name; } XEmbed;
int x_embed_add(const char *standin, const char *box, const XExtent *ext, int n);
const XEmbed *x_embed_find(uint64_t dev, uint64_t ino);
int64_t x_embed_pread(const XEmbed *e, int fd, void *buf, uint64_t n, uint64_t at);
void *x_embed_map(const XEmbed *e, int fd, uint64_t at, uint64_t n);
void x_embed_sha256(const XEmbed *e, char out[65], uint64_t *read_bytes);
int x_embed_mount(const char *box, const char *prefix, const char *dir, uint64_t *total, char *msg, size_t msgn);
uint64_t x_new_event(int manual, int initial);
void x_set_event(uint64_t h, int v);
#endif

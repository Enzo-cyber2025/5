/* Reference runner (x86-64 Linux hosts only): maps a Windows x86-64 PE and executes its
 * ORIGINAL machine code directly on the CPU. Imports are bound to the same Win32 layer the
 * recompiled programs use, through real ms_abi functions. Its console output is the ground
 * truth that the recompiled program must reproduce byte for byte (Wine is the second,
 * independent reference in CI).
 *
 *   native_runner program.exe
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "rt_host.h"
#include "win32.h"

#ifndef __x86_64__
#error "the native reference runner executes x86-64 machine code and needs an x86-64 host"
#endif

/* symbols the generic runtime expects from generated code; unused here */
const RtFunc rt_funcs[1] = {{0, 0}};
const unsigned rt_nfuncs = 0;
const RtImport rt_imports[1] = {{0, 0, 0, 0}};
const unsigned rt_nimports = 0;
const uint64_t rt_entry = 0, rt_image_base = 0, rt_image_size = 0;
const uint64_t rt_tls_callbacks[1] = {0};

#define MS __attribute__((ms_abi))
#define W32_NAT(dll, name, n) static MS uint64_t nat_##name(W32_PARAMS_##n) { return w32_##name(W32_ARGS_##n); }
W32_LIST(W32_NAT)
static const struct { const char *dll, *name; void *fn; } g_nat[] = {
#define W32_ROW(dll, name, n) {#dll, #name, (void *)nat_##name},
    W32_LIST(W32_ROW)};

static MS uint64_t nat_missing(void) {
  fprintf(stderr, "[native] call to an import the Win32 layer does not implement\n");
  _exit(71);
}
static uint64_t bind(unsigned idx, const char *dll, const char *name) {
  (void)idx;
  for (size_t i = 0; i < sizeof g_nat / sizeof g_nat[0]; i++) {
    const char *a = g_nat[i].dll, *b = dll;      /* "VULKAN_1" matches "vulkan-1.dll" */
    for (; *a && *b; a++, b++) {
      int ca = *a == '_' ? '-' : *a, cb = *b == '_' ? '-' : *b;
      if (ca >= 'a' && ca <= 'z') ca -= 32;
      if (cb >= 'a' && cb <= 'z') cb -= 32;
      if (ca != cb) break;
    }
    if (!*a && (!*b || !strcasecmp(b, ".dll")) && !strcmp(g_nat[i].name, name)) return (uint64_t)g_nat[i].fn;
  }
  fprintf(stderr, "[native] unbound import %s!%s\n", dll, name);
  return (uint64_t)nat_missing;
}

static uint64_t g_base;
static jmp_buf g_exit;
static pthread_t g_main;
static uint32_t g_code;

static void set_gs(void *teb) { syscall(SYS_arch_prctl, 0x1001 /* ARCH_SET_GS */, teb); }
static __thread void *t_teb;

uint64_t w32_host_call(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
  return ((MS uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t))fn)(a0, a1, a2, a3);
}
void w32_host_exit(uint32_t code) {
  g_code = code;
  if (pthread_equal(pthread_self(), g_main)) longjmp(g_exit, 1);
  fflush(stdout);
  _exit((int)(code & 0xFF));
}
void w32_host_output(const void *data, size_t n) { fwrite(data, 1, n, stdout); }
void w32_host_thread_begin(void) {
  char probe;
  t_teb = rt_teb_new((uint64_t)&probe + 0x1000, (uint64_t)&probe - (8u << 20));
  set_gs(t_teb);
}
void w32_host_thread_end(void) { free(t_teb); t_teb = 0; }
const char *w32_host_cmdline(void) { return "program.exe"; }
uint64_t w32_host_image_base(void) { return g_base; }
void *w32_host_window(void) { return 0; }
const char *w32_host_file_dir(void) { const char *d = getenv("RECOMP_FILE_DIR"); return d ? d : "."; }

typedef struct { uint64_t entry; } Start;
static void *main_thread(void *arg) {
  Start *s = arg;
  g_main = pthread_self();
  w32_host_thread_begin();
  if (setjmp(g_exit) == 0) g_code = (uint32_t)w32_host_call(s->entry, 0, 0, 0, 0);
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s program.exe\n", argv[0]); return 64; }
  FILE *f = fopen(argv[1], "rb");
  if (!f) { perror(argv[1]); return 66; }
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  unsigned char *pe = malloc((size_t)n);
  if (fread(pe, 1, (size_t)n, f) != (size_t)n) return 66;
  fclose(f);
  if (rt_map_image(pe, (size_t)n, 1, bind)) return 65;
  uint32_t nt;
  memcpy(&nt, pe + 0x3C, 4);
  uint32_t entry_rva;
  memcpy(&entry_rva, pe + nt + 24 + 16, 4);
  memcpy(&g_base, pe + nt + 24 + 24, 8);
  Start s = {g_base + entry_rva};
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 64u << 20);
  pthread_t th;
  pthread_create(&th, &at, main_thread, &s);
  pthread_join(th, 0);
  fflush(stdout);
  return (int)(g_code & 0xFF);
}

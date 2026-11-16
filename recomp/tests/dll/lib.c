/* A small Windows library (DLL) for the recompiler test: exports, a start routine, data that holds
 * absolute addresses (so moving the image must fix them), its own kernel32 imports, and calls in
 * both directions across the program/library border. */
#include <stdint.h>
#define EXPORT __declspec(dllexport)
#define IMPORT __declspec(dllimport)
IMPORT void *GetProcessHeap(void);
IMPORT void *HeapAlloc(void *heap, uint32_t flags, uint64_t n);
IMPORT int HeapFree(void *heap, uint32_t flags, void *p);

unsigned int _tls_index;          /* the linker asks for this name when it builds a library without the C runtime */
static const char *const names[] = {"zero", "one", "two", "three"};
static int counter;
typedef int (*cb_t)(int);
static int twice(int v) { return 2 * v; }
static int thrice(int v) { return 3 * v; }
static const cb_t table[] = {twice, thrice};

EXPORT const char *lib_name(int i) { return names[i & 3]; }
EXPORT int lib_add(int a, int b) { counter++; return a + b; }
EXPORT int lib_count(void) { return counter; }
EXPORT int lib_apply(cb_t f, int v) { return f(v) + 1; }
EXPORT cb_t lib_fn(int i) { return table[i & 1]; }
EXPORT uint64_t lib_sum(int n) {
  uint32_t *p = HeapAlloc(GetProcessHeap(), 0, (uint64_t)n * 4);
  uint64_t s = 0;
  for (int i = 0; i < n; i++) p[i] = (uint32_t)i * 2654435761u;
  for (int i = 0; i < n; i++) s += p[i];
  HeapFree(GetProcessHeap(), 0, p);
  return s;
}
int DllMain(void *h, uint32_t reason, void *reserved) {
  (void)h; (void)reserved;
  if (reason == 1) counter = 100;
  return 1;
}

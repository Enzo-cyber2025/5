/* Tiny freestanding support library for the recompiler test programs.
 * The programs are ordinary Windows x86-64 console executables that import only kernel32. */
#ifndef MINI_H
#define MINI_H
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifndef IMPORT
#define IMPORT __declspec(dllimport)
#endif
IMPORT void *GetStdHandle(uint32_t n);
IMPORT int WriteFile(void *h, const void *buf, uint32_t n, uint32_t *written, void *ovl);
IMPORT void ExitProcess(uint32_t code);
IMPORT void *GetProcessHeap(void);
IMPORT void *HeapAlloc(void *heap, uint32_t flags, size_t n);
IMPORT int HeapFree(void *heap, uint32_t flags, void *p);
IMPORT void *VirtualAlloc(void *addr, size_t n, uint32_t type, uint32_t prot);
IMPORT int VirtualFree(void *addr, size_t n, uint32_t type);
IMPORT void *CreateThread(void *sa, size_t stack, uint32_t (*fn)(void *), void *arg, uint32_t flags, uint32_t *tid);
IMPORT uint32_t WaitForSingleObject(void *h, uint32_t ms);
IMPORT int CloseHandle(void *h);
IMPORT void InitializeCriticalSection(void *cs);
IMPORT void EnterCriticalSection(void *cs);
IMPORT void LeaveCriticalSection(void *cs);
IMPORT void DeleteCriticalSection(void *cs);
IMPORT uint32_t TlsAlloc(void);
IMPORT void *TlsGetValue(uint32_t i);
IMPORT int TlsSetValue(uint32_t i, void *v);

void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);

void out_flush(void);
void out_char(char c);
void out_str(const char *s);
void out_u64(uint64_t v);
void out_i64(int64_t v);
void out_hex(uint64_t v, int digits);
/* %d %u %x %s %c with l/ll, %08x style zero padding; no floating point */
void pf(const char *fmt, ...);
void out_f64(double v);          /* prints the IEEE-754 bits and a 6-digit decimal rendering */
void out_f32(float v);

uint64_t rng_next(uint64_t *s);
#define NOINLINE __attribute__((noinline))

int test_main(void);
#endif

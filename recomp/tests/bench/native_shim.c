/* The few Windows functions the benchmark uses, for building the same source directly for this machine
 * (the reference its recompiled form is timed against). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
void entry(void);
void *GetStdHandle(uint32_t n) { (void)n; return (void *)1; }
int WriteFile(void *h, const void *buf, uint32_t n, uint32_t *written, void *ovl) { (void)h; (void)ovl; ssize_t w = write(1, buf, n); if (written) *written = (uint32_t)w; return 1; }
void ExitProcess(uint32_t code) { exit((int)code); }
void *GetProcessHeap(void) { return (void *)1; }
void *HeapAlloc(void *heap, uint32_t flags, size_t n) { (void)heap; return flags & 8 ? calloc(1, n) : malloc(n); }
int HeapFree(void *heap, uint32_t flags, void *p) { (void)heap; (void)flags; free(p); return 1; }
int QueryPerformanceCounter(int64_t *v) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); *v = (int64_t)ts.tv_sec * 10000000 + ts.tv_nsec / 100; return 1; }
int QueryPerformanceFrequency(int64_t *v) { *v = 10000000; return 1; }
int main(void) { entry(); return 0; }

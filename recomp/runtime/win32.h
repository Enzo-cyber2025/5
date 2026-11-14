/* A small Win32 layer, written once and used by both sides of every comparison:
 *   - the recompiled program (wrappers read arguments from the guest CPU state), and
 *   - the native reference runner on x86-64 (wrappers are real ms_abi functions that the
 *     ORIGINAL machine code calls directly).
 * X(dll, name, number_of_arguments) */
#ifndef RECOMP_WIN32_H
#define RECOMP_WIN32_H
#include <stddef.h>
#include <stdint.h>

#define W32_LIST(X) \
  X(KERNEL32, GetStdHandle, 1) \
  X(KERNEL32, WriteFile, 5) \
  X(KERNEL32, ExitProcess, 1) \
  X(KERNEL32, GetProcessHeap, 0) \
  X(KERNEL32, HeapAlloc, 3) \
  X(KERNEL32, HeapFree, 3) \
  X(KERNEL32, HeapReAlloc, 4) \
  X(KERNEL32, VirtualAlloc, 4) \
  X(KERNEL32, VirtualFree, 3) \
  X(KERNEL32, GetLastError, 0) \
  X(KERNEL32, SetLastError, 1) \
  X(KERNEL32, GetTickCount, 0) \
  X(KERNEL32, Sleep, 1) \
  X(KERNEL32, GetCurrentThreadId, 0) \
  X(KERNEL32, GetCurrentProcessId, 0) \
  X(KERNEL32, GetCommandLineA, 0) \
  X(KERNEL32, GetModuleHandleA, 1) \
  X(KERNEL32, CreateThread, 6) \
  X(KERNEL32, WaitForSingleObject, 2) \
  X(KERNEL32, CloseHandle, 1) \
  X(KERNEL32, InitializeCriticalSection, 1) \
  X(KERNEL32, EnterCriticalSection, 1) \
  X(KERNEL32, LeaveCriticalSection, 1) \
  X(KERNEL32, DeleteCriticalSection, 1) \
  X(KERNEL32, TlsAlloc, 0) \
  X(KERNEL32, TlsGetValue, 1) \
  X(KERNEL32, TlsSetValue, 2) \
  X(KERNEL32, TlsFree, 1) \
  X(KERNEL32, QueryPerformanceCounter, 1) \
  X(KERNEL32, QueryPerformanceFrequency, 1) \
  X(KERNEL32, IsDebuggerPresent, 0) \
  X(KERNEL32, IsProcessorFeaturePresent, 1) \
  X(KERNEL32, GetSystemTimeAsFileTime, 1)

#define W32_PARAMS_0 void
#define W32_PARAMS_1 uint64_t a0
#define W32_PARAMS_2 uint64_t a0, uint64_t a1
#define W32_PARAMS_3 uint64_t a0, uint64_t a1, uint64_t a2
#define W32_PARAMS_4 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3
#define W32_PARAMS_5 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4
#define W32_PARAMS_6 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5
#define W32_ARGS_0
#define W32_ARGS_1 a0
#define W32_ARGS_2 a0, a1
#define W32_ARGS_3 a0, a1, a2
#define W32_ARGS_4 a0, a1, a2, a3
#define W32_ARGS_5 a0, a1, a2, a3, a4
#define W32_ARGS_6 a0, a1, a2, a3, a4, a5

#define W32_DECL(dll, name, n) uint64_t w32_##name(W32_PARAMS_##n);
W32_LIST(W32_DECL)

/* services each harness provides */
uint64_t w32_host_call(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
void w32_host_exit(uint32_t code) __attribute__((noreturn));
void w32_host_output(const void *data, size_t n);
void w32_host_thread_begin(void);
void w32_host_thread_end(void);
const char *w32_host_cmdline(void);
uint64_t w32_host_image_base(void);
#endif

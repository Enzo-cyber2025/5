/* Binds the shared Win32 layer to recompiled code: arguments come from the guest CPU state. */
#include "rt_host.h"
#include "win32.h"

#define A0 c->r[RCX]
#define A1 c->r[RDX]
#define A2 c->r[R8]
#define A3 c->r[R9]
#define A4 LD64(c->r[RSP] + 0x28)
#define A5 LD64(c->r[RSP] + 0x30)
#define A6 LD64(c->r[RSP] + 0x38)
#define A7 LD64(c->r[RSP] + 0x40)
#define A8 LD64(c->r[RSP] + 0x48)
#define A9 LD64(c->r[RSP] + 0x50)
#define A10 LD64(c->r[RSP] + 0x58)
#define A11 LD64(c->r[RSP] + 0x60)
#define W32_CALL_0(name) w32_##name()
#define W32_CALL_1(name) w32_##name(A0)
#define W32_CALL_2(name) w32_##name(A0, A1)
#define W32_CALL_3(name) w32_##name(A0, A1, A2)
#define W32_CALL_4(name) w32_##name(A0, A1, A2, A3)
#define W32_CALL_5(name) w32_##name(A0, A1, A2, A3, A4)
#define W32_CALL_6(name) w32_##name(A0, A1, A2, A3, A4, A5)
#define W32_CALL_7(name) w32_##name(A0, A1, A2, A3, A4, A5, A6)
#define W32_CALL_8(name) w32_##name(A0, A1, A2, A3, A4, A5, A6, A7)
#define W32_CALL_9(name) w32_##name(A0, A1, A2, A3, A4, A5, A6, A7, A8)
#define W32_CALL_10(name) w32_##name(A0, A1, A2, A3, A4, A5, A6, A7, A8, A9)
#define W32_CALL_11(name) w32_##name(A0, A1, A2, A3, A4, A5, A6, A7, A8, A9, A10)
#define W32_CALL_12(name) w32_##name(A0, A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11)
/* on entry [rsp] is the return address pushed by the guest call; a shim "returns" by popping it */
#define W32_IMP(dll, name, n) \
  __attribute__((weak)) void imp_##dll##_##name(CPU *c) { uint64_t r = W32_CALL_##n(name); c->r[RAX] = r; c->r[RSP] += 8; }
W32_LIST(W32_IMP)
/* the larger layer (win32_ext.c, optional) keeps a name table for GetProcAddress */
void x_register(const char *dll, const char *name, rt_fn fn) __attribute__((weak));
#define W32_REG(dll, name, n) x_register(#dll, #name, imp_##dll##_##name);
static void __attribute__((constructor)) w32_register_all(void) { if (x_register) { W32_LIST(W32_REG) } }

uint64_t w32_host_call(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) { return rt_guest_call(fn, a0, a1, a2, a3); }
void w32_host_exit(uint32_t code) { rt_exit_process(code); }
void w32_host_output(const void *data, size_t n) { rt_output(data, n); }
void rt_diag_thread(void) __attribute__((weak));   /* rt_diag.c, optional */
void w32_host_thread_begin(void) { rt_thread_cpu(); if (rt_diag_thread) rt_diag_thread(); }
void w32_host_thread_end(void) { rt_thread_release(); }
const char *w32_host_cmdline(void) { return rt_cmdline(); }
uint64_t w32_host_image_base(void) { return rt_image_base; }
void *w32_host_window(void) { return rt_host_window; }
const char *w32_host_file_dir(void) { return rt_host_file_dir; }

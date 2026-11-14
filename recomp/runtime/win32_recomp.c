/* Binds the shared Win32 layer to recompiled code: arguments come from the guest CPU state. */
#include "rt_host.h"
#include "win32.h"

#define A0 c->r[RCX]
#define A1 c->r[RDX]
#define A2 c->r[R8]
#define A3 c->r[R9]
#define A4 LD64(c->r[RSP] + 0x28)
#define A5 LD64(c->r[RSP] + 0x30)
#define W32_CALL_0(name) w32_##name()
#define W32_CALL_1(name) w32_##name(A0)
#define W32_CALL_2(name) w32_##name(A0, A1)
#define W32_CALL_3(name) w32_##name(A0, A1, A2)
#define W32_CALL_4(name) w32_##name(A0, A1, A2, A3)
#define W32_CALL_5(name) w32_##name(A0, A1, A2, A3, A4)
#define W32_CALL_6(name) w32_##name(A0, A1, A2, A3, A4, A5)
/* on entry [rsp] is the return address pushed by the guest call; a shim "returns" by popping it */
#define W32_IMP(dll, name, n) \
  void imp_##dll##_##name(CPU *c) { uint64_t r = W32_CALL_##n(name); c->r[RAX] = r; c->r[RSP] += 8; }
W32_LIST(W32_IMP)

uint64_t w32_host_call(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) { return rt_guest_call(fn, a0, a1, a2, a3); }
void w32_host_exit(uint32_t code) { rt_exit_process(code); }
void w32_host_output(const void *data, size_t n) { rt_output(data, n); }
void w32_host_thread_begin(void) { rt_thread_cpu(); }
void w32_host_thread_end(void) { rt_thread_release(); }
const char *w32_host_cmdline(void) { return rt_cmdline(); }
uint64_t w32_host_image_base(void) { return rt_image_base; }

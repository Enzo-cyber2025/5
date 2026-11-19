/* Runtime for statically recompiled Windows x86-64 code.
 *
 * The recompiler (recomp/lifter/lift.py) turns every x86-64 function of a PE image into a
 * portable C function `void f_<addr>(CPU *c)`. Guest memory is host memory: the PE image is
 * mapped at its preferred base, so guest pointers are host pointers. Guest registers live in
 * CPU; arithmetic flags are locals of each generated function (dead across calls by ABI).
 *
 * Everything here is written so that the result is bit-identical on x86-64 and ARM64 hosts:
 * integer semantics are explicit, and SSE float semantics (NaN propagation, the x86 default
 * NaN, out-of-range conversions, min/max) are reproduced by hand rather than left to the host.
 * Build generated code with -ffp-contract=off -fno-strict-aliasing -fwrapv.
 */
#ifndef RECOMP_RT_H
#define RECOMP_RT_H
#include <stdint.h>
#include <string.h>
#include <math.h>

typedef union XMM {
  uint8_t b[16]; int8_t sb[16];
  uint16_t w[8]; int16_t sw[8];
  uint32_t d[4]; int32_t sd[4];
  uint64_t q[2]; int64_t sq[2];
  float f[4]; double pd[2];
} XMM;

enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };

typedef struct CPU {
  uint64_t r[16];
  XMM x[16];
  uint64_t fs_base, gs_base;
  uint32_t mxcsr;
  uint8_t df;            /* direction flag */
  uint8_t pad_[3];
  void *thread;          /* runtime-private per-thread data */
  /* x87: a stack of doubles. 64-bit programs barely use it (a handful of instructions in the C runtime);
   * 80-bit operands are converted to and from double. */
  double st[8];
  uint16_t fcw, fsw;
  uint8_t ftop;
  /* AVX: bits 128..255 of ymm0..ymm15. Instructions in the VEX encoding clear them when they write an xmm
   * register; the older SSE encodings leave them alone. */
  XMM xh[16];
  /* AVX-512: bits 256..511 of zmm0..zmm15, all of zmm16..zmm31, the mask registers k0..k7 */
  XMM zh[16][2];
  XMM zx[16][4];
  uint64_t k[8];
} CPU;

typedef void (*rt_fn)(CPU *);

/* provided by the runtime */
void rt_call(CPU *c, uint64_t target);             /* indirect call / tail call dispatch */
void rt_local_check(CPU *c, uint64_t fn, int same); /* lifter option --regs check */
/* A call through a pointer, from one place in the program. Most such places reach the same function every
 * time, so each keeps a pointer to the table entry of the last function it reached (one pointer, read and
 * written whole; the entry itself never changes). Anything else goes the long way and is remembered. */
struct RtFuncEnt { uint64_t addr; void (*fn)(CPU *); };
void rt_call_miss(CPU *c, uint64_t target, const struct RtFuncEnt **site);
#define RT_ICALL(c, t) ({ static const struct RtFuncEnt *ic_; uint64_t t_ = (t); const struct RtFuncEnt *e_ = __atomic_load_n(&ic_, __ATOMIC_RELAXED); \
  if (__builtin_expect(e_ && e_->addr == t_, 1)) e_->fn(c); else rt_call_miss((c), t_, &ic_); })
void rt_trap(CPU *c, uint64_t addr, int kind) __attribute__((noreturn));
void rt_unsupported(CPU *c, uint64_t addr, const char *what) __attribute__((noreturn));
void rt_bad_jump(CPU *c, uint64_t addr, uint64_t target) __attribute__((noreturn));
void rt_cpuid(CPU *c);
uint64_t rt_rdtsc(void);
enum { TRAP_DIV = 1, TRAP_INT3 = 2, TRAP_UD = 3, TRAP_HLT = 4, TRAP_INT = 5 };

#define RT_INLINE static inline __attribute__((always_inline))

/* ---- memory ----
 * x86 guarantees total store order: a thread's stores become visible to other threads in
 * program order, and its loads observe memory in program order. ARM does not, and x86 code
 * relies on it (a spinlock is released with a plain store). On hosts with a weaker memory
 * model every aligned guest access is therefore a load-acquire / store-release; unaligned
 * ones (which cannot use those instructions) are followed by a full barrier. */
/* RT_STRICT_LOADS (used by the comparison with the original code, recomp/diff) makes two things behave as on
 * the x86-64 processor that a correct program never notices:
 * - a C compiler may leave out a load whose value is never used, so an access the original makes only to see
 *   whether the memory is there (a stack probe) does not fault: here every load touches its first and last byte;
 * - x86-64 refuses an address whose top 17 bits are not all equal; ARM64 Linux ignores the top byte of an
 *   address, so a pointer with rubbish there works: here such an address stops the program;
 * - a C compiler may leave out a store of the value the memory already holds (it has just loaded it): the bytes
 *   end up the same, but the original did write there, which shows if the page is read-only: here every store
 *   is performed (RT_PUT). Found by the comparison itself on 19/11/2026: gcc 13 at -O1 dropped
 *   "mov dword [x],0" after "cmp dword [x],0 / je" in one function of the test programs. */
#ifdef RT_STRICT_LOADS
#define RT_PUT(T, a, v) do { struct __attribute__((packed)) { T x; } volatile *p_ = (void *)(a); p_->x = (v); } while (0)
#else
#define RT_PUT(T, a, v) do { T t_ = (v); memcpy((void *)(a), &t_, sizeof t_); } while (0)
#endif
#ifdef RT_STRICT_LOADS
#define RT_CANON(a) ((void)(__builtin_expect((uint64_t)(((int64_t)(a)) >> 47) + 1 > 1, 0) ? __builtin_trap() : (void)0))
#define RT_TOUCH(a, n) (RT_CANON(a), (void)*(const volatile uint8_t *)(a), (void)*(const volatile uint8_t *)((a) + (n) - 1))
#else
#define RT_CANON(a) ((void)0)
#define RT_TOUCH(a, n) ((void)0)
#endif
#if defined(__x86_64__) || defined(__i386__) || defined(RT_NO_TSO)
RT_INLINE uint8_t LD8_raw(uint64_t a) { return *(const uint8_t *)a; }
RT_INLINE uint16_t LD16_raw(uint64_t a) { uint16_t v; memcpy(&v, (const void *)a, 2); return v; }
RT_INLINE uint32_t LD32_raw(uint64_t a) { uint32_t v; memcpy(&v, (const void *)a, 4); return v; }
RT_INLINE uint64_t LD64_raw(uint64_t a) { uint64_t v; memcpy(&v, (const void *)a, 8); return v; }
RT_INLINE void ST8_raw(uint64_t a, uint8_t v) { RT_PUT(uint8_t, a, v); }
RT_INLINE void ST16_raw(uint64_t a, uint16_t v) { RT_PUT(uint16_t, a, v); }
RT_INLINE void ST32_raw(uint64_t a, uint32_t v) { RT_PUT(uint32_t, a, v); }
RT_INLINE void ST64_raw(uint64_t a, uint64_t v) { RT_PUT(uint64_t, a, v); }
RT_INLINE XMM LDX_raw(uint64_t a) { XMM v; memcpy(&v, (const void *)a, 16); return v; }
RT_INLINE void STX_raw(uint64_t a, XMM v) { RT_PUT(XMM, a, v); }
#else
#define RT_TSO_LD(T, mask) \
  if (__builtin_expect((a & (mask)) == 0, 1)) return __atomic_load_n((const T *)a, __ATOMIC_ACQUIRE); \
  T v; memcpy(&v, (const void *)a, sizeof v); __atomic_thread_fence(__ATOMIC_SEQ_CST); return v;
#define RT_TSO_ST(T, mask) \
  if (__builtin_expect((a & (mask)) == 0, 1)) { __atomic_store_n((T *)a, v, __ATOMIC_RELEASE); return; } \
  RT_PUT(T, a, v); __atomic_thread_fence(__ATOMIC_SEQ_CST);
RT_INLINE uint8_t LD8_raw(uint64_t a) { return __atomic_load_n((const uint8_t *)a, __ATOMIC_ACQUIRE); }
RT_INLINE uint16_t LD16_raw(uint64_t a) { RT_TSO_LD(uint16_t, 1) }
RT_INLINE uint32_t LD32_raw(uint64_t a) { RT_TSO_LD(uint32_t, 3) }
RT_INLINE uint64_t LD64_raw(uint64_t a) { RT_TSO_LD(uint64_t, 7) }
RT_INLINE void ST8_raw(uint64_t a, uint8_t v) { __atomic_store_n((uint8_t *)a, v, __ATOMIC_RELEASE); }
RT_INLINE void ST16_raw(uint64_t a, uint16_t v) { RT_TSO_ST(uint16_t, 1) }
RT_INLINE void ST32_raw(uint64_t a, uint32_t v) { RT_TSO_ST(uint32_t, 3) }
RT_INLINE void ST64_raw(uint64_t a, uint64_t v) { RT_TSO_ST(uint64_t, 7) }
#define RT_ORDERED 1                 /* this build keeps the x86 order of memory accesses between threads */
#ifdef RT_VECTOR_ORDERED
RT_INLINE XMM LDX_raw(uint64_t a) { XMM v; v.q[0] = LD64_raw(a); v.q[1] = LD64_raw(a + 8); return v; }
RT_INLINE void STX_raw(uint64_t a, XMM v) { ST64_raw(a, v.q[0]); ST64_raw(a + 8, v.q[1]); }
#else
RT_INLINE XMM LDX_raw(uint64_t a) { XMM v; memcpy(&v, (const void *)a, 16); return v; }
RT_INLINE void STX_raw(uint64_t a, XMM v) { RT_PUT(XMM, a, v); }
#endif
#endif
RT_INLINE uint8_t LD8(uint64_t a) { RT_TOUCH(a, 1); return LD8_raw(a); }
RT_INLINE uint16_t LD16(uint64_t a) { RT_TOUCH(a, 2); return LD16_raw(a); }
RT_INLINE uint32_t LD32(uint64_t a) { RT_TOUCH(a, 4); return LD32_raw(a); }
RT_INLINE uint64_t LD64(uint64_t a) { RT_TOUCH(a, 8); return LD64_raw(a); }
RT_INLINE XMM LDX(uint64_t a) { RT_TOUCH(a, 16); return LDX_raw(a); }
RT_INLINE void ST8(uint64_t a, uint8_t v) { RT_CANON(a); ST8_raw(a, v); }
RT_INLINE void ST16(uint64_t a, uint16_t v) { RT_CANON(a); ST16_raw(a, v); }
RT_INLINE void ST32(uint64_t a, uint32_t v) { RT_CANON(a); ST32_raw(a, v); }
RT_INLINE void ST64(uint64_t a, uint64_t v) { RT_CANON(a); ST64_raw(a, v); }
RT_INLINE void STX(uint64_t a, XMM v) { RT_CANON(a); STX_raw(a, v); }
/* The slots that push, pop and call write and read (return addresses, saved registers) belong to the thread
 * that owns the stack: no other thread reads them, so on ARM they need no ordered access. RT_STACK_ORDERED
 * turns that off. */
#if defined(RT_STACK_ORDERED) || defined(__x86_64__) || defined(__i386__) || defined(RT_NO_TSO)
#define STK64 ST64
#define LDK64 LD64
#else
RT_INLINE void STK64(uint64_t a, uint64_t v) { RT_CANON(a); RT_PUT(uint64_t, a, v); }
RT_INLINE uint64_t LDK64(uint64_t a) { RT_TOUCH(a, 8); uint64_t v; memcpy(&v, (const void *)a, 8); return v; }
#endif
/* Which accesses keep the x86 order between threads on ARM, and which do not.
 * Ordered (load-acquire / store-release): every load and store of the general registers: pointers, counters,
 * flags, everything that code shared between threads without a lock is made of.
 * Plain:
 *  - what goes to or comes from an XMM register (floats, vectors): LDX STX LDX32 LDX64 STX32 STX64 LDF32 LDF64.
 *    RT_VECTOR_ORDERED orders them too.
 *  - the copies and fills of REP MOVS / REP STOS (LDS* STS*), followed by one full barrier when the instruction
 *    ends (RT_STR_END), so that everything it wrote is in place before anything that comes after. x86 itself does
 *    not promise the order of the stores inside one such instruction. RT_STRING_ORDERED orders each element.
 * The first choice is a trade: a program that passes floats or vectors between threads with no lock and no
 * barrier, and depends on their order, could see them out of order. The FEX emulator makes the same two choices by
 * default (its settings VectorTSOEnabled and MemcpySetTSOEnabled are off). */
RT_INLINE uint8_t LDP8(uint64_t a) { RT_TOUCH(a, 1); return *(const uint8_t *)a; }
RT_INLINE uint16_t LDP16(uint64_t a) { RT_TOUCH(a, 2); uint16_t v; memcpy(&v, (const void *)a, 2); return v; }
RT_INLINE uint32_t LDP32(uint64_t a) { RT_TOUCH(a, 4); uint32_t v; memcpy(&v, (const void *)a, 4); return v; }
RT_INLINE uint64_t LDP64(uint64_t a) { RT_TOUCH(a, 8); uint64_t v; memcpy(&v, (const void *)a, 8); return v; }
RT_INLINE void STP8(uint64_t a, uint8_t v) { RT_CANON(a); RT_PUT(uint8_t, a, v); }
RT_INLINE void STP16(uint64_t a, uint16_t v) { RT_CANON(a); RT_PUT(uint16_t, a, v); }
RT_INLINE void STP32(uint64_t a, uint32_t v) { RT_CANON(a); RT_PUT(uint32_t, a, v); }
RT_INLINE void STP64(uint64_t a, uint64_t v) { RT_CANON(a); RT_PUT(uint64_t, a, v); }
#if defined(RT_ORDERED) && !defined(RT_VECTOR_ORDERED)
#define LDX32 LDP32
#define LDX64 LDP64
#define STX32 STP32
#define STX64 STP64
#else
#define LDX32 LD32
#define LDX64 LD64
#define STX32 ST32
#define STX64 ST64
#endif
#if defined(RT_ORDERED) && !defined(RT_STRING_ORDERED)
#define LDS8 LDP8
#define LDS16 LDP16
#define LDS32 LDP32
#define LDS64 LDP64
#define STS8 STP8
#define STS16 STP16
#define STS32 STP32
#define STS64 STP64
#define RT_STR_END() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#else
#define LDS8 LD8
#define LDS16 LD16
#define LDS32 LD32
#define LDS64 LD64
#define STS8 ST8
#define STS16 ST16
#define STS32 ST32
#define STS64 ST64
#define RT_STR_END() ((void)0)
#endif
RT_INLINE float LDF32(uint64_t a) { uint32_t u = LDX32(a); float v; memcpy(&v, &u, 4); return v; }
RT_INLINE double LDF64(uint64_t a) { uint64_t u = LDX64(a); double v; memcpy(&v, &u, 8); return v; }

/* unaligned atomics for LOCK-prefixed instructions */
typedef uint8_t __attribute__((aligned(1), may_alias)) au8;
typedef uint16_t __attribute__((aligned(1), may_alias)) au16;
typedef uint32_t __attribute__((aligned(1), may_alias)) au32;
typedef uint64_t __attribute__((aligned(1), may_alias)) au64;

/* ---- flags helpers (flags are locals named cf pf af zf sf of in generated code) ---- */
#define PAR8(x) ((uint8_t)!__builtin_parity((uint8_t)(x)))

/* pack/unpack RFLAGS for pushfq/popfq/lahf/sahf */
#define FLAGS_PACK() ((uint64_t)(cf | 2u | (pf << 2) | (af << 4) | (zf << 6) | (sf << 7) | ((uint32_t)c->df << 10) | ((uint32_t)of << 11) | 0x200u))
#define FLAGS_UNPACK(v) do { uint64_t v_ = (v); cf = v_ & 1; pf = (v_ >> 2) & 1; af = (v_ >> 4) & 1; zf = (v_ >> 6) & 1; sf = (v_ >> 7) & 1; c->df = (v_ >> 10) & 1; of = (v_ >> 11) & 1; } while (0)

RT_INLINE uint64_t rt_rcl(uint64_t a, unsigned n, unsigned bits, uint8_t *cf, uint8_t *of) {
  uint64_t mask = bits == 64 ? ~0ull : ((1ull << bits) - 1);
  unsigned cnt = (n & (bits == 64 ? 63 : 31)) % (bits + 1);
  uint8_t c_ = *cf;
  a &= mask;
  for (unsigned i = 0; i < cnt; i++) { uint8_t t = (a >> (bits - 1)) & 1; a = ((a << 1) | c_) & mask; c_ = t; }
  if (n & (bits == 64 ? 63 : 31)) { *cf = c_; *of = (uint8_t)(((a >> (bits - 1)) & 1) ^ c_); }
  return a;
}
RT_INLINE uint64_t rt_rcr(uint64_t a, unsigned n, unsigned bits, uint8_t *cf, uint8_t *of) {
  uint64_t mask = bits == 64 ? ~0ull : ((1ull << bits) - 1);
  unsigned cnt = (n & (bits == 64 ? 63 : 31)) % (bits + 1);
  uint8_t c_ = *cf;
  a &= mask;
  if (n & (bits == 64 ? 63 : 31)) *of = (uint8_t)(((a >> (bits - 1)) & 1) ^ c_);
  for (unsigned i = 0; i < cnt; i++) { uint8_t t = a & 1; a = (a >> 1) | ((uint64_t)c_ << (bits - 1)); c_ = t; }
  if (n & (bits == 64 ? 63 : 31)) *cf = c_;
  return a & mask;
}

/* ---- SSE float semantics, bit-exact on any IEEE-754 host ---- */
RT_INLINE uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
RT_INLINE float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
RT_INLINE uint64_t d2u(double f) { uint64_t u; memcpy(&u, &f, 8); return u; }
RT_INLINE double u2d(uint64_t u) { double f; memcpy(&f, &u, 8); return f; }
#define F32_QNAN_BIT 0x00400000u
#define F64_QNAN_BIT 0x0008000000000000ull
#define F32_DEFNAN 0xFFC00000u
#define F64_DEFNAN 0xFFF8000000000000ull
/* ---- x87 ---- */
#define RT_ST(c, i) ((c)->st[((c)->ftop + (i)) & 7])
RT_INLINE void rt_fpush(CPU *c, double v) { c->ftop = (uint8_t)((c->ftop - 1) & 7); c->st[c->ftop] = v; }
RT_INLINE void rt_fpop(CPU *c) { c->ftop = (uint8_t)((c->ftop + 1) & 7); }
RT_INLINE uint16_t rt_fsw(CPU *c) { return (uint16_t)((c->fsw & ~0x3800) | (c->ftop << 11)); }
/* Counts what has no single right answer across processors: cpuid, rdtsc, a partial fprem step, and the
   approximate reciprocals (rcpps, rsqrtps: Intel and AMD give different low bits; here they are computed exactly).
   Only the comparison with the original code reads it (recomp/diff). */
extern unsigned long rt_env_reads;
/* fprem / fprem1: ST0 = remainder of ST0 / ST1. When the two exponents are 64 or more apart the instruction
   only does part of the reduction (it takes 32 to 63 bits of the quotient), sets C2 and leaves the quotient
   bits alone; programs repeat it until C2 is clear. Otherwise C2 = 0 and C0, C3, C1 = bits 2, 1, 0 of the quotient. */
/* the C library's NaN for an invalid remainder has the host's sign (negative on x86, positive on ARM): x86 rules here */
RT_INLINE double rt_fprem_res(double r, double a, double b) {
  if (__builtin_expect(r != r, 0)) {
    if (a != a) return u2d(d2u(a) | 0x0008000000000000ull);
    if (b != b) return u2d(d2u(b) | 0x0008000000000000ull);
    return u2d(0xFFF8000000000000ull);
  }
  return r;
}
RT_INLINE void rt_fprem(CPU *c, int nearest) {
  double x = RT_ST(c, 0), y = RT_ST(c, 1), r; unsigned q = 0;
  if (x == x && y == y && y != 0 && __builtin_fabs(x) < __builtin_inf() && __builtin_fabs(y) < __builtin_inf()) {
    int d = x != 0 ? ilogb(x) - ilogb(y) : 0;
    if (d >= 64) {
      rt_env_reads++;                                     /* how many bits one step takes differs between processor makers */
      int n = (d & 31) | 32;
      RT_ST(c, 0) = fmod(x, ldexp(y, d - n));
      c->fsw = (uint16_t)((c->fsw & ~0x4700) | 0x0400);
      return;
    }
  }
  if (nearest) { int qi = 0; r = remquo(x, y, &qi); q = (unsigned)(qi < 0 ? -qi : qi); }
  else {
    r = fmod(x, y);
    double qd = __builtin_fabs((x - r) / y);
    if (qd == qd && qd < 9007199254740992.0) q = (unsigned)((uint64_t)qd & 7);
  }
  RT_ST(c, 0) = rt_fprem_res(r, x, y);
  c->fsw = (uint16_t)((c->fsw & ~0x4700) | ((q & 4) ? 0x0100 : 0) | ((q & 2) ? 0x4000 : 0) | ((q & 1) ? 0x0200 : 0));
}
RT_INLINE double rt_f80_load(uint64_t a) {              /* 80-bit extended -> double, rounded to nearest */
  uint64_t m = LD64(a); uint16_t se = LD16(a + 8);
  uint64_t sign = (uint64_t)(se >> 15) << 63; int e = se & 0x7FFF;
  /* encodings the processor does not accept as numbers (integer bit clear with a non-zero exponent: "unnormal",
   * pseudo-infinity, pseudo-NaN): storing them as a double is an invalid operation, the answer is the default NaN */
  if (e && !(m >> 63)) return u2d(0xFFF8000000000000ull);
  if (e == 0x7FFF) return u2d(sign | 0x7FF0000000000000ull | ((m << 1) ? 0x0008000000000000ull | ((m << 1) >> 12) : 0));
  if (!m) return u2d(sign);
  if (!e) e = 1;                                          /* denormal and pseudo-denormal: exponent as for 1 */
  while (!(m >> 63)) { m <<= 1; e--; }
  int de = e - 16383 + 1023, shift = 11;                  /* bits dropped for a 53-bit significand; more for a denormal double */
  if (de <= 0) shift += 1 - de;
  if (shift > 64) return u2d(sign);
  uint64_t r = shift == 64 ? 0 : m >> shift, rem = shift == 64 ? m : m & ((1ull << shift) - 1), half = 1ull << (shift - 1);
  if (rem > half || (rem == half && (r & 1))) r++;        /* ties to even */
  if (de <= 0) return u2d(sign | r);                      /* r == 2^52 is the smallest normal number, encoded the same way */
  if (r >> 53) { r >>= 1; de++; }
  if (de >= 2047) return u2d(sign | 0x7FF0000000000000ull);
  return u2d(sign | ((uint64_t)de << 52) | (r & 0x000FFFFFFFFFFFFFull));
}
RT_INLINE void rt_f80_store(uint64_t a, double v) {     /* double -> 80-bit extended, exact */
  uint64_t u = d2u(v), frac = u & 0x000FFFFFFFFFFFFFull, m; int e = (int)((u >> 52) & 0x7FF); uint16_t se = (uint16_t)((u >> 63) << 15);
  if (e == 0x7FF) { m = 0x8000000000000000ull | (frac << 11); se |= 0x7FFF; }
  else if (e == 0) {
    if (!frac) m = 0;
    else { int x = 1 - 1023 + 16383; m = frac << 11; while (!(m >> 63)) { m <<= 1; x--; } se |= (uint16_t)x; }
  } else { m = 0x8000000000000000ull | (frac << 11); se |= (uint16_t)(e - 1023 + 16383); }
  ST64(a, m); ST16(a + 8, se);
}
/* fxsave / fxrstor: the 512-byte record of the floating point state (a sound mixer saves it, changes
 * MXCSR and puts it back). x87 registers are doubles here; the instruction and data pointers read as zero. */
/* MXCSR: the program gets back the value it stored. The six sticky status bits (invalid ... inexact) are not
 * collected from the arithmetic: a function that reads them right after computing sees them clear, where the
 * original sees e.g. "inexact". (Taking them from the host's floating point unit was tried and is wrong: the
 * x87 arithmetic, which is done with host doubles here, must not touch them.) */
#ifdef RT_HOST_FPFLAGS
/* Experiment (built only by the comparison workflow): the six status bits come from the status register of the
 * processor the code runs on, which collects the same six conditions for the arithmetic the compiler emits.
 * Known not to be exact: x86 sets "denormal operand" where ARM does not, and an ordered comparison of a quiet NaN
 * differs between compilers. */
# if defined(__aarch64__)
RT_INLINE uint32_t rt_hostfl_get(void) { uint64_t s; __asm__ volatile("mrs %0, fpsr" : "=r"(s)); return (uint32_t)((s & 1) | ((s >> 7 & 1) << 1) | ((s >> 1 & 0xF) << 2)); }
RT_INLINE void rt_hostfl_set(uint32_t m) {
  uint64_t s; __asm__ volatile("mrs %0, fpsr" : "=r"(s));
  s = (s & ~0x9Full) | (m & 1) | ((uint64_t)(m >> 1 & 1) << 7) | ((uint64_t)(m >> 2 & 0xF) << 1);
  __asm__ volatile("msr fpsr, %0" : : "r"(s));
}
# elif defined(__x86_64__)
RT_INLINE uint32_t rt_hostfl_get(void) { return __builtin_ia32_stmxcsr() & 0x3F; }
RT_INLINE void rt_hostfl_set(uint32_t m) { __builtin_ia32_ldmxcsr((__builtin_ia32_stmxcsr() & ~0x3Fu) | (m & 0x3F)); }
# else
RT_INLINE uint32_t rt_hostfl_get(void) { return 0; }
RT_INLINE void rt_hostfl_set(uint32_t m) { (void)m; }
# endif
RT_INLINE uint32_t rt_mxcsr_get(CPU *c) { return (c->mxcsr & ~0x3Fu) | rt_hostfl_get(); }
RT_INLINE void rt_mxcsr_set(CPU *c, uint32_t v) { c->mxcsr = v; rt_hostfl_set(v & 0x3F); }
#else
RT_INLINE uint32_t rt_mxcsr_get(CPU *c) { return c->mxcsr; }
RT_INLINE void rt_mxcsr_set(CPU *c, uint32_t v) { c->mxcsr = v; }
#endif
RT_INLINE void rt_fxsave(CPU *c, uint64_t a) {
  memset((void *)a, 0, 512);
  ST16(a, c->fcw); ST16(a + 2, rt_fsw(c));
  ST32(a + 24, rt_mxcsr_get(c)); ST32(a + 28, 0xFFFF);
  for (int i = 0; i < 8; i++) rt_f80_store(a + 32 + 16 * i, RT_ST(c, i));
  memcpy((void *)(a + 160), c->x, 16 * 16);
}
RT_INLINE void rt_fxrstor(CPU *c, uint64_t a) {
  c->fcw = LD16(a); c->fsw = LD16(a + 2); c->ftop = (uint8_t)((c->fsw >> 11) & 7);
  rt_mxcsr_set(c, LD32(a + 24));
  for (int i = 0; i < 8; i++) RT_ST(c, i) = rt_f80_load(a + 32 + 16 * i);
  memcpy(c->x, (const void *)(a + 160), 16 * 16);
}
RT_INLINE double rt_fround(CPU *c, double v) {           /* to an integer value, by the rounding mode of the control word */
  switch ((c->fcw >> 10) & 3) {
    case 1: return __builtin_floor(v);
    case 2: return __builtin_ceil(v);
    case 3: return __builtin_trunc(v);
  }
  return __builtin_rint(v);
}
RT_INLINE int64_t rt_f2i(double v, int bits) {           /* out of range or NaN gives the "integer indefinite" value */
  double lim = bits == 16 ? 32768.0 : bits == 32 ? 2147483648.0 : 9223372036854775808.0;
  if (!(v >= -lim && v < lim)) return bits == 16 ? -32768 : bits == 32 ? (int64_t)INT32_MIN : INT64_MIN;
  return (int64_t)v;
}

RT_INLINE int f32_isnan(float a) { return (f2u(a) & 0x7FFFFFFFu) > 0x7F800000u; }
RT_INLINE int f64_isnan(double a) { return (d2u(a) & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; }
/* x86 rule for binary ops: first NaN operand wins (quieted); invalid operation gives the default NaN */
RT_INLINE float f32_res(float r, float a, float b) {
  if (__builtin_expect(r != r, 0)) {
    if (f32_isnan(a)) return u2f(f2u(a) | F32_QNAN_BIT);
    if (f32_isnan(b)) return u2f(f2u(b) | F32_QNAN_BIT);
    return u2f(F32_DEFNAN);
  }
  return r;
}
RT_INLINE double f64_res(double r, double a, double b) {
  if (__builtin_expect(r != r, 0)) {
    if (f64_isnan(a)) return u2d(d2u(a) | F64_QNAN_BIT);
    if (f64_isnan(b)) return u2d(d2u(b) | F64_QNAN_BIT);
    return u2d(F64_DEFNAN);
  }
  return r;
}
/* `volatile`-free barrier: keep the host compiler from folding with different NaN rules */
RT_INLINE float f32_add(float a, float b) { return f32_res(a + b, a, b); }
RT_INLINE float f32_sub(float a, float b) { return f32_res(a - b, a, b); }
RT_INLINE float f32_mul(float a, float b) { return f32_res(a * b, a, b); }
RT_INLINE float f32_div(float a, float b) { return f32_res(a / b, a, b); }
RT_INLINE float f32_min(float a, float b) { return a < b ? a : b; }
RT_INLINE float f32_max(float a, float b) { return a > b ? a : b; }
RT_INLINE float f32_sqrt(float a) { return f32_res(__builtin_sqrtf(a), a, a); }
RT_INLINE double f64_add(double a, double b) { return f64_res(a + b, a, b); }
RT_INLINE double f64_sub(double a, double b) { return f64_res(a - b, a, b); }
RT_INLINE double f64_mul(double a, double b) { return f64_res(a * b, a, b); }
RT_INLINE double f64_div(double a, double b) { return f64_res(a / b, a, b); }
RT_INLINE double f64_min(double a, double b) { return a < b ? a : b; }
RT_INLINE double f64_max(double a, double b) { return a > b ? a : b; }
RT_INLINE double f64_sqrt(double a) { return f64_res(__builtin_sqrt(a), a, a); }
/* approximate reciprocals: x86 uses CPU-specific tables (max rel. error 1.5*2^-12), so these
 * are NOT bit-exact against real hardware; they are within the documented error bound. */
RT_INLINE float f32_rcp(float a) { rt_env_reads++; return f32_res(1.0f / a, a, a); }
RT_INLINE float f32_rsqrt(float a) { rt_env_reads++; return f32_res(1.0f / __builtin_sqrtf(a), a, a); }

RT_INLINE float f64_to_f32(double a) { if (f64_isnan(a)) { uint64_t u = d2u(a); return u2f((uint32_t)((u >> 63) << 31) | 0x7FC00000u | (uint32_t)((u >> 29) & 0x003FFFFFu)); } return (float)a; }
RT_INLINE double f32_to_f64(float a) { if (f32_isnan(a)) { uint32_t u = f2u(a); return u2d(((uint64_t)(u >> 31) << 63) | 0x7FF8000000000000ull | ((uint64_t)(u & 0x003FFFFFu) << 29)); } return (double)a; }

/* float -> int with the x86 "integer indefinite" result on NaN / overflow */
RT_INLINE int32_t f64_to_i32_trunc(double a) { if (!(a > -2147483649.0 && a < 2147483648.0)) return INT32_MIN; return (int32_t)a; }
RT_INLINE int64_t f64_to_i64_trunc(double a) { if (!(a >= -9223372036854775808.0 && a < 9223372036854775808.0)) return INT64_MIN; return (int64_t)a; }
RT_INLINE int32_t f32_to_i32_trunc(float a) { if (!(a >= -2147483648.0f && a < 2147483648.0f)) return INT32_MIN; return (int32_t)a; }
RT_INLINE int64_t f32_to_i64_trunc(float a) { if (!(a >= -9223372036854775808.0f && a < 9223372036854775808.0f)) return INT64_MIN; return (int64_t)a; }
/* round-to-nearest-even (the MXCSR default) without touching the host rounding mode */
RT_INLINE double rt_rne(double a) {
  if (!(a > -4503599627370496.0 && a < 4503599627370496.0)) return a;   /* already integral, inf or NaN */
  double t = (double)(int64_t)a;          /* trunc */
  double d = a - t;
  if (d > 0.5 || (d == 0.5 && ((int64_t)t & 1))) t += 1.0;
  else if (d < -0.5 || (d == -0.5 && ((int64_t)t & 1))) t -= 1.0;
  return t;
}
RT_INLINE int32_t f64_to_i32_rne(double a) { double r = rt_rne(a); if (!(r >= -2147483648.0 && r < 2147483648.0)) return INT32_MIN; return (int32_t)r; }
RT_INLINE int64_t f64_to_i64_rne(double a) { double r = rt_rne(a); if (!(r >= -9223372036854775808.0 && r < 9223372036854775808.0)) return INT64_MIN; return (int64_t)r; }
RT_INLINE int32_t f32_to_i32_rne(float a) { return f64_to_i32_rne((double)a); }
RT_INLINE int64_t f32_to_i64_rne(float a) { return f64_to_i64_rne((double)a); }

/* (u)comiss/(u)comisd: sets zf pf cf */
/* unordered: zf pf cf all set; a > b: none; a < b: cf; equal: zf. Written without branches so that the C compiler
 * sees plain comparisons and joins them with the test of the jump that follows. */
#define FCOMI(a, b) do { __typeof__(a) a_ = (a), b_ = (b); cf = !(a_ >= b_); zf = !(a_ < b_ || a_ > b_); pf = (a_ != a_) | (b_ != b_); of = 0; sf = 0; af = 0; } while (0)

RT_INLINE int f32_cmp(float a, float b, int pred) {
  int un = (a != a) || (b != b);
  switch (pred & 15) {
    case 8: return un || a == b;
    case 9: return un || a < b;
    case 10: return un || a <= b;
    case 11: return 0;
    case 12: return !un && a != b;
    case 13: return !un && a >= b;
    case 14: return !un && a > b;
    case 15: return 1;
    case 0: return !un && a == b;
    case 1: return !un && a < b;
    case 2: return !un && a <= b;
    case 3: return un;
    case 4: return un || a != b;
    case 5: return un || !(a < b);
    case 6: return un || !(a <= b);
    case 7: return !un;
    default: return 0;
  }
}
RT_INLINE int f64_cmp(double a, double b, int pred) {
  int un = (a != a) || (b != b);
  switch (pred & 15) {
    case 8: return un || a == b;
    case 9: return un || a < b;
    case 10: return un || a <= b;
    case 11: return 0;
    case 12: return !un && a != b;
    case 13: return !un && a >= b;
    case 14: return !un && a > b;
    case 15: return 1;
    case 0: return !un && a == b;
    case 1: return !un && a < b;
    case 2: return !un && a <= b;
    case 3: return un;
    case 4: return un || a != b;
    case 5: return un || !(a < b);
    case 6: return un || !(a <= b);
    case 7: return !un;
    default: return 0;
  }
}

/* ---- packed helpers: every one takes and returns XMM by value ---- */
#define XLOOP(n) for (int i = 0; i < (n); i++)
#define X_BIN(name, n, fld, expr) RT_INLINE XMM name(XMM a, XMM b) { XMM r = a; XLOOP(n) r.fld[i] = (expr); return r; }
#define A(fld) a.fld[i]
#define B(fld) b.fld[i]
/* Packed add, subtract, multiply, divide: all lanes are worked out with the plain operation first (the C compiler
 * turns that into one vector instruction), and only when some lane came out as a NaN are the lanes done again
 * one at a time, with the x86 rule for which NaN comes out. The result is the same as doing every lane that way. */
#define X_FBIN(name, n, fld, op, one) RT_INLINE XMM name(XMM a, XMM b) { XMM r; int bad = 0; \
  XLOOP(n) r.fld[i] = a.fld[i] op b.fld[i]; XLOOP(n) bad |= r.fld[i] != r.fld[i]; \
  if (__builtin_expect(bad, 0)) XLOOP(n) r.fld[i] = one(a.fld[i], b.fld[i]); return r; }
X_FBIN(x_addps, 4, f, +, f32_add)  X_FBIN(x_subps, 4, f, -, f32_sub)
X_FBIN(x_mulps, 4, f, *, f32_mul)  X_FBIN(x_divps, 4, f, /, f32_div)
X_BIN(x_minps, 4, f, f32_min(A(f), B(f)))  X_BIN(x_maxps, 4, f, f32_max(A(f), B(f)))
X_FBIN(x_addpd, 2, pd, +, f64_add)  X_FBIN(x_subpd, 2, pd, -, f64_sub)
X_FBIN(x_mulpd, 2, pd, *, f64_mul)  X_FBIN(x_divpd, 2, pd, /, f64_div)
X_BIN(x_minpd, 2, pd, f64_min(A(pd), B(pd)))  X_BIN(x_maxpd, 2, pd, f64_max(A(pd), B(pd)))
X_BIN(x_and, 2, q, A(q) & B(q))  X_BIN(x_andn, 2, q, ~A(q) & B(q))
X_BIN(x_or, 2, q, A(q) | B(q))   X_BIN(x_xor, 2, q, A(q) ^ B(q))
X_BIN(x_paddb, 16, b, (uint8_t)(A(b) + B(b)))  X_BIN(x_paddw, 8, w, (uint16_t)(A(w) + B(w)))
X_BIN(x_paddd, 4, d, A(d) + B(d))  X_BIN(x_paddq, 2, q, A(q) + B(q))
X_BIN(x_psubb, 16, b, (uint8_t)(A(b) - B(b)))  X_BIN(x_psubw, 8, w, (uint16_t)(A(w) - B(w)))
X_BIN(x_psubd, 4, d, A(d) - B(d))  X_BIN(x_psubq, 2, q, A(q) - B(q))
RT_INLINE int32_t rt_sat(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
X_BIN(x_paddsb, 16, sb, (int8_t)rt_sat(A(sb) + B(sb), -128, 127))
X_BIN(x_paddsw, 8, sw, (int16_t)rt_sat(A(sw) + B(sw), -32768, 32767))
X_BIN(x_psubsb, 16, sb, (int8_t)rt_sat(A(sb) - B(sb), -128, 127))
X_BIN(x_psubsw, 8, sw, (int16_t)rt_sat(A(sw) - B(sw), -32768, 32767))
X_BIN(x_paddusb, 16, b, (uint8_t)rt_sat(A(b) + B(b), 0, 255))
X_BIN(x_paddusw, 8, w, (uint16_t)rt_sat(A(w) + B(w), 0, 65535))
X_BIN(x_psubusb, 16, b, (uint8_t)rt_sat(A(b) - B(b), 0, 255))
X_BIN(x_psubusw, 8, w, (uint16_t)rt_sat(A(w) - B(w), 0, 65535))
X_BIN(x_pmullw, 8, w, (uint16_t)(A(sw) * B(sw)))
X_BIN(x_pmulhw, 8, w, (uint16_t)((A(sw) * B(sw)) >> 16))
X_BIN(x_pmulhuw, 8, w, (uint16_t)(((uint32_t)A(w) * B(w)) >> 16))
X_BIN(x_pmulld, 4, d, A(d) * B(d))
X_BIN(x_pcmpeqb, 16, b, A(b) == B(b) ? 0xFF : 0)  X_BIN(x_pcmpeqw, 8, w, A(w) == B(w) ? 0xFFFF : 0)
X_BIN(x_pcmpeqd, 4, d, A(d) == B(d) ? 0xFFFFFFFFu : 0)  X_BIN(x_pcmpeqq, 2, q, A(q) == B(q) ? ~0ull : 0)
X_BIN(x_pcmpgtb, 16, b, A(sb) > B(sb) ? 0xFF : 0)  X_BIN(x_pcmpgtw, 8, w, A(sw) > B(sw) ? 0xFFFF : 0)
X_BIN(x_pcmpgtd, 4, d, A(sd) > B(sd) ? 0xFFFFFFFFu : 0)  X_BIN(x_pcmpgtq, 2, q, A(sq) > B(sq) ? ~0ull : 0)
X_BIN(x_pminub, 16, b, A(b) < B(b) ? A(b) : B(b))  X_BIN(x_pmaxub, 16, b, A(b) > B(b) ? A(b) : B(b))
X_BIN(x_pminsw, 8, sw, A(sw) < B(sw) ? A(sw) : B(sw))  X_BIN(x_pmaxsw, 8, sw, A(sw) > B(sw) ? A(sw) : B(sw))
X_BIN(x_pminsd, 4, sd, A(sd) < B(sd) ? A(sd) : B(sd))  X_BIN(x_pmaxsd, 4, sd, A(sd) > B(sd) ? A(sd) : B(sd))
X_BIN(x_pminud, 4, d, A(d) < B(d) ? A(d) : B(d))  X_BIN(x_pmaxud, 4, d, A(d) > B(d) ? A(d) : B(d))
X_BIN(x_pavgb, 16, b, (uint8_t)((A(b) + B(b) + 1) >> 1))  X_BIN(x_pavgw, 8, w, (uint16_t)((A(w) + B(w) + 1) >> 1))
#undef A
#undef B
RT_INLINE XMM x_sqrtps(XMM a, XMM b) { XLOOP(4) a.f[i] = f32_sqrt(b.f[i]); return a; }
RT_INLINE XMM x_sqrtpd(XMM a, XMM b) { XLOOP(2) a.pd[i] = f64_sqrt(b.pd[i]); return a; }
RT_INLINE XMM x_rcpps(XMM a, XMM b) { XLOOP(4) a.f[i] = f32_rcp(b.f[i]); return a; }
RT_INLINE XMM x_rsqrtps(XMM a, XMM b) { XLOOP(4) a.f[i] = f32_rsqrt(b.f[i]); return a; }
RT_INLINE XMM x_pmuludq(XMM a, XMM b) { XMM r; r.q[0] = (uint64_t)a.d[0] * b.d[0]; r.q[1] = (uint64_t)a.d[2] * b.d[2]; return r; }
RT_INLINE XMM x_pmuldq(XMM a, XMM b) { XMM r; r.sq[0] = (int64_t)a.sd[0] * b.sd[0]; r.sq[1] = (int64_t)a.sd[2] * b.sd[2]; return r; }
/* SSE3 sums and differences of neighbours */
RT_INLINE XMM x_haddps(XMM a, XMM b) { XMM r; r.f[0] = f32_add(a.f[0], a.f[1]); r.f[1] = f32_add(a.f[2], a.f[3]); r.f[2] = f32_add(b.f[0], b.f[1]); r.f[3] = f32_add(b.f[2], b.f[3]); return r; }
RT_INLINE XMM x_hsubps(XMM a, XMM b) { XMM r; r.f[0] = f32_sub(a.f[0], a.f[1]); r.f[1] = f32_sub(a.f[2], a.f[3]); r.f[2] = f32_sub(b.f[0], b.f[1]); r.f[3] = f32_sub(b.f[2], b.f[3]); return r; }
RT_INLINE XMM x_haddpd(XMM a, XMM b) { XMM r; r.pd[0] = f64_add(a.pd[0], a.pd[1]); r.pd[1] = f64_add(b.pd[0], b.pd[1]); return r; }
RT_INLINE XMM x_hsubpd(XMM a, XMM b) { XMM r; r.pd[0] = f64_sub(a.pd[0], a.pd[1]); r.pd[1] = f64_sub(b.pd[0], b.pd[1]); return r; }
RT_INLINE XMM x_addsubps(XMM a, XMM b) { XMM r; r.f[0] = f32_sub(a.f[0], b.f[0]); r.f[1] = f32_add(a.f[1], b.f[1]); r.f[2] = f32_sub(a.f[2], b.f[2]); r.f[3] = f32_add(a.f[3], b.f[3]); return r; }
RT_INLINE XMM x_addsubpd(XMM a, XMM b) { XMM r; r.pd[0] = f64_sub(a.pd[0], b.pd[0]); r.pd[1] = f64_add(a.pd[1], b.pd[1]); return r; }
RT_INLINE XMM x_pmaddwd(XMM a, XMM b) { XMM r; XLOOP(4) r.d[i] = (uint32_t)(a.sw[2 * i] * b.sw[2 * i]) + (uint32_t)(a.sw[2 * i + 1] * b.sw[2 * i + 1]); return r; }
RT_INLINE XMM x_psadbw(XMM a, XMM b) { XMM r; for (int h = 0; h < 2; h++) { uint32_t s = 0; for (int i = 0; i < 8; i++) { int d = a.b[h * 8 + i] - b.b[h * 8 + i]; s += d < 0 ? -d : d; } r.q[h] = s; } return r; }
RT_INLINE XMM x_cmpps(XMM a, XMM b, int p) { XLOOP(4) a.d[i] = f32_cmp(a.f[i], b.f[i], p) ? 0xFFFFFFFFu : 0; return a; }
RT_INLINE XMM x_cmppd(XMM a, XMM b, int p) { XLOOP(2) a.q[i] = f64_cmp(a.pd[i], b.pd[i], p) ? ~0ull : 0; return a; }
/* unpack / pack / shuffle */
RT_INLINE XMM x_punpcklbw(XMM a, XMM b) { XMM r; XLOOP(8) { r.b[2 * i] = a.b[i]; r.b[2 * i + 1] = b.b[i]; } return r; }
RT_INLINE XMM x_punpckhbw(XMM a, XMM b) { XMM r; XLOOP(8) { r.b[2 * i] = a.b[8 + i]; r.b[2 * i + 1] = b.b[8 + i]; } return r; }
RT_INLINE XMM x_punpcklwd(XMM a, XMM b) { XMM r; XLOOP(4) { r.w[2 * i] = a.w[i]; r.w[2 * i + 1] = b.w[i]; } return r; }
RT_INLINE XMM x_punpckhwd(XMM a, XMM b) { XMM r; XLOOP(4) { r.w[2 * i] = a.w[4 + i]; r.w[2 * i + 1] = b.w[4 + i]; } return r; }
RT_INLINE XMM x_punpckldq(XMM a, XMM b) { XMM r; r.d[0] = a.d[0]; r.d[1] = b.d[0]; r.d[2] = a.d[1]; r.d[3] = b.d[1]; return r; }
RT_INLINE XMM x_punpckhdq(XMM a, XMM b) { XMM r; r.d[0] = a.d[2]; r.d[1] = b.d[2]; r.d[2] = a.d[3]; r.d[3] = b.d[3]; return r; }
RT_INLINE XMM x_punpcklqdq(XMM a, XMM b) { XMM r; r.q[0] = a.q[0]; r.q[1] = b.q[0]; return r; }
RT_INLINE XMM x_punpckhqdq(XMM a, XMM b) { XMM r; r.q[0] = a.q[1]; r.q[1] = b.q[1]; return r; }
RT_INLINE XMM x_packsswb(XMM a, XMM b) { XMM r; XLOOP(8) { r.sb[i] = (int8_t)rt_sat(a.sw[i], -128, 127); r.sb[8 + i] = (int8_t)rt_sat(b.sw[i], -128, 127); } return r; }
RT_INLINE XMM x_packuswb(XMM a, XMM b) { XMM r; XLOOP(8) { r.b[i] = (uint8_t)rt_sat(a.sw[i], 0, 255); r.b[8 + i] = (uint8_t)rt_sat(b.sw[i], 0, 255); } return r; }
RT_INLINE XMM x_packssdw(XMM a, XMM b) { XMM r; XLOOP(4) { r.sw[i] = (int16_t)rt_sat(a.sd[i], -32768, 32767); r.sw[4 + i] = (int16_t)rt_sat(b.sd[i], -32768, 32767); } return r; }
RT_INLINE XMM x_packusdw(XMM a, XMM b) { XMM r; XLOOP(4) { r.w[i] = (uint16_t)rt_sat(a.sd[i], 0, 65535); r.w[4 + i] = (uint16_t)rt_sat(b.sd[i], 0, 65535); } return r; }
RT_INLINE XMM x_pshufd(XMM b, int m) { XMM r; XLOOP(4) r.d[i] = b.d[(m >> (2 * i)) & 3]; return r; }
RT_INLINE XMM x_pshuflw(XMM b, int m) { XMM r = b; XLOOP(4) r.w[i] = b.w[(m >> (2 * i)) & 3]; return r; }
RT_INLINE XMM x_pshufhw(XMM b, int m) { XMM r = b; XLOOP(4) r.w[4 + i] = b.w[4 + ((m >> (2 * i)) & 3)]; return r; }
RT_INLINE XMM x_shufps(XMM a, XMM b, int m) { XMM r; r.d[0] = a.d[m & 3]; r.d[1] = a.d[(m >> 2) & 3]; r.d[2] = b.d[(m >> 4) & 3]; r.d[3] = b.d[(m >> 6) & 3]; return r; }
RT_INLINE XMM x_shufpd(XMM a, XMM b, int m) { XMM r; r.q[0] = a.q[m & 1]; r.q[1] = b.q[(m >> 1) & 1]; return r; }
/* widening moves (pmovzx*, pmovsx*): from the low elements of the source */
#define X_WIDEN(name, n, dst, src) RT_INLINE XMM name(XMM a) { XMM r; XLOOP(n) r.dst[i] = a.src[i]; return r; }
X_WIDEN(x_pmovzxbw, 8, w, b) X_WIDEN(x_pmovzxbd, 4, d, b) X_WIDEN(x_pmovzxbq, 2, q, b) X_WIDEN(x_pmovzxwd, 4, d, w) X_WIDEN(x_pmovzxwq, 2, q, w) X_WIDEN(x_pmovzxdq, 2, q, d)
X_WIDEN(x_pmovsxbw, 8, sw, sb) X_WIDEN(x_pmovsxbd, 4, sd, sb) X_WIDEN(x_pmovsxbq, 2, sq, sb) X_WIDEN(x_pmovsxwd, 4, sd, sw) X_WIDEN(x_pmovsxwq, 2, sq, sw) X_WIDEN(x_pmovsxdq, 2, sq, sd)
/* variable blends: the top bit of each mask element picks the source element */
RT_INLINE XMM x_blendvpd(XMM a, XMM b, XMM m) { XLOOP(2) if (m.q[i] >> 63) a.q[i] = b.q[i]; return a; }
RT_INLINE XMM x_blendvps(XMM a, XMM b, XMM m) { XLOOP(4) if (m.d[i] >> 31) a.d[i] = b.d[i]; return a; }
RT_INLINE XMM x_pblendvb(XMM a, XMM b, XMM m) { XLOOP(16) if (m.b[i] >> 7) a.b[i] = b.b[i]; return a; }
RT_INLINE XMM x_pshufb(XMM a, XMM b) { XMM r; XLOOP(16) r.b[i] = (b.b[i] & 0x80) ? 0 : a.b[b.b[i] & 15]; return r; }
RT_INLINE XMM x_palignr(XMM a, XMM b, int n) { XMM r; XLOOP(16) { int k = i + n; r.b[i] = k < 16 ? b.b[k] : (k < 32 ? a.b[k - 16] : 0); } return r; }
/* shifts: count already reduced to an integer */
RT_INLINE XMM x_psllw(XMM a, uint64_t n) { XLOOP(8) a.w[i] = n > 15 ? 0 : (uint16_t)(a.w[i] << n); return a; }
RT_INLINE XMM x_pslld(XMM a, uint64_t n) { XLOOP(4) a.d[i] = n > 31 ? 0 : a.d[i] << n; return a; }
RT_INLINE XMM x_psllq(XMM a, uint64_t n) { XLOOP(2) a.q[i] = n > 63 ? 0 : a.q[i] << n; return a; }
RT_INLINE XMM x_psrlw(XMM a, uint64_t n) { XLOOP(8) a.w[i] = n > 15 ? 0 : (uint16_t)(a.w[i] >> n); return a; }
RT_INLINE XMM x_psrld(XMM a, uint64_t n) { XLOOP(4) a.d[i] = n > 31 ? 0 : a.d[i] >> n; return a; }
RT_INLINE XMM x_psrlq(XMM a, uint64_t n) { XLOOP(2) a.q[i] = n > 63 ? 0 : a.q[i] >> n; return a; }
RT_INLINE XMM x_psraw(XMM a, uint64_t n) { if (n > 15) n = 15; XLOOP(8) a.sw[i] = (int16_t)(a.sw[i] >> n); return a; }
RT_INLINE XMM x_psrad(XMM a, uint64_t n) { if (n > 31) n = 31; XLOOP(4) a.sd[i] = a.sd[i] >> n; return a; }
RT_INLINE XMM x_pslldq(XMM a, uint64_t n) { XMM r; if (n > 16) n = 16; XLOOP(16) r.b[i] = i >= (int)n ? a.b[i - n] : 0; return r; }
RT_INLINE XMM x_psrldq(XMM a, uint64_t n) { XMM r; if (n > 16) n = 16; XLOOP(16) r.b[i] = i + (int)n < 16 ? a.b[i + n] : 0; return r; }
/* conversions */
RT_INLINE XMM x_cvtdq2ps(XMM b) { XMM r; XLOOP(4) r.f[i] = (float)b.sd[i]; return r; }
RT_INLINE XMM x_cvtdq2pd(XMM b) { XMM r; r.pd[0] = (double)b.sd[0]; r.pd[1] = (double)b.sd[1]; return r; }
RT_INLINE XMM x_cvttps2dq(XMM b) { XMM r; XLOOP(4) r.sd[i] = f32_to_i32_trunc(b.f[i]); return r; }
RT_INLINE XMM x_cvtps2dq(XMM b) { XMM r; XLOOP(4) r.sd[i] = f32_to_i32_rne(b.f[i]); return r; }
RT_INLINE XMM x_cvttpd2dq(XMM b) { XMM r; r.sd[0] = f64_to_i32_trunc(b.pd[0]); r.sd[1] = f64_to_i32_trunc(b.pd[1]); r.q[1] = 0; return r; }
RT_INLINE XMM x_cvtpd2dq(XMM b) { XMM r; r.sd[0] = f64_to_i32_rne(b.pd[0]); r.sd[1] = f64_to_i32_rne(b.pd[1]); r.q[1] = 0; return r; }
RT_INLINE XMM x_cvtps2pd(XMM b) { XMM r; r.pd[0] = f32_to_f64(b.f[0]); r.pd[1] = f32_to_f64(b.f[1]); return r; }
RT_INLINE XMM x_cvtpd2ps(XMM b) { XMM r; r.f[0] = f64_to_f32(b.pd[0]); r.f[1] = f64_to_f32(b.pd[1]); r.q[1] = 0; return r; }
RT_INLINE uint32_t x_movmskps(XMM b) { return (b.d[0] >> 31) | ((b.d[1] >> 31) << 1) | ((b.d[2] >> 31) << 2) | ((b.d[3] >> 31) << 3); }
RT_INLINE uint32_t x_movmskpd(XMM b) { return (uint32_t)(b.q[0] >> 63) | ((uint32_t)(b.q[1] >> 63) << 1); }
RT_INLINE uint32_t x_pmovmskb(XMM b) { uint32_t m = 0; XLOOP(16) m |= (uint32_t)(b.b[i] >> 7) << i; return m; }
RT_INLINE XMM x_zero(void) { XMM r; r.q[0] = 0; r.q[1] = 0; return r; }

/* ---- FMA3: a*b+c rounded once. mode bit 0: the product is negated; bit 1: c is subtracted.
 * NaN operands: the first NaN in the order a, b, c comes back quieted (also for infinity times zero plus a quiet
 * NaN, where ARM's own instruction would give the default NaN); an invalid operation gives the default NaN. */
RT_INLINE double f64_fma(double a, double b, double c, int mode) {
  if (__builtin_expect(f64_isnan(a) || f64_isnan(b) || f64_isnan(c), 0)) {
    if (f64_isnan(a)) return u2d(d2u(a) | F64_QNAN_BIT);
    if (f64_isnan(b)) return u2d(d2u(b) | F64_QNAN_BIT);
    return u2d(d2u(c) | F64_QNAN_BIT);
  }
  double r = __builtin_fma((mode & 1) ? -a : a, b, (mode & 2) ? -c : c);
  return f64_isnan(r) ? u2d(F64_DEFNAN) : r;
}
RT_INLINE float f32_fma(float a, float b, float c, int mode) {
  if (__builtin_expect(f32_isnan(a) || f32_isnan(b) || f32_isnan(c), 0)) {
    if (f32_isnan(a)) return u2f(f2u(a) | F32_QNAN_BIT);
    if (f32_isnan(b)) return u2f(f2u(b) | F32_QNAN_BIT);
    return u2f(f2u(c) | F32_QNAN_BIT);
  }
  float r = __builtin_fmaf((mode & 1) ? -a : a, b, (mode & 2) ? -c : c);
  return f32_isnan(r) ? u2f(F32_DEFNAN) : r;
}
RT_INLINE XMM x_fmapd(XMM a, XMM b, XMM c, int mode) { XMM r; XLOOP(2) r.pd[i] = f64_fma(a.pd[i], b.pd[i], c.pd[i], mode); return r; }
RT_INLINE XMM x_fmaps(XMM a, XMM b, XMM c, int mode) { XMM r; XLOOP(4) r.f[i] = f32_fma(a.f[i], b.f[i], c.f[i], mode); return r; }

/* ---- SSE4.1 dot products. With more than one NaN among the products, which one reaches which element of the
 * result is implementation dependent by the manual; here it is the first one in the order of the sum. ---- */
RT_INLINE XMM x_dpps(XMM a, XMM b, int imm) {
  float t[4];
  XLOOP(4) t[i] = (imm >> (4 + i)) & 1 ? f32_mul(a.f[i], b.f[i]) : 0.0f;
  float sum = f32_add(f32_add(t[0], t[1]), f32_add(t[2], t[3]));
  XMM r; XLOOP(4) r.f[i] = (imm >> i) & 1 ? sum : 0.0f;
  return r;
}
RT_INLINE XMM x_dppd(XMM a, XMM b, int imm) {
  double t0 = (imm >> 4) & 1 ? f64_mul(a.pd[0], b.pd[0]) : 0.0, t1 = (imm >> 5) & 1 ? f64_mul(a.pd[1], b.pd[1]) : 0.0;
  double sum = f64_add(t0, t1);
  XMM r; r.pd[0] = imm & 1 ? sum : 0.0; r.pd[1] = imm & 2 ? sum : 0.0;
  return r;
}

/* ---- vectors of up to 512 bits (AVX2, AVX-512): four 128-bit lanes; a write to a register clears what is above it ---- */
typedef union {
  XMM p[4];
  uint8_t b[64]; uint16_t w[32]; uint32_t d[16]; uint64_t q[8];
  int8_t sb[64]; int16_t sw[32]; int32_t sd[16]; int64_t sq[8];
  float f[16]; double pd[8];
} VEC;
RT_INLINE VEC v_zero(void) { VEC v; for (int i = 0; i < 8; i++) v.q[i] = 0; return v; }
RT_INLINE VEC v_get(CPU *c, int n) {
  VEC v;
  if (n < 16) { v.p[0] = c->x[n]; v.p[1] = c->xh[n]; v.p[2] = c->zh[n][0]; v.p[3] = c->zh[n][1]; }
  else { for (int i = 0; i < 4; i++) v.p[i] = c->zx[n - 16][i]; }
  return v;
}
RT_INLINE void v_set(CPU *c, int n, VEC v, int lanes) {
  for (int i = lanes; i < 4; i++) v.p[i] = x_zero();
  if (n < 16) { c->x[n] = v.p[0]; c->xh[n] = v.p[1]; c->zh[n][0] = v.p[2]; c->zh[n][1] = v.p[3]; }
  else { for (int i = 0; i < 4; i++) c->zx[n - 16][i] = v.p[i]; }
}
/* what a VEX-encoded write to xmm0..xmm15 does above bit 127 */
RT_INLINE void rt_zup(CPU *c, int n) { c->xh[n] = x_zero(); c->zh[n][0] = x_zero(); c->zh[n][1] = x_zero(); }
RT_INLINE VEC LDV(uint64_t a, int lanes) { VEC v = v_zero(); for (int i = 0; i < lanes; i++) v.p[i] = LDX(a + 16 * (uint64_t)i); return v; }
RT_INLINE void STV(uint64_t a, VEC v, int lanes) { for (int i = 0; i < lanes; i++) STX(a + 16 * (uint64_t)i, v.p[i]); }
RT_INLINE VEC v_x(XMM x) { VEC v = v_zero(); v.p[0] = x; return v; }
RT_INLINE VEC v_q(uint64_t x) { VEC v = v_zero(); v.q[0] = x; return v; }
RT_INLINE VEC v_bc8(uint8_t x) { VEC v; for (int i = 0; i < 64; i++) v.b[i] = x; return v; }
RT_INLINE VEC v_bc16(uint16_t x) { VEC v; for (int i = 0; i < 32; i++) v.w[i] = x; return v; }
RT_INLINE VEC v_bc32(uint32_t x) { VEC v; for (int i = 0; i < 16; i++) v.d[i] = x; return v; }
RT_INLINE VEC v_bc64(uint64_t x) { VEC v; for (int i = 0; i < 8; i++) v.q[i] = x; return v; }
RT_INLINE VEC v_bc128(XMM x) { VEC v; for (int i = 0; i < 4; i++) v.p[i] = x; return v; }
RT_INLINE VEC v_bc256(VEC x) { x.p[2] = x.p[0]; x.p[3] = x.p[1]; return x; }
RT_INLINE uint64_t v_elem(const VEC *v, int esz, int i) { return esz == 1 ? v->b[i] : esz == 2 ? v->w[i] : esz == 4 ? v->d[i] : v->q[i]; }
RT_INLINE void v_put(VEC *v, int esz, int i, uint64_t x) { if (esz == 1) v->b[i] = (uint8_t)x; else if (esz == 2) v->w[i] = (uint16_t)x; else if (esz == 4) v->d[i] = (uint32_t)x; else v->q[i] = x; }
RT_INLINE int v_top(const VEC *v, int esz, int i) { return (int)((v_elem(v, esz, i) >> (8 * esz - 1)) & 1); }
/* AVX-512 write mask: elements whose bit in k is clear keep the old value, or become zero */
RT_INLINE VEC v_mask(VEC r, VEC old, uint64_t k, int esz, int zero) {
  for (int i = 0; i < 64 / esz; i++) if (!((k >> i) & 1)) v_put(&r, esz, i, zero ? 0 : v_elem(&old, esz, i));
  return r;
}
/* pmovzx / pmovsx: n elements of ssz bytes become elements of dsz bytes */
RT_INLINE VEC v_widen(VEC a, int ssz, int dsz, int sign, int n) {
  VEC r = v_zero();
  for (int i = 0; i < n; i++) {
    uint64_t x = v_elem(&a, ssz, i);
    if (sign && ssz < 8 && ((x >> (8 * ssz - 1)) & 1)) x |= ~0ull << (8 * ssz);
    v_put(&r, dsz, i, x);
  }
  return r;
}
/* blends: bit i of m picks element i of b */
RT_INLINE VEC v_blend(VEC a, VEC b, uint64_t m, int esz, int n) { for (int i = 0; i < n; i++) if ((m >> i) & 1) v_put(&a, esz, i, v_elem(&b, esz, i)); return a; }
RT_INLINE VEC v_blendv(VEC a, VEC b, VEC m, int esz, int n) { for (int i = 0; i < n; i++) if (v_top(&m, esz, i)) v_put(&a, esz, i, v_elem(&b, esz, i)); return a; }
/* permutes */
RT_INLINE VEC v_perm2x128(VEC a, VEC b, int imm) {
  VEC r = v_zero();
  for (int l = 0; l < 2; l++) { int s = (imm >> (4 * l)) & 15; if (!(s & 8)) r.p[l] = (s & 2) ? b.p[s & 1] : a.p[s & 1]; }
  return r;
}
RT_INLINE VEC v_permvar(VEC idx, VEC src, int esz, int n) { VEC r = v_zero(); for (int i = 0; i < n; i++) v_put(&r, esz, i, v_elem(&src, esz, (int)(v_elem(&idx, esz, i) & (uint64_t)(n - 1)))); return r; }
RT_INLINE VEC v_permq_imm(VEC src, int imm, int lanes) { VEC r = v_zero(); for (int i = 0; i < 2 * lanes; i++) r.q[i] = src.q[(i & ~3) + ((imm >> (2 * (i & 3))) & 3)]; return r; }
RT_INLINE VEC v_permilps(VEC a, VEC ctl, int lanes) { VEC r = v_zero(); for (int i = 0; i < 4 * lanes; i++) r.d[i] = a.d[(i & ~3) + (ctl.d[i] & 3)]; return r; }
RT_INLINE VEC v_permilpd(VEC a, VEC ctl, int lanes) { VEC r = v_zero(); for (int i = 0; i < 2 * lanes; i++) r.q[i] = a.q[(i & ~1) + ((ctl.q[i] >> 1) & 1)]; return r; }
RT_INLINE VEC v_permilpd_imm(VEC a, int imm, int lanes) { VEC r = v_zero(); for (int i = 0; i < 2 * lanes; i++) r.q[i] = a.q[(i & ~1) + ((imm >> i) & 1)]; return r; }
/* comparisons into a mask register */
RT_INLINE uint64_t v_cmpps_k(VEC a, VEC b, int pred, int n) { uint64_t k = 0; for (int i = 0; i < n; i++) if (f32_cmp(a.f[i], b.f[i], pred)) k |= 1ull << i; return k; }
RT_INLINE uint64_t v_cmppd_k(VEC a, VEC b, int pred, int n) { uint64_t k = 0; for (int i = 0; i < n; i++) if (f64_cmp(a.pd[i], b.pd[i], pred)) k |= 1ull << i; return k; }
RT_INLINE uint64_t v_pcmp_k(VEC a, VEC b, int pred, int esz, int sign, int n) {
  uint64_t k = 0;
  for (int i = 0; i < n; i++) {
    uint64_t x = v_elem(&a, esz, i), y = v_elem(&b, esz, i);
    if (sign) { uint64_t bias = 1ull << (8 * esz - 1); x ^= bias; y ^= bias; }
    int lt = x < y, eq = x == y, t;
    switch (pred & 7) { case 0: t = eq; break; case 1: t = lt; break; case 2: t = lt || eq; break; case 3: t = 0; break;
                        case 4: t = !eq; break; case 5: t = !lt; break; case 6: t = !lt && !eq; break; default: t = 1; break; }
    if (t) k |= 1ull << i;
  }
  return k;
}
/* masked loads and stores, gathers: memory is touched only for the selected elements */
RT_INLINE uint64_t v_ldelem(uint64_t a, int esz) { return esz == 4 ? (uint64_t)LD32(a) : LD64(a); }
RT_INLINE VEC v_maskload(uint64_t a, VEC m, int esz, int n) { VEC r = v_zero(); for (int i = 0; i < n; i++) if (v_top(&m, esz, i)) v_put(&r, esz, i, v_ldelem(a + (uint64_t)(i * esz), esz)); return r; }
RT_INLINE void v_maskstore(uint64_t a, VEC m, VEC v, int esz, int n) {
  for (int i = 0; i < n; i++) if (v_top(&m, esz, i)) { if (esz == 4) ST32(a + (uint64_t)(i * 4), v.d[i]); else ST64(a + (uint64_t)(i * 8), v.q[i]); }
}
RT_INLINE int64_t v_index(const VEC *idx, int isz, int i) { return isz == 4 ? (int64_t)idx->sd[i] : idx->sq[i]; }
/* VEX gather: the mask is a vector (top bit of each element) */
RT_INLINE VEC v_gather(VEC old, uint64_t base, VEC idx, int scale, VEC m, int isz, int esz, int n) {
  VEC r = v_zero();
  for (int i = 0; i < n; i++) v_put(&r, esz, i, v_top(&m, esz, i) ? v_ldelem(base + (uint64_t)(v_index(&idx, isz, i) * scale), esz) : v_elem(&old, esz, i));
  return r;
}
/* EVEX gather: the mask is a k register */
RT_INLINE VEC v_gather_k(VEC old, uint64_t base, VEC idx, int scale, uint64_t k, int isz, int esz, int n) {
  VEC r = v_zero();
  for (int i = 0; i < n; i++) v_put(&r, esz, i, (k >> i) & 1 ? v_ldelem(base + (uint64_t)(v_index(&idx, isz, i) * scale), esz) : v_elem(&old, esz, i));
  return r;
}
#define V_LANES(r, n, expr) do { for (int l_ = 0; l_ < (n); l_++) (r).p[l_] = (expr); } while (0)

/* ---- SSE4.2 string compares (pcmpistri, pcmpistrm, pcmpestri, pcmpestrm).
 * a is the first operand, b the second; la and lb are the lengths in elements, or -1 to stop at the first zero.
 * Returns the result mask ("IntRes2"); *fl gets cf (bit 0), zf (1), sf (2), of (3). */
RT_INLINE int rt_pcmplen(int64_t v, int imm) { int n = (imm & 1) ? 8 : 16; if (v < 0) v = -v; return v > n || v < 0 ? n : (int)v; }
RT_INLINE uint32_t rt_pcmpstr(XMM a, XMM b, int la, int lb, int imm, uint32_t *fl) {
  int wide = imm & 1, n = wide ? 8 : 16;
  int32_t ea[16], eb[16];
  for (int i = 0; i < n; i++) {
    if (wide) { ea[i] = (imm & 2) ? (int32_t)a.sw[i] : (int32_t)a.w[i]; eb[i] = (imm & 2) ? (int32_t)b.sw[i] : (int32_t)b.w[i]; }
    else { ea[i] = (imm & 2) ? (int32_t)a.sb[i] : (int32_t)a.b[i]; eb[i] = (imm & 2) ? (int32_t)b.sb[i] : (int32_t)b.b[i]; }
  }
  if (la < 0) { for (la = 0; la < n && ea[la]; la++) {} }
  if (lb < 0) { for (lb = 0; lb < n && eb[lb]; lb++) {} }
  uint32_t r = 0;
  switch ((imm >> 2) & 3) {
    case 0:                                             /* equal any: is b[i] one of the elements of a */
      for (int i = 0; i < lb; i++) for (int j = 0; j < la; j++) if (ea[j] == eb[i]) { r |= 1u << i; break; }
      break;
    case 1:                                             /* ranges: is b[i] inside one of the pairs of a */
      for (int i = 0; i < lb; i++) for (int j = 0; j + 1 < la; j += 2) if (eb[i] >= ea[j] && eb[i] <= ea[j + 1]) { r |= 1u << i; break; }
      break;
    case 2:                                             /* equal each: same position; past both ends counts as equal */
      for (int i = 0; i < n; i++) {
        int va = i < la, vb = i < lb;
        if ((va && vb) ? (ea[i] == eb[i]) : (!va && !vb)) r |= 1u << i;
      }
      break;
    default:                                            /* equal ordered: does a start at b[i] */
      for (int i = 0; i < n; i++) {
        int ok = 1;
        for (int j = 0; j < n - i && ok; j++) {
          if (j >= la) break;                           /* the rest of a is past its end: matches */
          if (i + j >= lb || ea[j] != eb[i + j]) ok = 0;
        }
        if (ok) r |= 1u << i;
      }
      break;
  }
  uint32_t all = n == 16 ? 0xFFFFu : 0xFFu;
  if ((imm & 0x30) == 0x10) r ^= all;
  else if ((imm & 0x30) == 0x30) r ^= lb >= n ? all : ((1u << lb) - 1);
  *fl = (r != 0) | ((uint32_t)(lb < n) << 1) | ((uint32_t)(la < n) << 2) | ((r & 1) << 3);
  return r;
}
RT_INLINE uint32_t rt_pcmpidx(uint32_t r, int imm) {
  if (!r) return (imm & 1) ? 8 : 16;
  return (imm & 0x40) ? 31u - (uint32_t)__builtin_clz(r) : (uint32_t)__builtin_ctz(r);
}
RT_INLINE XMM rt_pcmpmask(uint32_t r, int imm) {
  XMM m; m.q[0] = 0; m.q[1] = 0;
  if (!(imm & 0x40)) { m.q[0] = r; return m; }
  if (imm & 1) { XLOOP(8) m.w[i] = (r >> i) & 1 ? 0xFFFF : 0; } else { XLOOP(16) m.b[i] = (r >> i) & 1 ? 0xFF : 0; }
  return m;
}

#endif

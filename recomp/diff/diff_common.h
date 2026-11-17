/* Bit-for-bit comparison of the ORIGINAL machine code with the RECOMPILED code, function by function.
 *
 *   diff_native  (x86-64 only) maps the Windows executable and runs each original function directly on the
 *                processor, from a generated starting state; it records what the function left behind.
 *   diff_replay  (any processor; the recompiled code linked in) builds the same starting state from the same
 *                seed, runs the recompiled function and compares every bit with the record.
 *
 * A starting state is: the 16 general registers, the 16 XMM registers, a stack, six data buffers, a thread
 * block - all at fixed addresses, so that pointers have the same value on both machines - plus the image
 * itself, freshly restored. What is compared after the function returns: the 16 general registers, the 16 XMM
 * registers (all 128 bits), every byte of the buffers, of the thread block and of the caller's part of the
 * stack, and every page of the image the function wrote to. Arithmetic flags are not compared (they are not
 * part of a function's result in the Windows x64 calling convention), nor is the stack below the returned
 * stack pointer (dead memory).
 *
 * A function that does not return normally from that state (invalid memory access, division error, call into
 * the operating system, ...) must not return normally in the recompiled form either; its state is not compared.
 *
 * One difference is inherent in static recompilation and is counted on its own line: recompiled code keeps
 * return addresses on the C stack. When a function overwrites the return address on its own stack (which no
 * correct program does), the original jumps to the overwritten address and dies there, while the recompiled
 * code still returns to its caller.
 */
#ifndef RECOMP_DIFF_COMMON_H
#define RECOMP_DIFF_COMMON_H
#include <stdint.h>
#include <string.h>

#define D_ARENA     0x2000000000ull        /* everything the test owns lives from here on */
#define D_STACK     (D_ARENA + 0x100000)   /* 64 KiB; unmapped pages on both sides */
#define D_STACK_SZ  0x10000ull
#define D_ENTRY_RSP (D_STACK + 0xC000 - 8) /* stack pointer at the function's first instruction */
#define D_NBUF      6
#define D_BUF(i)    (D_ARENA + 0x200000 + (uint64_t)(i) * 0x20000)
#define D_BUF_SZ    0x4000ull              /* 16 KiB each, 112 KiB apart from the next */
#define D_TEB       (D_ARENA + 0x400000)
#define D_TEB_SZ    0x2000ull
#define D_RET       (D_ARENA + 0x800000)   /* the return address the function is given */

enum { D_OK = 0, D_FAULT = 1, D_TIMEOUT = 2, D_IMPORT = 3, D_TRAP = 4, D_BADCALL = 5, D_UNTRANSLATED = 6, D_TOOMUCH = 7, D_NKINDS = 8 };
static const char *const d_kind_name[D_NKINDS] = {"returned", "invalid memory access", "time limit", "call into the operating system",
                                                  "processor trap (division, int3, ud2)", "call or jump to a non-function", "instruction not translated", "wrote to too many pages"};

typedef struct DState {
  uint64_t r[16];
  uint64_t x[16][2];
} DState;

typedef struct DRecord {        /* 96 bytes */
  uint64_t addr;
  uint32_t seed;
  uint8_t outcome;
  uint8_t at_ret;               /* the original stopped at a `ret` instruction: the return address on the stack had been overwritten */
  uint8_t pad[2];
  uint16_t gpr[16];             /* 16-bit digest of each general register after the call */
  uint16_t xmm[16];             /* 16-bit digest of each XMM register */
  uint64_t hmem;                /* digest of all compared memory */
  uint32_t dirty_pages, pad2;
} DRecord;
typedef struct DHeader { char magic[8]; uint64_t image_digest; uint32_t seeds, nfuncs; uint64_t nrecords; } DHeader;
#define D_MAGIC "RDIFF03"

static inline uint64_t d_mix(uint64_t h, uint64_t w) {
  h = (h ^ w) * 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 29);
}
static inline uint64_t d_hash(uint64_t h, const void *p, uint64_t n) {     /* n is a multiple of 8 */
  const unsigned char *b = (const unsigned char *)p;
  for (uint64_t i = 0; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, b + i, 8); h = d_mix(h, w); }
  return h;
}
static inline uint16_t d_fold(uint64_t v) { v = d_mix(0x1234567, v); return (uint16_t)(v ^ (v >> 16) ^ (v >> 32) ^ (v >> 48)); }

typedef struct { uint64_t s; } DRng;
static inline uint64_t d_next(DRng *g) {            /* splitmix64 */
  uint64_t z = (g->s += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}
/* a pointer into the middle of one of the buffers, 16-byte aligned */
static inline uint64_t d_ptr(DRng *g) {
  uint64_t v = d_next(g);
  return D_BUF(v % D_NBUF) + 0x1000 + ((v >> 8) % 0x2000 & ~15ull);
}
static inline uint64_t d_value(DRng *g, int ptr_weight) {       /* ptr_weight: chance of a pointer, in sixteenths */
  uint64_t v = d_next(g);
  unsigned k = (unsigned)(v & 15);
  static const double dv[8] = {0.0, 1.0, -1.0, 0.5, 3.141592653589793, 1e10, -2.5e-3, 123456.789};
  static const float fv[8] = {0.0f, 1.0f, -1.0f, 0.5f, 3.1415927f, 1e10f, -2.5e-3f, 123456.79f};
  if ((int)k < ptr_weight) return d_ptr(g);
  switch ((v >> 4) & 7) {
    case 0: return 0;
    case 1: return (v >> 8) & 0xFF;                               /* small number */
    case 2: return (v >> 8) & 0xFFFF;
    case 3: return (uint64_t)-(int64_t)((v >> 8) & 0xFF);         /* small negative */
    case 4: { uint64_t w; memcpy(&w, &dv[(v >> 8) & 7], 8); return w; }
    case 5: { uint32_t a, b; memcpy(&a, &fv[(v >> 8) & 7], 4); memcpy(&b, &fv[(v >> 11) & 7], 4); return a | (uint64_t)b << 32; }
    case 6: return (uint32_t)(v >> 8);
    default: return d_next(g);                                    /* any 64 bits */
  }
}
/* Fills registers and memory for one test. Memory must be mapped already. */
static inline void d_make_input(uint64_t addr, uint32_t seed, DState *st) {
  DRng g = {addr * 0x100000001B3ull ^ ((uint64_t)seed << 32 | seed)};
  int style = (int)(seed % 4);                 /* 0: pointer-rich, 1: mixed, 2: mostly zeros, 3: mostly numbers */
  int mw = style == 0 ? 8 : style == 1 ? 4 : style == 2 ? 1 : 2;
  for (int i = 0; i < D_NBUF; i++) {
    uint64_t *p = (uint64_t *)D_BUF(i);
    for (unsigned k = 0; k < D_BUF_SZ / 8; k++) p[k] = style == 2 && (d_next(&g) & 3) ? 0 : d_value(&g, mw);
  }
  uint64_t *teb = (uint64_t *)D_TEB;
  for (unsigned k = 0; k < D_TEB_SZ / 8; k++) teb[k] = d_value(&g, 6);
  teb[1] = D_STACK + D_STACK_SZ; teb[2] = D_STACK;      /* stack base and limit */
  teb[6] = D_TEB;                                       /* the block's own address */
  teb[11] = D_BUF(5) + 0x1000;                          /* thread-local storage: an array of pointers */
  for (int k = 0; k < 64; k++) ((uint64_t *)(D_BUF(5) + 0x1000))[k] = D_BUF(k % 5) + 0x800;
  memset((void *)D_STACK, 0, (size_t)(D_ENTRY_RSP - D_STACK));
  uint64_t *sp = (uint64_t *)D_ENTRY_RSP;
  sp[0] = D_RET;
  for (unsigned k = 1; k < (D_STACK + D_STACK_SZ - D_ENTRY_RSP) / 8; k++) sp[k] = d_value(&g, 5);
  for (int i = 0; i < 16; i++) st->r[i] = d_value(&g, i == 1 || i == 2 || i == 8 || i == 9 ? (style == 3 ? 6 : 13) : 5);
  st->r[4] = D_ENTRY_RSP;
  for (int i = 0; i < 16; i++) {
    st->x[i][0] = d_value(&g, 0);
    st->x[i][1] = d_next(&g) & 1 ? 0 : d_value(&g, 0);
  }
}
/* digest of the compared memory outside the image */
static inline uint64_t d_hash_memory(void) {
  uint64_t h = 0x243F6A8885A308D3ull;
  for (int i = 0; i < D_NBUF; i++) h = d_hash(h, (void *)D_BUF(i), D_BUF_SZ);
  h = d_hash(h, (void *)D_TEB, D_TEB_SZ);
  return d_hash(h, (void *)(D_ENTRY_RSP + 8), D_STACK + D_STACK_SZ - (D_ENTRY_RSP + 8));
}
#endif

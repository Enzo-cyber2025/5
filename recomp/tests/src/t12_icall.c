/* calls through function pointers from several threads at once.
 * The recompiled program finds the target of such a call in a small cache keyed by the function's address.
 * Each thread here keeps calling functions whose addresses land in the same cache slot as another thread's,
 * so the slot changes hands all the time. Every function answers its own number; a call that reaches any
 * other function is counted as wrong. (The original program has no such cache: it prints wrong=0 too.) */
#include "mini.h"

#define NF 4096
#define THREADS 4
#define ROUNDS 1000000

typedef uint32_t (*fn_t)(uint32_t);
/* 4096 functions fn_00000 ... fn_07777: the name carries the function's number in octal. That many, because
 * the cache has 4096 slots and neighbouring functions never share one. */
#define L1(X, p) X(p##0) X(p##1) X(p##2) X(p##3) X(p##4) X(p##5) X(p##6) X(p##7)
#define L2(X, p) L1(X, p##0) L1(X, p##1) L1(X, p##2) L1(X, p##3) L1(X, p##4) L1(X, p##5) L1(X, p##6) L1(X, p##7)
#define L3(X, p) L2(X, p##0) L2(X, p##1) L2(X, p##2) L2(X, p##3) L2(X, p##4) L2(X, p##5) L2(X, p##6) L2(X, p##7)
/* What function number n answers for x. The steps taken depend on the bits of n, so the functions differ in
 * length and their addresses are not evenly spaced (evenly spaced addresses never share a cache slot). */
#define STEPS(x, n) \
  if ((n) & 1) x = (x << 3 | x >> 29) ^ 0x1111u; \
  if ((n) & 2) x = x * 0x9E3779B1u + 7; \
  if ((n) & 4) { x ^= x >> 7; x += 0x12345u; } \
  if ((n) & 8) x = ~x + (x << 5); \
  if ((n) & 16) { x ^= 0xDEADBEEFu; x *= 5; } \
  if ((n) & 32) x -= x >> 11; \
  x += (uint32_t)(n) * 2654435761u;
#define L4(X, p) L3(X, p##0) L3(X, p##1) L3(X, p##2) L3(X, p##3) L3(X, p##4) L3(X, p##5) L3(X, p##6) L3(X, p##7)
#define F1(n) static __attribute__((noinline)) uint32_t fn_##n(uint32_t x) { STEPS(x, n) return x; }
static __attribute__((noinline)) uint32_t expected(uint32_t x, uint32_t n) { STEPS(x, n) return x; }
#define P1(n) fn_##n,
L4(F1, 0)
static fn_t volatile table[NF] = { L4(P1, 0) };

/* the same slot number the runtime's lookup uses (rt_find in rt.c); only used to pick which functions to call */
static unsigned slot_of(fn_t f) { return (unsigned)(((uint64_t)(uintptr_t)f * 0x9E3779B97F4A7C15ull) >> 52) & 4095; }

static int group[NF], ngroup;          /* functions that share a slot with at least one other, group members adjacent */
static volatile long wrong, calls;

static uint32_t worker(void *arg) {
  int id = (int)(intptr_t)arg;
  long bad = 0, n = 0;
  uint64_t s = 77 + (uint64_t)id;
  for (int r = 0; r < ROUNDS; r++) {
    /* all threads stay on the same pair of functions for a while (they run at about the same pace), half of
     * them on one function and half on the other: two functions, one slot */
    int g = ((r >> 13) % (ngroup / 2)) * 2;
    int k = group[g + ((id + (int)(rng_next(&s) & 1)) & 1)];
    for (int j = 0; j < 4; j++) {
      uint32_t x = (uint32_t)r + (uint32_t)j;
      if (table[k](x) != expected(x, (uint32_t)k)) bad++;
      n++;
    }
  }
  __sync_fetch_and_add(&wrong, bad);
  __sync_fetch_and_add(&calls, n);
  return 0;
}

int test_main(void) {
  /* pairs of functions in the same slot */
  static int first[4096];
  for (int i = 0; i < 4096; i++) first[i] = -1;
  for (int i = 0; i < NF; i++) {
    unsigned h = slot_of(table[i]);
    if (first[h] < 0) first[h] = i;
    else if (first[h] != NF) { group[ngroup++] = first[h]; group[ngroup++] = i; first[h] = NF; }
  }
  if (ngroup < 2) { group[0] = 0; group[1] = 1; ngroup = 2; }
  void *th[THREADS];
  for (int i = 0; i < THREADS; i++) th[i] = CreateThread(0, 0, worker, (void *)(intptr_t)i, 0, 0);
  for (int i = 0; i < THREADS; i++) { WaitForSingleObject(th[i], 0xFFFFFFFFu); CloseHandle(th[i]); }
  uint32_t sum = 0;
  for (int i = 0; i < NF; i++) sum = sum * 31 + table[i]((uint32_t)i);
  pf("calls=%d wrong=%d sum=%08x pairs=%s\n", (int)calls, (int)wrong, sum, ngroup >= 8 ? "enough" : "few");
  return 0;
}

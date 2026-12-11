/* threads and atomics: LOCK-prefixed instructions, compare-and-swap, critical sections, TLS */
#include "mini.h"

#define THREADS 4
#define ITERS 50000
static volatile long atomic_counter;
static volatile long cas_counter;
static volatile long long atomic64;
static volatile unsigned or_bits, and_bits = 0xFFFFFFFFu;
static long plain_counter, cs_counter;
static uint8_t cs[64];
static uint64_t per_thread[THREADS];
static uint32_t tls_slot;
static volatile long spin;

static uint32_t worker(void *arg) {
  int id = (int)(intptr_t)arg;
  uint64_t local = (uint64_t)id + 1, s = 1000 + (uint64_t)id;
  TlsSetValue(tls_slot, (void *)(intptr_t)(id * 1000 + 7));
  for (int i = 0; i < ITERS; i++) {
    __sync_fetch_and_add(&atomic_counter, 1);
    __sync_fetch_and_add(&atomic64, (long long)(i & 3) + 1);
    long old;
    do { old = cas_counter; } while (!__sync_bool_compare_and_swap(&cas_counter, old, old + 2));
    __sync_fetch_and_or(&or_bits, 1u << ((id * 8 + (i & 7)) & 31));
    __sync_fetch_and_and(&and_bits, ~(1u << ((id * 4 + (i & 3)) & 31)));
    while (__sync_lock_test_and_set(&spin, 1)) {}
    plain_counter += 3;
    __sync_lock_release(&spin);
    if ((i & 15) == 0) { EnterCriticalSection(cs); EnterCriticalSection(cs); cs_counter += 1; LeaveCriticalSection(cs); LeaveCriticalSection(cs); }
    local = local * 6364136223846793005ull + rng_next(&s);
  }
  per_thread[id] = local ^ (uint64_t)(intptr_t)TlsGetValue(tls_slot);
  return (uint32_t)id + 100;
}

int test_main(void) {
  void *th[THREADS];
  InitializeCriticalSection(cs);
  tls_slot = TlsAlloc();
  TlsSetValue(tls_slot, (void *)(intptr_t)424242);
  for (int i = 0; i < THREADS; i++) th[i] = CreateThread(0, 0, worker, (void *)(intptr_t)i, 0, 0);
  for (int i = 0; i < THREADS; i++) { WaitForSingleObject(th[i], 0xFFFFFFFFu); CloseHandle(th[i]); }
  DeleteCriticalSection(cs);
  pf("atomic=%d cas=%d atomic64=%lld plain=%d cs=%d or=%08x and=%08x tls_main=%d\n", (int)atomic_counter, (int)cas_counter, atomic64, (int)plain_counter, (int)cs_counter, or_bits, and_bits, (int)(intptr_t)TlsGetValue(tls_slot));
  for (int i = 0; i < THREADS; i++) pf("thread %d -> %016llx\n", i, per_thread[i]);
  return 0;
}

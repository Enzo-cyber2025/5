/* deep call chains, big stack frames, memory obtained from VirtualAlloc */
#include "mini.h"

static NOINLINE uint32_t ack(uint32_t m, uint32_t n) { return m == 0 ? n + 1 : n == 0 ? ack(m - 1, 1) : ack(m - 1, ack(m, n - 1)); }
static NOINLINE uint64_t fib(unsigned n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static int queens(int n, int row, uint32_t cols, uint32_t d1, uint32_t d2) {
  if (row == n) return 1;
  int c = 0;
  for (uint32_t free = ~(cols | d1 | d2) & ((1u << n) - 1); free; free &= free - 1) {
    uint32_t bit = free & (0 - free);
    c += queens(n, row + 1, cols | bit, (d1 | bit) << 1, (d2 | bit) >> 1);
  }
  return c;
}
static uint64_t hanoi_moves, hanoi_sig;
static void hanoi(int n, int from, int to, int via) {
  if (!n) return;
  hanoi(n - 1, from, via, to);
  hanoi_moves++; hanoi_sig = hanoi_sig * 7 + (uint64_t)(from * 3 + to);
  hanoi(n - 1, via, to, from);
}
static int is_even(unsigned n);
static NOINLINE int is_odd(unsigned n) { return n == 0 ? 0 : is_even(n - 1); }
static NOINLINE int is_even(unsigned n) { return n == 0 ? 1 : is_odd(n - 1); }

typedef struct Tree { struct Tree *l, *r; uint32_t key, count; } Tree;
static uint8_t *arena; static size_t arena_used;
static void *bump(size_t n) { void *p = arena + arena_used; arena_used += (n + 15) & ~(size_t)15; return p; }
static Tree *insert(Tree *t, uint32_t key) {
  if (!t) { t = bump(sizeof *t); t->l = t->r = 0; t->key = key; t->count = 1; return t; }
  if (key < t->key) t->l = insert(t->l, key); else if (key > t->key) t->r = insert(t->r, key); else t->count++;
  return t;
}
static int depth(const Tree *t) { if (!t) return 0; int a = depth(t->l), b = depth(t->r); return 1 + (a > b ? a : b); }
static void walk(const Tree *t, uint64_t *h, uint32_t *n) { if (!t) return; walk(t->l, h, n); *h = *h * 1000003ull + t->key + t->count; (*n)++; walk(t->r, h, n); }

static NOINLINE uint64_t big_frame(int depth_left, uint64_t seed) {
  volatile uint8_t buf[20000];                       /* forces a stack probe (__chkstk) */
  for (int i = 0; i < 20000; i += 97) buf[i] = (uint8_t)(seed + (uint64_t)i);
  uint64_t h = 0;
  for (int i = 0; i < 20000; i += 97) h = h * 31 + buf[i];
  return depth_left ? h ^ big_frame(depth_left - 1, h) : h;
}
static void permute(char *s, int k, int n, uint64_t *h, uint32_t *cnt) {
  if (k == n) { for (int i = 0; i < n; i++) *h = *h * 131 + (uint8_t)s[i]; (*cnt)++; return; }
  for (int i = k; i < n; i++) { char t = s[k]; s[k] = s[i]; s[i] = t; permute(s, k + 1, n, h, cnt); t = s[k]; s[k] = s[i]; s[i] = t; }
}

int test_main(void) {
  pf("ack(2,3)=%u ack(3,5)=%u ack(3,7)=%u\n", ack(2, 3), ack(3, 5), ack(3, 7));
  pf("fib(27)=%llu\n", fib(27));
  for (int n = 4; n <= 9; n++) pf("queens(%d)=%d ", n, queens(n, 0, 0, 0, 0));
  pf("\n");
  hanoi(16, 0, 2, 1);
  pf("hanoi moves=%llu sig=%016llx\n", hanoi_moves, hanoi_sig);
  pf("parity %d %d %d\n", is_even(20000), is_odd(20001), is_even(33333));
  arena = VirtualAlloc(0, 4u << 20, 0x3000, 4);
  Tree *root = 0;
  uint64_t s = 11;
  for (int i = 0; i < 40000; i++) root = insert(root, (uint32_t)(rng_next(&s) % 30000));
  uint64_t h = 0; uint32_t nodes = 0;
  walk(root, &h, &nodes);
  pf("tree nodes=%u depth=%d hash=%016llx arena=%u zero=%d\n", nodes, depth(root), h, (unsigned)arena_used, arena[(4u << 20) - 1]);
  VirtualFree(arena, 0, 0x8000);
  pf("big frames=%016llx\n", big_frame(12, 0x1234));
  char p[] = "abcdefgh"; uint64_t ph = 0; uint32_t pc = 0;
  permute(p, 0, 8, &ph, &pc);
  pf("permutations=%u hash=%016llx\n", pc, ph);
  return 0;
}

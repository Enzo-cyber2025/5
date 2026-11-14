/* function pointers, structs, heap memory: sorting with comparators, searching, linked lists */
#include "mini.h"

typedef struct Rec { uint32_t key; int16_t grade; uint8_t tag; char name[9]; double weight; } Rec;
typedef int (*cmp_fn)(const void *, const void *);

static int by_key(const void *a, const void *b) { const Rec *x = a, *y = b; return x->key < y->key ? -1 : x->key > y->key; }
static int by_grade_desc(const void *a, const void *b) { const Rec *x = a, *y = b; return y->grade != x->grade ? y->grade - x->grade : by_key(a, b); }
static int by_name(const void *a, const void *b) { const Rec *x = a, *y = b; int c = memcmp(x->name, y->name, 8); return c ? c : by_key(a, b); }
static int by_weight(const void *a, const void *b) { const Rec *x = a, *y = b; return x->weight < y->weight ? -1 : x->weight > y->weight ? 1 : by_key(a, b); }
static int by_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

static void swap_bytes(uint8_t *a, uint8_t *b, size_t n) { while (n--) { uint8_t t = *a; *a++ = *b; *b++ = t; } }
static NOINLINE void quick(uint8_t *base, size_t n, size_t sz, cmp_fn cmp) {
  while (n > 12) {
    uint8_t *mid = base + (n / 2) * sz, *last = base + (n - 1) * sz;
    if (cmp(mid, base) < 0) swap_bytes(mid, base, sz);
    if (cmp(last, base) < 0) swap_bytes(last, base, sz);
    if (cmp(last, mid) < 0) swap_bytes(last, mid, sz);
    swap_bytes(mid, last - sz, sz);
    uint8_t *piv = last - sz;
    size_t i = 0, j = n - 2;
    for (;;) {
      while (cmp(base + (++i) * sz, piv) < 0) {}
      while (cmp(base + (--j) * sz, piv) > 0) {}
      if (i >= j) break;
      swap_bytes(base + i * sz, base + j * sz, sz);
    }
    swap_bytes(base + i * sz, piv, sz);
    if (i < n - i - 1) { quick(base, i, sz, cmp); base += (i + 1) * sz; n -= i + 1; }
    else { quick(base + (i + 1) * sz, n - i - 1, sz, cmp); n = i; }
  }
  for (size_t i = 1; i < n; i++)
    for (size_t j = i; j > 0 && cmp(base + j * sz, base + (j - 1) * sz) < 0; j--) swap_bytes(base + j * sz, base + (j - 1) * sz, sz);
}
static NOINLINE int bsearch_u64(const uint64_t *a, int n, uint64_t k) {
  int lo = 0, hi = n - 1;
  while (lo <= hi) { int m = (lo + hi) >> 1; if (a[m] == k) return m; if (a[m] < k) lo = m + 1; else hi = m - 1; }
  return -1 - lo;
}
typedef struct Node { struct Node *next; uint32_t v; } Node;
static NOINLINE Node *reverse(Node *h) { Node *p = 0; while (h) { Node *n = h->next; h->next = p; p = h; h = n; } return p; }

static uint64_t checksum(const Rec *r, int n) {
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < n; i++) { uint64_t wb; memcpy(&wb, &r[i].weight, 8); h = (h ^ r[i].key ^ ((uint64_t)(uint16_t)r[i].grade << 32) ^ r[i].tag ^ wb) * 1099511628211ull; }
  return h;
}

int test_main(void) {
  enum { N = 3000 };
  void *heap = GetProcessHeap();
  Rec *r = HeapAlloc(heap, 8, sizeof(Rec) * N);
  uint64_t *u = HeapAlloc(heap, 0, sizeof(uint64_t) * N);
  uint64_t s = 7;
  for (int i = 0; i < N; i++) {
    uint64_t v = rng_next(&s);
    r[i].key = (uint32_t)v; r[i].grade = (int16_t)((v >> 32) % 201) - 100; r[i].tag = (uint8_t)(v >> 48);
    for (int k = 0; k < 8; k++) r[i].name[k] = (char)('a' + ((v >> (5 * k)) % 26));
    r[i].name[8] = 0;
    r[i].weight = (double)(int64_t)(v >> 40) / 64.0 - 1000.0;
    u[i] = rng_next(&s) >> 20;
  }
  static const struct { const char *label; cmp_fn fn; } orders[] = {{"key", by_key}, {"grade", by_grade_desc}, {"name", by_name}, {"weight", by_weight}};
  for (int o = 0; o < 4; o++) {
    quick((uint8_t *)r, N, sizeof(Rec), orders[o].fn);
    int sorted = 1;
    for (int i = 1; i < N; i++) if (orders[o].fn(&r[i - 1], &r[i]) > 0) sorted = 0;
    pf("%s sorted=%d sum=%016llx first=%s/%u/%d last=%s/%u/%d\n", orders[o].label, sorted, checksum(r, N), r[0].name, r[0].key, r[0].grade, r[N - 1].name, r[N - 1].key, r[N - 1].grade);
  }
  quick((uint8_t *)u, N, sizeof(uint64_t), by_u64);
  int found = 0; int64_t missing = 0;
  for (int i = 0; i < 2000; i++) {
    uint64_t k = (i & 1) ? u[(i * 37) % N] : rng_next(&s) >> 20;
    int p = bsearch_u64(u, N, k);
    if (p >= 0) found++; else missing += p;
  }
  pf("bsearch found=%d missing=%lld min=%llu max=%llu\n", found, missing, u[0], u[N - 1]);
  Node *head = 0;
  for (uint32_t i = 0; i < 500; i++) { Node *n = HeapAlloc(heap, 0, sizeof *n); n->v = i * i + 1; n->next = head; head = n; }
  head = reverse(head);
  uint64_t acc = 0; uint32_t cnt = 0;
  for (Node *n = head; n; n = n->next) acc = acc * 131 + n->v + cnt++;
  pf("list count=%u first=%u acc=%016llx\n", cnt, head->v, acc);
  while (head) { Node *n = head->next; HeapFree(heap, 0, head); head = n; }
  HeapFree(heap, 0, r); HeapFree(heap, 0, u);
  return 0;
}

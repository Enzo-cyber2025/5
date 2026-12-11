/* Speed of recompiled code. An ordinary Windows x86-64 program with a handful of small workloads of the kinds a
 * game runs all the time (integer and hashing loops, sorting, float and matrix arithmetic, copying memory,
 * calls, calls through function pointers, walking linked data, updating arrays of structures, text scanning).
 * Each one prints a checksum, which must be the same however the program was run, and the time it took.
 * The same source is also compiled directly for the machine it runs on (native_shim.c); the times of the
 * recompiled program are reported against those. run.sh does that. */
#include "../src/mini.h"

IMPORT int QueryPerformanceCounter(int64_t *v);
IMPORT int QueryPerformanceFrequency(int64_t *v);

static int64_t g_freq;
static uint64_t now_us(void) { int64_t v; QueryPerformanceCounter(&v); return (uint64_t)((double)v * 1000000.0 / (double)g_freq); }

#define SCALE 1

/* ---- 1. hashing: byte loads, multiplies, shifts ---- */
static NOINLINE uint64_t k_hash(const uint8_t *p, size_t n, int rounds) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (int r = 0; r < rounds; r++) {
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ull; }
    h ^= h >> 29; h *= 0xbf58476d1ce4e5b9ull; h ^= h >> 32;
  }
  return h;
}

/* ---- 2. sorting: compares, swaps, recursion ---- */
static NOINLINE void k_sort(uint32_t *a, long lo, long hi) {
  while (lo < hi) {
    uint32_t p = a[(lo + hi) / 2];
    long i = lo, j = hi;
    while (i <= j) {
      while (a[i] < p) i++;
      while (a[j] > p) j--;
      if (i <= j) { uint32_t t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
    }
    if (j - lo < hi - i) { k_sort(a, lo, j); lo = i; } else { k_sort(a, i, hi); hi = j; }
  }
}

/* ---- 3. 4x4 float matrices and vectors ---- */
typedef struct { float m[16]; } Mat;
static NOINLINE void mat_mul(Mat *o, const Mat *a, const Mat *b) {
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++) {
      float s = 0;
      for (int k = 0; k < 4; k++) s += a->m[i * 4 + k] * b->m[k * 4 + j];
      o->m[i * 4 + j] = s;
    }
}
static NOINLINE uint64_t k_matrix(int n) {
  Mat a, b, c;
  for (int i = 0; i < 16; i++) { a.m[i] = (float)(i % 5) * 0.25f + (i % 4 == i / 4 ? 1.0f : 0.0f); b.m[i] = (i % 4 == i / 4 ? 0.5f : 0.0f) + (float)((i * 7) % 3) * 0.125f; }
  for (int r = 0; r < n; r++) {
    mat_mul(&c, &a, &b);
    float s = 0;
    for (int i = 0; i < 16; i++) s += c.m[i] * c.m[i];
    float inv = 2.0f / (1.0f + s);                 /* keeps the numbers bounded */
    for (int i = 0; i < 16; i++) a.m[i] = c.m[i] * inv + (i % 4 == i / 4 ? 0.25f : 0.0f);
  }
  uint64_t h = 0;
  for (int i = 0; i < 16; i++) { uint32_t u; memcpy(&u, &a.m[i], 4); h = h * 31 + u; }
  return h;
}

/* ---- 4. copying and filling memory ---- */
static NOINLINE uint64_t k_copy(uint8_t *d, uint8_t *s, size_t n, int rounds) {
  uint64_t h = 0;
  for (int r = 0; r < rounds; r++) {
    memcpy(d, s, n);
    d[(size_t)r * 4099 % n] ^= (uint8_t)r;
    memcpy(s, d, n - 64);
    memset(d, r, 4096);
    h += d[5] + s[(size_t)r * 7919 % n];
  }
  return h;
}

/* ---- 5. plain calls ---- */
static NOINLINE uint64_t k_fib(unsigned n) { return n < 2 ? n : k_fib(n - 1) + k_fib(n - 2); }

/* ---- 6. calls through function pointers (virtual methods) ---- */
typedef struct Obj Obj;
struct Obj { uint64_t (*step)(Obj *, uint64_t); uint64_t k; };
static NOINLINE uint64_t s_add(Obj *o, uint64_t x) { return x + o->k; }
static NOINLINE uint64_t s_xor(Obj *o, uint64_t x) { return (x ^ o->k) + 1; }
static NOINLINE uint64_t s_rot(Obj *o, uint64_t x) { return (x << 7 | x >> 57) + o->k; }
static NOINLINE uint64_t s_mul(Obj *o, uint64_t x) { return x * (o->k | 1); }
static NOINLINE uint64_t k_icall(Obj *objs, int nobj, int n) {
  uint64_t x = 1;
  for (int i = 0; i < n; i++) { Obj *o = &objs[(unsigned)i % (unsigned)nobj]; x = o->step(o, x); }
  return x;
}

/* ---- 7. walking a linked list laid out in random order ---- */
typedef struct Node { struct Node *next; uint64_t v; } Node;
static NOINLINE uint64_t k_list(Node *head, int rounds) {
  uint64_t s = 0;
  for (int r = 0; r < rounds; r++) for (Node *p = head; p; p = p->next) s += p->v ^ s >> 3;
  return s;
}

/* ---- 8. an array of structures: positions and speeds in doubles ---- */
typedef struct { double x, y, z, vx, vy, vz; uint32_t flags, hits; } Body;
static NOINLINE uint64_t k_bodies(Body *b, int n, int steps) {
  for (int s = 0; s < steps; s++)
    for (int i = 0; i < n; i++) {
      Body *p = &b[i];
      p->x += p->vx * 0.01; p->y += p->vy * 0.01; p->z += p->vz * 0.01;
      if (p->x < 0 || p->x > 100) { p->vx = -p->vx; p->hits++; }
      if (p->y < 0 || p->y > 100) { p->vy = -p->vy; p->hits++; }
      if (p->z < 0 || p->z > 100) { p->vz = -p->vz; p->flags ^= 1; }
      p->vy -= 0.0981;
    }
  uint64_t h = 0;
  for (int i = 0; i < n; i++) { uint64_t u; memcpy(&u, &b[i].x, 8); h = h * 1099511628211ull + u + b[i].hits + b[i].flags; }
  return h;
}

/* ---- 9. scanning text: words and numbers ---- */
static NOINLINE uint64_t k_text(const char *t, size_t n, int rounds) {
  uint64_t words = 0, sum = 0;
  for (int r = 0; r < rounds; r++) {
    size_t i = 0;
    while (i < n) {
      while (i < n && (t[i] == ' ' || t[i] == '\n')) i++;
      size_t st = i; uint64_t v = 0; int num = 1;
      while (i < n && t[i] != ' ' && t[i] != '\n') { if (t[i] >= '0' && t[i] <= '9') v = v * 10 + (uint64_t)(t[i] - '0'); else num = 0; i++; }
      if (i > st) { words++; sum += num ? v : (uint64_t)(i - st); }
    }
  }
  return words * 1000003u + sum;
}

static void report(const char *name, uint64_t sum, uint64_t t0) {
  uint64_t t = now_us() - t0;
  pf("sum %s %016llx\n", name, sum);
  pf("time %s %llu\n", name, t);
  out_flush();
}

int test_main(void) {
  QueryPerformanceFrequency(&g_freq);
  void *heap = GetProcessHeap();
  uint64_t seed = 12345, t0;
  size_t n = 4u << 20;
  uint8_t *buf = HeapAlloc(heap, 0, n), *buf2 = HeapAlloc(heap, 0, n);
  for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)(rng_next(&seed) >> 24);

  t0 = now_us(); report("hash", k_hash(buf, n, 20 * SCALE), t0);

  int ns = 1500000;
  uint32_t *arr = HeapAlloc(heap, 0, (size_t)ns * 4);
  uint64_t h = 0;
  t0 = now_us();
  for (int r = 0; r < 3 * SCALE; r++) {
    for (int i = 0; i < ns; i++) arr[i] = (uint32_t)(rng_next(&seed) >> 16);
    k_sort(arr, 0, ns - 1);
    for (int i = 0; i < ns; i += 1009) h = h * 31 + arr[i];
  }
  report("sort", h, t0);

  t0 = now_us(); report("matrix", k_matrix(4000000 * SCALE), t0);
  t0 = now_us(); report("copy", k_copy(buf2, buf, n, 60 * SCALE), t0);
  t0 = now_us(); report("calls", k_fib(35), t0);

  Obj objs[16];
  for (int i = 0; i < 16; i++) { objs[i].k = rng_next(&seed); objs[i].step = (i & 3) == 0 ? s_add : (i & 3) == 1 ? s_xor : (i & 3) == 2 ? s_rot : s_mul; }
  t0 = now_us(); report("pointer-calls", k_icall(objs, 16, 40000000 * SCALE), t0);

  int nn = 400000;
  Node *nodes = HeapAlloc(heap, 0, (size_t)nn * sizeof(Node));
  uint32_t *perm = HeapAlloc(heap, 0, (size_t)nn * 4);
  for (int i = 0; i < nn; i++) perm[i] = (uint32_t)i;
  for (int i = nn - 1; i > 0; i--) { uint32_t j = (uint32_t)(rng_next(&seed) % (uint64_t)(i + 1)), t = perm[i]; perm[i] = perm[j]; perm[j] = t; }
  for (int i = 0; i < nn; i++) { nodes[perm[i]].v = rng_next(&seed); nodes[perm[i]].next = i + 1 < nn ? &nodes[perm[i + 1]] : 0; }
  t0 = now_us(); report("list", k_list(&nodes[perm[0]], 25 * SCALE), t0);

  int nb = 20000;
  Body *bodies = HeapAlloc(heap, 0, (size_t)nb * sizeof(Body));
  for (int i = 0; i < nb; i++) {
    Body *p = &bodies[i];
    p->x = (double)(rng_next(&seed) % 100); p->y = (double)(rng_next(&seed) % 100); p->z = (double)(rng_next(&seed) % 100);
    p->vx = (double)(rng_next(&seed) % 200) / 10.0 - 10.0; p->vy = (double)(rng_next(&seed) % 200) / 10.0 - 10.0; p->vz = (double)(rng_next(&seed) % 200) / 10.0 - 10.0;
    p->flags = 0; p->hits = 0;
  }
  t0 = now_us(); report("bodies", k_bodies(bodies, nb, 600 * SCALE), t0);

  char *text = (char *)buf2;
  size_t tn = 2u << 20;
  for (size_t i = 0; i < tn; i++) { uint64_t r = rng_next(&seed) >> 20; text[i] = r % 7 == 0 ? ' ' : r % 31 == 0 ? '\n' : r % 3 == 0 ? (char)('0' + r % 10) : (char)('a' + r % 26); }
  t0 = now_us(); report("text", k_text(text, tn, 40 * SCALE), t0);
  return 0;
}

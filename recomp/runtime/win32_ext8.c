/* Files kept inside another file.
 *
 * The Android package carries the game's data files (6.2 GB) as entries stored without compression. The game
 * reads them where they are: nothing is copied out. For every such file there is a stand-in on disk, an empty
 * (sparse) file of the same length, so that everything that only asks about files (does it exist, how long is
 * it, what is in the folder) works as with ordinary files. Opening a stand-in opens the package instead and the
 * handle reads the file's bytes there (create_file and the handle functions in win32_ext.c).
 *
 * The package is a ZIP file larger than 4 GiB, so the ZIP64 records are read here as well. No single entry may
 * reach 4 GiB (Android's installer reads entry sizes as 32-bit numbers when it checks the signature), so a
 * bigger file is there as several entries <name>.piece000, <name>.piece001, ...: one file, several pieces.
 *
 * Outside Android: RECOMP_EMBED="<zip file>|<name prefix>|<folder for the stand-ins>" does the same at start. */
#include "win32_ext.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static XEmbed **g_emb; static int g_nemb, g_cap;              /* entries are never moved or freed: handles point at them */
static pthread_mutex_t g_el = PTHREAD_MUTEX_INITIALIZER;

int x_embed_add(const char *standin, const char *box, const XExtent *ext, int n) {
  struct stat st;
  if (n < 1 || stat(standin, &st) || !S_ISREG(st.st_mode)) return 0;
  XEmbed *e = calloc(1, sizeof *e);
  e->dev = (uint64_t)st.st_dev; e->ino = (uint64_t)st.st_ino; e->box = strdup(box); e->n = n; e->name = strdup(standin);
  e->ext = malloc((size_t)n * sizeof *ext);
  memcpy(e->ext, ext, (size_t)n * sizeof *ext);
  for (int i = 0; i < n; i++) {
    if (ext[i].at != e->size) { free(e->ext); free(e->box); free(e->name); free(e); return 0; }   /* pieces in order, without holes */
    e->size += ext[i].len;
  }
  pthread_mutex_lock(&g_el);
  int at = -1;
  for (int i = 0; i < g_nemb; i++) if (g_emb[i]->dev == e->dev && g_emb[i]->ino == e->ino) at = i;
  if (at < 0) {
    if (g_nemb == g_cap) { g_cap = g_cap ? g_cap * 2 : 64; g_emb = realloc(g_emb, (size_t)g_cap * sizeof *g_emb); }
    at = g_nemb++;
  }
  g_emb[at] = e;                                              /* an older entry for the same file stays allocated: a handle may use it */
  pthread_mutex_unlock(&g_el);
  return 1;
}
/* ---- proof of the bytes, for test sessions only (RECOMP_HASH_DATA=1; never started otherwise) ----
 * Every file that lives inside the package is read from its first byte to its last through x_embed_pread, the
 * function the game's own reads go through, and its length and SHA-256 go to the log. The test machine compares
 * them with the SHA-256 of the files as they came out of the publisher's installer. One pass, on its own thread. */
typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; size_t fill; } Sha256;
static const uint32_t sha_k[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
static uint32_t sha_ror(uint32_t x, int n) { return x >> n | x << (32 - n); }
static void sha_block(Sha256 *s, const unsigned char *p) {
  uint32_t w[64], v[8];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (sha_ror(w[i - 15], 7) ^ sha_ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (sha_ror(w[i - 2], 17) ^ sha_ror(w[i - 2], 19) ^ w[i - 2] >> 10);
  memcpy(v, s->h, sizeof v);
  for (int i = 0; i < 64; i++) {
    uint32_t t1 = v[7] + (sha_ror(v[4], 6) ^ sha_ror(v[4], 11) ^ sha_ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + sha_k[i] + w[i];
    uint32_t t2 = (sha_ror(v[0], 2) ^ sha_ror(v[0], 13) ^ sha_ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
  }
  for (int i = 0; i < 8; i++) s->h[i] += v[i];
}
static void sha_init(Sha256 *s) {
  static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(s->h, h0, sizeof h0); s->len = 0; s->fill = 0;
}
static void sha_add(Sha256 *s, const unsigned char *p, size_t n) {
  s->len += n;
  if (s->fill) {
    size_t k = 64 - s->fill; if (k > n) k = n;
    memcpy(s->buf + s->fill, p, k); s->fill += k; p += k; n -= k;
    if (s->fill < 64) return;
    sha_block(s, s->buf); s->fill = 0;
  }
  for (; n >= 64; p += 64, n -= 64) sha_block(s, p);
  if (n) { memcpy(s->buf, p, n); s->fill = n; }
}
static void sha_hex(Sha256 *s, char out[65]) {
  uint64_t bits = s->len * 8; unsigned char pad[72] = {0x80}; size_t k = (s->fill < 56 ? 56 : 120) - s->fill;
  for (int i = 0; i < 8; i++) pad[k + (size_t)i] = (unsigned char)(bits >> (56 - 8 * i));
  sha_add(s, pad, k + 8);
  for (int i = 0; i < 8; i++) snprintf(out + 8 * i, 9, "%08x", s->h[i]);
}
void x_embed_sha256(const XEmbed *e, char out[65], uint64_t *read_bytes) {
  Sha256 s; sha_init(&s);
  size_t cap = 1u << 22; unsigned char *buf = malloc(cap);
  int fd = open(e->box, O_RDONLY | O_CLOEXEC);
  uint64_t at = 0;
  while (fd >= 0 && at < e->size) {
    int64_t k = x_embed_pread(e, fd, buf, cap, at);
    if (k <= 0) break;
    sha_add(&s, buf, (size_t)k); at += (uint64_t)k;
  }
  if (fd >= 0) close(fd);
  free(buf);
  sha_hex(&s, out);
  if (read_bytes) *read_bytes = at;
}
static void *hash_all(void *arg) {
  (void)arg;
  pthread_mutex_lock(&g_el);
  int n = g_nemb; const XEmbed **list = malloc((size_t)(n ? n : 1) * sizeof *list);
  for (int i = 0; i < n; i++) list[i] = g_emb[i];
  pthread_mutex_unlock(&g_el);
  uint64_t all = 0;
  for (int i = 0; i < n; i++) {
    char hex[65]; uint64_t got = 0;
    x_embed_sha256(list[i], hex, &got);
    all += got;
    fprintf(stderr, "[w32] proof: %s: %llu of %llu bytes read through the game's file layer, sha256 %s\n", list[i]->name ? list[i]->name : "?", (unsigned long long)got, (unsigned long long)list[i]->size, hex);
  }
  fprintf(stderr, "[w32] proof: done: %d files, %llu bytes\n", n, (unsigned long long)all);
  free(list);
  return 0;
}
const XEmbed *x_embed_find(uint64_t dev, uint64_t ino) {
  if (!g_nemb) return 0;
  static int asked;
  if (!__atomic_exchange_n(&asked, 1, __ATOMIC_RELAXED) && getenv("RECOMP_HASH_DATA")) {
    pthread_t t;
    if (!pthread_create(&t, 0, hash_all, 0)) pthread_detach(t);
  }
  const XEmbed *hit = 0;
  pthread_mutex_lock(&g_el);
  for (int i = 0; i < g_nemb; i++) if (g_emb[i]->dev == dev && g_emb[i]->ino == ino) { hit = g_emb[i]; break; }
  pthread_mutex_unlock(&g_el);
  return hit;
}
/* the piece that holds position `at` (pieces are in order; few of them) */
static int piece_of(const XEmbed *e, uint64_t at) {
  int lo = 0, hi = e->n - 1;
  while (lo < hi) { int mid = (lo + hi + 1) / 2; if (e->ext[mid].at <= at) lo = mid; else hi = mid - 1; }
  return lo;
}
int64_t x_embed_pread(const XEmbed *e, int fd, void *buf, uint64_t n, uint64_t at) {
  if (at >= e->size) return 0;
  if (n > e->size - at) n = e->size - at;
  uint64_t done = 0;
  for (int i = piece_of(e, at); done < n && i < e->n; i++) {
    const XExtent *x = &e->ext[i];
    uint64_t in = at + done - x->at, want = n - done;
    if (in >= x->len) continue;
    if (want > x->len - in) want = x->len - in;
    while (want) {
      ssize_t k = pread(fd, (char *)buf + done, (size_t)want, (off_t)(x->off + in));
      if (k < 0) { if (errno == EINTR) continue; return done ? (int64_t)done : -1; }
      if (k == 0) return (int64_t)done;
      done += (uint64_t)k; in += (uint64_t)k; want -= (uint64_t)k;
    }
  }
  return (int64_t)done;
}
/* Read-only memory holding `n` bytes at `at`. Where the range lies in one piece, or every piece of it starts at a
 * page boundary both in the view and in the package, the package's own pages are mapped (nothing is read until the
 * game touches them). Otherwise the bytes are copied into fresh memory. */
void *x_embed_map(const XEmbed *e, int fd, uint64_t at, uint64_t n) {
  if (!n || at > e->size || n > e->size - at) { errno = EINVAL; return MAP_FAILED; }
  uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
  int first = piece_of(e, at), direct = 1;
  for (uint64_t done = 0, i = (uint64_t)first; done < n; i++) {
    const XExtent *x = &e->ext[i];
    uint64_t in = at + done - x->at, len = x->len - in;
    if (len > n - done) len = n - done;
    if ((x->off + in) % page || done % page || (done + len < n && len % page)) { direct = 0; break; }
    done += len;
  }
  if (direct) {
    const XExtent *x = &e->ext[first];
    if (at - x->at + n <= x->len) return mmap(0, n, PROT_READ, MAP_PRIVATE, fd, (off_t)(x->off + (at - x->at)));
    char *v = mmap(0, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);      /* one stretch of addresses, then piece by piece */
    if (v == MAP_FAILED) return MAP_FAILED;
    for (uint64_t done = 0, i = (uint64_t)first; done < n; i++) {
      x = &e->ext[i];
      uint64_t in = at + done - x->at, len = x->len - in;
      if (len > n - done) len = n - done;
      if (mmap(v + done, len, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, (off_t)(x->off + in)) == MAP_FAILED) { int en = errno; munmap(v, n); errno = en; return MAP_FAILED; }
      done += len;
    }
    return v;
  }
  char *v = mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (v == MAP_FAILED) return MAP_FAILED;
  for (uint64_t done = 0; done < n;) {
    int64_t k = x_embed_pread(e, fd, v + done, n - done > (64u << 20) ? (64u << 20) : n - done, at + done);
    if (k <= 0) { int en = k < 0 ? errno : EIO; munmap(v, n); errno = en; return MAP_FAILED; }
    done += (uint64_t)k;
  }
  mprotect(v, n, PROT_READ);
  return v;
}

/* ---- the ZIP file's list of entries ---- */
static uint32_t rd16(const unsigned char *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const unsigned char *p) { return rd16(p) | rd16(p + 2) << 16; }
static uint64_t rd64(const unsigned char *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static int read_at(int fd, uint64_t off, void *buf, size_t n) {
  for (size_t done = 0; done < n;) {
    ssize_t k = pread(fd, (char *)buf + done, n - done, (off_t)(off + done));
    if (k <= 0) return 0;
    done += (size_t)k;
  }
  return 1;
}
static void make_dirs(const char *path, int last_too) {
  char p[1200];
  snprintf(p, sizeof p, "%s", path);
  for (char *s = p + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; }
  if (last_too) mkdir(p, 0755);
}
/* stand-ins left by an earlier version of the package go away (they would show files that are not there any more) */
static void clear_dir(const char *dir) {
  DIR *d = opendir(dir);
  if (!d) return;
  for (struct dirent *e; (e = readdir(d));) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char p[1200]; struct stat st;
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    if (lstat(p, &st)) continue;
    if (S_ISDIR(st.st_mode)) { clear_dir(p); rmdir(p); } else unlink(p);
  }
  closedir(d);
}
#define FAIL(...) do { snprintf(msg, msgn, __VA_ARGS__); free(cd); close(fd); return -1; } while (0)
int x_embed_mount(const char *box, const char *prefix, const char *dir, uint64_t *total, char *msg, size_t msgn) {
  unsigned char *cd = 0, tail[65536 + 22 + 20];
  if (total) *total = 0;
  if (msgn) msg[0] = 0;
  int fd = open(box, O_RDONLY | O_CLOEXEC);
  if (fd < 0) { snprintf(msg, msgn, "%s: %s", box, strerror(errno)); return -1; }
  struct stat st;
  if (fstat(fd, &st) || st.st_size < 22) FAIL("%s: too short for a ZIP file", box);
  uint64_t flen = (uint64_t)st.st_size, tn = flen < sizeof tail ? flen : sizeof tail, t0 = flen - tn;
  if (!read_at(fd, t0, tail, (size_t)tn)) FAIL("%s: read error at the end", box);
  long e = -1;
  for (long i = (long)tn - 22; i >= 0; i--)
    if (rd32(tail + i) == 0x06054b50u && (uint64_t)i + 22 + rd16(tail + i + 20) <= tn) { e = i; break; }
  if (e < 0) FAIL("%s: no ZIP end record", box);
  uint64_t count = rd16(tail + e + 10), cd_size = rd32(tail + e + 12), cd_off = rd32(tail + e + 16);
  if (e >= 20 && rd32(tail + e - 20) == 0x07064b50u) {            /* ZIP64: the real numbers are in another record */
    unsigned char z[56];
    uint64_t zoff = rd64(tail + e - 20 + 8);
    if (!read_at(fd, zoff, z, sizeof z) || rd32(z) != 0x06064b50u) FAIL("%s: bad ZIP64 end record", box);
    count = rd64(z + 32); cd_size = rd64(z + 40); cd_off = rd64(z + 48);
  }
  if (cd_size > (256u << 20) || cd_off > flen || cd_size > flen - cd_off) FAIL("%s: entry list out of range (offset %llu, %llu bytes)", box, (unsigned long long)cd_off, (unsigned long long)cd_size);
  cd = malloc((size_t)cd_size + 1);
  if (!cd || !read_at(fd, cd_off, cd, (size_t)cd_size)) FAIL("%s: entry list not readable", box);
  size_t plen = strlen(prefix);
  typedef struct { char *rel; long piece; uint64_t off, len; } Item;
  Item *it = 0; size_t nit = 0, cap = 0;
#define FAIL2(...) do { for (size_t k_ = 0; k_ < nit; k_++) free(it[k_].rel); free(it); FAIL(__VA_ARGS__); } while (0)
  uint64_t p = 0;
  for (uint64_t i = 0; i < count; i++) {
    if (p + 46 > cd_size || rd32(cd + p) != 0x02014b50u) FAIL2("%s: bad entry %llu in the list", box, (unsigned long long)i);
    uint32_t method = rd16(cd + p + 10), nl = rd16(cd + p + 28), xl = rd16(cd + p + 30), cl = rd16(cd + p + 32);
    uint64_t csize = rd32(cd + p + 20), usize = rd32(cd + p + 24), lho = rd32(cd + p + 42);
    if (p + 46 + nl + xl + cl > cd_size) FAIL2("%s: entry %llu runs past the list", box, (unsigned long long)i);
    const unsigned char *name = cd + p + 46, *x = name + nl, *xe = x + xl;
    for (; x + 4 <= xe; x += 4 + rd16(x + 2)) {                   /* ZIP64 extra field: the numbers that did not fit, in this order */
      if (rd16(x) != 1) continue;
      const unsigned char *q = x + 4, *qe = q + rd16(x + 2);
      if (qe > xe) break;
      if (usize == 0xFFFFFFFFu && q + 8 <= qe) { usize = rd64(q); q += 8; }
      if (csize == 0xFFFFFFFFu && q + 8 <= qe) { csize = rd64(q); q += 8; }
      if (lho == 0xFFFFFFFFu && q + 8 <= qe) { lho = rd64(q); q += 8; }
      break;
    }
    p += 46 + nl + xl + cl;
    if (nl <= plen || nl - plen > 900 || memcmp(name, prefix, plen) || name[nl - 1] == '/') continue;
    char rel[1000];
    memcpy(rel, name + plen, nl - plen); rel[nl - plen] = 0;
    if (strstr(rel, "..") || rel[0] == '/') continue;
    if (method != 0 || csize != usize) { if (getenv("RECOMP_LOG")) fprintf(stderr, "[w32] data inside the package: %s is compressed there, left out\n", rel); continue; }   /* not x_log(): it remembers its first answer, and this runs before the app sets RECOMP_LOG */
    unsigned char lh[30];
    if (!read_at(fd, lho, lh, 30) || rd32(lh) != 0x04034b50u) FAIL2("%s: bad header of %s", box, rel);
    uint64_t data = lho + 30 + rd16(lh + 26) + rd16(lh + 28);
    if (data > flen || usize > flen - data) FAIL2("%s: %s runs past the end of the file", box, rel);
    long piece = -1;                                              /* <name>.pieceNNN: piece NNN of the file <name> */
    char *dot = strrchr(rel, '.');
    if (dot && !strncmp(dot, ".piece", 6) && dot[6] && strspn(dot + 6, "0123456789") == strlen(dot + 6) && strlen(dot + 6) <= 6) { piece = atol(dot + 6); *dot = 0; }
    if (nit == cap) { cap = cap ? cap * 2 : 64; it = realloc(it, cap * sizeof *it); }
    it[nit++] = (Item){strdup(rel), piece, data, usize};
  }
  /* by file name, then by piece number */
  for (size_t i = 1; i < nit; i++) {
    Item t = it[i]; size_t j = i;
    for (; j > 0; j--) { int c = strcmp(it[j - 1].rel, t.rel); if (c < 0 || (c == 0 && it[j - 1].piece <= t.piece)) break; it[j] = it[j - 1]; }
    it[j] = t;
  }
  int found = 0;
  if (nit) { clear_dir(dir); make_dirs(dir, 1); }
  for (size_t i = 0; i < nit;) {
    size_t j = i + 1;
    while (j < nit && !strcmp(it[j].rel, it[i].rel)) j++;
    size_t np = j - i;
    XExtent *ext = malloc(np * sizeof *ext);
    uint64_t size = 0;
    for (size_t k = 0; k < np; k++) {
      long want = np == 1 && it[i].piece < 0 ? -1 : (long)k;
      if (it[i + k].piece != want) { free(ext); FAIL2("%s: the pieces of %s are not 000, 001, ... without gaps (found %ld where %ld belongs)", box, it[i].rel, it[i + k].piece, want); }
      ext[k] = (XExtent){size, it[i + k].off, it[i + k].len};
      size += it[i + k].len;
    }
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, it[i].rel);
    make_dirs(path, 0);
    int sfd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (sfd < 0 || ftruncate(sfd, (off_t)size)) { int en = errno; if (sfd >= 0) close(sfd); free(ext); FAIL2("stand-in %s: %s", path, strerror(en)); }
    close(sfd);
    int ok = x_embed_add(path, box, ext, (int)np);
    free(ext);
    if (!ok) FAIL2("stand-in %s: not usable", path);
    if (np > 1 && getenv("RECOMP_LOG")) fprintf(stderr, "[w32] data inside the package: %s, %llu bytes in %zu pieces\n", it[i].rel, (unsigned long long)size, np);
    found++;
    if (total) *total += size;
    i = j;
  }
  for (size_t k = 0; k < nit; k++) free(it[k].rel);
  free(it);
  free(cd); close(fd);
  return found;
}

__attribute__((constructor)) static void embed_from_env(void) {
  const char *e = getenv("RECOMP_EMBED");
  if (!e || !*e) return;
  char spec[2400], msg[400];
  snprintf(spec, sizeof spec, "%s", e);
  char *a = strchr(spec, '|'), *b = a ? strchr(a + 1, '|') : 0;
  if (!b) { fprintf(stderr, "[w32] RECOMP_EMBED: expected <zip>|<prefix>|<folder>\n"); return; }
  *a = 0; *b = 0;
  uint64_t total = 0;
  int n = x_embed_mount(spec, a + 1, b + 1, &total, msg, sizeof msg);
  if (n < 0) fprintf(stderr, "[w32] RECOMP_EMBED: %s\n", msg);
  else fprintf(stderr, "[w32] RECOMP_EMBED: %d files, %llu bytes, read inside %s\n", n, (unsigned long long)total, spec);
}

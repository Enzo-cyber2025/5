/* See fetch_files.h. */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fetch_files.h"

#define CHUNK (1u << 20)
#define TRIES 3

/* ---------- SHA-256 (FIPS 180-4) ---------- */
typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; size_t fill; } Sha;
static const uint32_t K[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))
static void sha_block(Sha *s, const unsigned char *p) {
  uint32_t w[64], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10);
  for (int i = 0; i < 64; i++) {
    uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
    uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha_init(Sha *s) {
  static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(s->h, h0, sizeof h0); s->len = 0; s->fill = 0;
}
static void sha_add(Sha *s, const void *data, size_t n) {
  const unsigned char *p = data;
  s->len += n;
  if (s->fill) {
    size_t k = 64 - s->fill < n ? 64 - s->fill : n;
    memcpy(s->buf + s->fill, p, k); s->fill += k; p += k; n -= k;
    if (s->fill < 64) return;
    sha_block(s, s->buf); s->fill = 0;
  }
  for (; n >= 64; p += 64, n -= 64) sha_block(s, p);
  if (n) { memcpy(s->buf, p, n); s->fill = n; }
}
static void sha_hex(Sha *s, char hex[65]) {
  uint64_t bits = s->len * 8;
  unsigned char pad[72] = {0x80}, lenb[8];
  size_t padn = (s->fill < 56 ? 56 : 120) - s->fill;
  for (int i = 0; i < 8; i++) lenb[i] = (unsigned char)(bits >> (56 - 8 * i));
  sha_add(s, pad, padn); sha_add(s, lenb, 8);
  for (int i = 0; i < 8; i++) snprintf(hex + i * 8, 9, "%08x", (unsigned)s->h[i]);
}
void fetch_sha256_hex(const void *data, size_t n, char hex[65]) { Sha s; sha_init(&s); sha_add(&s, data, n); sha_hex(&s, hex); }

/* ---------- the files ---------- */
static int file_end(const FetchPiece *p, int n, int i) {              /* index after the last piece of the file that starts at i */
  int j = i + 1;
  while (j < n && !strcmp(p[j].file, p[i].file)) j++;
  return j;
}
static uint64_t file_size(const FetchPiece *p, int i, int j) { uint64_t s = 0; for (; i < j; i++) s += p[i].size; return s; }
static int64_t size_of(const char *path) { struct stat st; return stat(path, &st) == 0 ? (int64_t)st.st_size : -1; }
static void names(const char *dir, const char *file, char *final, char *part, char *state, size_t n) {
  snprintf(final, n, "%s/%s", dir, file); snprintf(part, n, "%s/%s.part", dir, file); snprintf(state, n, "%s/%s.state", dir, file);
}
uint64_t fetch_total(const FetchPiece *p, int n) { return file_size(p, 0, n); }
uint64_t fetch_have(const FetchPiece *p, int n, const char *dir) {
  uint64_t have = 0;
  char final[900], part[900], state[900];
  for (int i = 0; i < n; i = file_end(p, n, i)) {
    uint64_t fs = file_size(p, i, file_end(p, n, i));
    names(dir, p[i].file, final, part, state, sizeof final);
    int64_t s = size_of(final);
    if (s >= 0 && (uint64_t)s == fs) { have += fs; continue; }
    s = size_of(part);
    if (s > 0) have += (uint64_t)s < fs ? (uint64_t)s : fs;
  }
  return have;
}
int fetch_complete(const FetchPiece *p, int n, const char *dir) {
  char final[900], part[900], state[900];
  for (int i = 0; i < n; i = file_end(p, n, i)) {
    names(dir, p[i].file, final, part, state, sizeof final);
    int64_t s = size_of(final);
    if (s < 0 || (uint64_t)s != file_size(p, i, file_end(p, n, i))) return 0;
  }
  return 1;
}
int fetch_started(const FetchPiece *p, int n, const char *dir) {
  char final[900], part[900], state[900];
  for (int i = 0; i < n; i = file_end(p, n, i)) {
    names(dir, p[i].file, final, part, state, sizeof final);
    if (size_of(part) >= 0) return 1;
  }
  return 0;
}
static int write_all(int fd, const unsigned char *b, size_t n, uint64_t at) {
  while (n) {
    ssize_t k = pwrite(fd, b, n, (off_t)at);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return -1;
    b += k; n -= (size_t)k; at += (uint64_t)k;
  }
  return 0;
}
static uint64_t state_read(const char *state) {
  FILE *f = fopen(state, "r");
  unsigned long long v = 0;
  if (!f) return 0;
  if (fscanf(f, "%llu", &v) != 1) v = 0;
  fclose(f);
  return v;
}
static void state_write(const char *state, uint64_t v) {
  char tmp[920];
  snprintf(tmp, sizeof tmp, "%s.tmp", state);
  FILE *f = fopen(tmp, "w");
  if (!f) return;
  fprintf(f, "%llu\n", (unsigned long long)v);
  fflush(f); fsync(fileno(f)); fclose(f);
  rename(tmp, state);
}

int fetch_files(const FetchPiece *p, int n, const char *dir, FetchRead rd, void *rctx, FetchProgress pg, void *pctx, char *err, size_t errn) {
  uint64_t total = fetch_total(p, n), done = 0;
  unsigned char *buf = malloc(CHUNK);
  char final[900], part[900], state[900], hex[65];
  int rc = 0;
  if (err && errn) err[0] = 0;
  if (!buf) { snprintf(err, errn, "sem memoria"); return -1; }
  for (int i = 0; i < n && rc == 0; i = file_end(p, n, i)) {
    int j = file_end(p, n, i);
    uint64_t fs = file_size(p, i, j);
    names(dir, p[i].file, final, part, state, sizeof final);
    int64_t s = size_of(final);
    if (s >= 0 && (uint64_t)s == fs) { done += fs; continue; }      /* finished on an earlier run (it was checked then) */
    int fd = open(part, O_RDWR | O_CREAT, 0644);
    if (fd < 0) { snprintf(err, errn, "nao foi possivel gravar %s: %s", p[i].file, strerror(errno)); rc = -1; break; }
    uint64_t have = (uint64_t)lseek(fd, 0, SEEK_END);
    if (have > fs) { if (ftruncate(fd, 0)) { /* handled below: the pieces are checked anyway */ } have = 0; }
    /* how much of the part was checked already: the end of a piece, and not more than is there */
    uint64_t checked = state_read(state), edge = 0;
    { int ok = 0; for (int k = i; k < j; k++) { edge += p[k].size; if (edge == checked) ok = 1; } if (!ok || checked > have) checked = 0; }
    uint64_t start = 0;                                               /* where piece k starts in the file */
    for (int k = i; k < j && rc == 0; start += p[k].size, k++) {
      uint64_t end = start + p[k].size;
      if (end <= checked) continue;
      int tries = 0;
    again:;
      Sha sh;
      sha_init(&sh);
      uint64_t cur = start, there = have < end ? have : end;
      while (cur < there) {                                           /* bytes of this piece that an earlier run left: read them again */
        size_t want = there - cur < CHUNK ? (size_t)(there - cur) : CHUNK;
        ssize_t got = pread(fd, buf, want, (off_t)cur);
        if (got <= 0) { there = cur; if (ftruncate(fd, (off_t)cur)) { } have = cur; break; }
        sha_add(&sh, buf, (size_t)got); cur += (uint64_t)got;
        if (pg && pg(pctx, p[i].file, done + cur, total, 1)) { rc = 1; break; }
      }
      while (rc == 0 && cur < end) {
        size_t want = end - cur < CHUNK ? (size_t)(end - cur) : CHUNK;
        int64_t got = rd(rctx, p[k].asset, cur - start, buf, want);
        if (got > 0) {
          if (write_all(fd, buf, (size_t)got, cur)) {
            snprintf(err, errn, errno == ENOSPC ? "acabou o espaco do aparelho" : "erro ao gravar %s: %s", p[i].file, strerror(errno));
            if (errno == ENOSPC) snprintf(err, errn, "acabou o espaco do aparelho");
            rc = -1; break;
          }
          sha_add(&sh, buf, (size_t)got); cur += (uint64_t)got;
          if (cur > have) have = cur;
        }
        if (got < (int64_t)want) { rc = 1; break; }                   /* the reader gave up: stop here, the part stays */
        if (pg && pg(pctx, p[i].file, done + cur, total, 0)) { rc = 1; break; }
      }
      if (rc) break;
      sha_hex(&sh, hex);
      if (strcmp(hex, p[k].sha256)) {                                 /* not the piece that was published: throw it away and fetch it again */
        if (ftruncate(fd, (off_t)start)) { }
        have = start;
        if (++tries >= TRIES) { snprintf(err, errn, "o trecho %s chegou diferente do original %d vezes", p[k].asset, TRIES); rc = -1; break; }
        goto again;
      }
      fsync(fd);
      state_write(state, end);
      checked = end;
    }
    close(fd);
    if (rc == 0) {
      if (rename(part, final)) { snprintf(err, errn, "nao foi possivel terminar %s: %s", p[i].file, strerror(errno)); rc = -1; break; }
      unlink(state);
      done += fs;
      if (pg) pg(pctx, p[i].file, done, total, 0);
    }
  }
  free(buf);
  return rc;
}

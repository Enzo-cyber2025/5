/* See inno_data.h. */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "inno_data.h"
/* The LZMA2 decoder (XZ Embedded, unchanged) is compiled as part of this file so that its state
 * can be saved: unpacking the 6 GB file can then go on after the app was closed. */
#define XZ_EXTERN static
#include "xz/xz_dec_lzma2.c"

uint64_t inno_checkpoint_every = 256ull << 20;      /* unpacked bytes between saved states */

/* Layout of the official installer, measured in CI with innoextract 1.9
 * (ci-results/recomp/data-probe/layout.txt). Only positions, sizes and checksums. */
const char inno_demo_layout_text[] =
    "zip 5965775665\n"
    "slice 75 2098550016\n"
    "slice 2098550166 2100000000\n"
    "slice 4198550241 1765864342\n"
    "file base_cfg.scs 0 17208606 8735 12016 90fa28c99d753d93bc799c65f8b79339329622ef\n"
    "file core.scs 0 17217347 9579 12940 fa9b766055ca430cb2389886318f4820f0aa8ab0\n"
    "file def.scs 0 17226932 7554378 9248281 83b79ee49ce204962a65476561ff41f4e1237e47\n"
    "file locale.scs 0 24781316 31688514 31708085 5def847e76d883ca14ca812896810e05b33827d1\n"
    "file effect.scs 0 56469836 14700172 18448870 4d465133297cde9a86a809395cc122df1a88fbf3\n"
    "file base.scs 0 71170014 5891400897 6143823061 c240ec13585e21850237eceaaf068b31f9dabdd7\n";

static int hexval(int ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; }

int inno_layout_parse(const char *text, InnoLayout *o) {
  memset(o, 0, sizeof *o);
  for (const char *p = text; *p;) {
    char line[256];
    size_t n = strcspn(p, "\n");
    if (n >= sizeof line) return -1;
    memcpy(line, p, n);
    line[n] = 0;
    p += n + (p[n] == '\n');
    unsigned long long a, b, d;
    int sl;
    char name[48], hex[48];
    if (sscanf(line, "zip %llu", &a) == 1) o->zip_size = a;
    else if (sscanf(line, "slice %llu %llu", &a, &b) == 2) {
      if (o->nslices >= 8) return -1;
      o->slice_at[o->nslices] = a;
      o->slice_size[o->nslices++] = b;
    } else if (sscanf(line, "file %47s %d %llu %llu %llu %40s", name, &sl, &a, &b, &d, hex) == 6) {
      if (o->nfiles >= 24 || strlen(hex) != 40 || strchr(name, '/') || name[0] == '.') return -1;
      InnoFile *f = &o->files[o->nfiles++];
      strcpy(f->name, name);
      f->slice = sl; f->offset = a; f->csize = b; f->size = d;
      for (int i = 0; i < 20; i++) {
        int h = hexval(hex[2 * i]), l = hexval(hex[2 * i + 1]);
        if (h < 0 || l < 0) return -1;
        f->sha1[i] = (unsigned char)(h * 16 + l);
      }
    } else if (line[0] && line[0] != '#') return -1;
  }
  for (int i = 0; i < o->nfiles; i++) if (o->files[i].slice < 0 || o->files[i].slice >= o->nslices) return -1;
  return o->nslices && o->nfiles ? 0 : -1;
}

/* ---- SHA-1 ---- */
typedef struct { uint32_t h[5]; uint64_t len; unsigned char buf[64]; unsigned fill; } Sha1;
static void sha1_init(Sha1 *s) {
  s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
  s->len = 0; s->fill = 0;
}
static inline uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
static void sha1_block(Sha1 *s, const unsigned char *p) {
  uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  for (int i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
    else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
    else { f = b ^ c ^ d; k = 0xCA62C1D6; }
    uint32_t t = rol(a, 5) + f + e + k + w[i];
    e = d; d = c; c = rol(b, 30); b = a; a = t;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void sha1_add(Sha1 *s, const unsigned char *p, size_t n) {
  s->len += n;
  if (s->fill) {
    size_t t = 64 - s->fill; if (t > n) t = n;
    memcpy(s->buf + s->fill, p, t); s->fill += (unsigned)t; p += t; n -= t;
    if (s->fill < 64) return;
    sha1_block(s, s->buf); s->fill = 0;
  }
  for (; n >= 64; p += 64, n -= 64) sha1_block(s, p);
  if (n) { memcpy(s->buf, p, n); s->fill = (unsigned)n; }
}
static void sha1_done(Sha1 *s, unsigned char out[20]) {
  uint64_t bits = s->len * 8;
  unsigned char pad[72] = {0x80};
  size_t padn = (s->fill < 56 ? 56 : 120) - s->fill;
  for (int i = 0; i < 8; i++) pad[padn + i] = (unsigned char)(bits >> (56 - 8 * i));
  sha1_add(s, pad, padn + 8);
  for (int i = 0; i < 5; i++) { out[4 * i] = (unsigned char)(s->h[i] >> 24); out[4 * i + 1] = (unsigned char)(s->h[i] >> 16); out[4 * i + 2] = (unsigned char)(s->h[i] >> 8); out[4 * i + 3] = (unsigned char)s->h[i]; }
}
static void hex20(const unsigned char *h, char *o) { for (int i = 0; i < 20; i++) sprintf(o + 2 * i, "%02x", h[i]); }

/* ---- reading across slices ---- */
typedef struct {
  const InnoSrc *src; const InnoLayout *l;
  int slice; uint64_t pos;              /* position inside the current slice */
} Slices;
static const unsigned char SLICE_MAGIC[8] = {'i', 'd', 's', 'k', 'a', '3', '2', 0x1a};
static int slices_read(Slices *s, unsigned char *buf, size_t n, size_t *got) {
  *got = 0;
  while (n) {
    if (s->pos >= s->l->slice_size[s->slice]) {            /* the stream goes on in the next slice, after its 12-byte header */
      if (s->slice + 1 >= s->l->nslices) return 0;
      s->slice++;
      unsigned char h[12];
      if (s->src->read_at(s->src->ctx, s->l->slice_at[s->slice], h, 12) != 12) return -2;
      if (memcmp(h, SLICE_MAGIC, 8)) return -3;
      s->pos = 12;
    }
    uint64_t room = s->l->slice_size[s->slice] - s->pos;
    size_t t = n < room ? n : (size_t)room;
    int64_t r = s->src->read_at(s->src->ctx, s->l->slice_at[s->slice] + s->pos, buf, t);
    if (r != (int64_t)t) return -2;
    s->pos += t; buf += t; n -= t; *got += t;
  }
  return 0;
}

/* position the reader `skip` payload bytes after the start of a file's stream */
static int slices_seek(Slices *s, const InnoFile *f, uint64_t skip) {
  s->slice = f->slice; s->pos = f->offset;
  while (skip) {
    uint64_t room = s->l->slice_size[s->slice] - s->pos;
    if (skip < room) { s->pos += skip; return 0; }
    skip -= room;
    if (s->slice + 1 >= s->l->nslices) return -1;
    s->slice++; s->pos = 12;
  }
  return 0;
}

/* ---- saved state of a file being unpacked ---- */
typedef struct {
  char magic[8];                 /* "RCKPT01" */
  unsigned char sha1_want[20];   /* which file this belongs to */
  uint32_t dec_size, dict_end;
  uint64_t consumed, written;    /* compressed bytes taken after the 5 header bytes; unpacked bytes on disk */
  Sha1 sha;
} Ckpt;
static int wr_all(int fd, const void *p, size_t n) {
  for (size_t w = 0; w < n;) {
    ssize_t k = write(fd, (const char *)p + w, n - w);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return -1;
    w += (size_t)k;
  }
  return 0;
}
static int rd_all(int fd, void *p, size_t n) {
  for (size_t r = 0; r < n;) {
    ssize_t k = read(fd, (char *)p + r, n - r);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return -1;
    r += (size_t)k;
  }
  return 0;
}
static void ckpt_save(const char *part, const InnoFile *f, const struct xz_dec_lzma2 *dec, const Sha1 *sh, uint64_t consumed, uint64_t written) {
  char ck[1100], tmp[1100];
  snprintf(ck, sizeof ck, "%s.state", part);
  snprintf(tmp, sizeof tmp, "%s.state.tmp", part);
  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
  if (fd < 0) return;
  Ckpt c;
  memset(&c, 0, sizeof c);
  memcpy(c.magic, "RCKPT01", 8);
  memcpy(c.sha1_want, f->sha1, 20);
  c.dec_size = (uint32_t)sizeof *dec; c.dict_end = (uint32_t)dec->dict.end;
  c.consumed = consumed; c.written = written; c.sha = *sh;
  int bad = wr_all(fd, &c, sizeof c) || wr_all(fd, dec, sizeof *dec) || wr_all(fd, dec->dict.buf, dec->dict.end) || fsync(fd);
  close(fd);
  if (bad) unlink(tmp); else rename(tmp, ck);
}
/* 1 when a saved state was loaded: the decoder, the checksum and the two counters are as they were */
static int ckpt_load(const char *part, const InnoFile *f, struct xz_dec_lzma2 *dec, Sha1 *sh, uint64_t *consumed, uint64_t *written) {
  char ck[1100];
  snprintf(ck, sizeof ck, "%s.state", part);
  int fd = open(ck, O_RDONLY), ok = 0;
  if (fd < 0) return 0;
  Ckpt c;
  struct xz_dec_lzma2 *saved = malloc(sizeof *saved);
  struct stat st;
  if (saved && !rd_all(fd, &c, sizeof c) && !memcmp(c.magic, "RCKPT01", 8) && !memcmp(c.sha1_want, f->sha1, 20) && c.dec_size == sizeof *dec &&
      !rd_all(fd, saved, sizeof *saved) && c.dict_end == dec->dict.end && saved->dict.size == dec->dict.size && c.written <= f->size && c.consumed < f->csize &&
      !stat(part, &st) && (uint64_t)st.st_size >= c.written) {
    uint8_t *buf = dec->dict.buf;
    uint32_t allocated = dec->dict.allocated;
    if (!rd_all(fd, buf, c.dict_end)) {
      *dec = *saved;
      dec->dict.buf = buf; dec->dict.allocated = allocated; dec->rc.in = 0;
      *sh = c.sha; *consumed = c.consumed; *written = c.written;
      ok = 1;
    }
  }
  free(saved);
  close(fd);
  return ok;
}

uint64_t inno_total_bytes(const InnoLayout *l) { uint64_t t = 0; for (int i = 0; i < l->nfiles; i++) t += l->files[i].csize; return t; }
uint64_t inno_unpacked_bytes(const InnoLayout *l) { uint64_t t = 0; for (int i = 0; i < l->nfiles; i++) t += l->files[i].size; return t; }

static int file_done(const InnoFile *f, const char *dest) {
  char p[1024], want[41], have[64] = "";
  struct stat st;
  snprintf(p, sizeof p, "%s/%s", dest, f->name);
  if (stat(p, &st) || (uint64_t)st.st_size != f->size) return 0;
  snprintf(p, sizeof p, "%s/%s.ok", dest, f->name);
  FILE *fp = fopen(p, "r");
  if (!fp) return 0;
  if (!fgets(have, sizeof have, fp)) have[0] = 0;
  fclose(fp);
  hex20(f->sha1, want);
  return !strncmp(have, want, 40);
}
int inno_complete(const InnoLayout *l, const char *dest) {
  for (int i = 0; i < l->nfiles; i++) if (!file_done(&l->files[i], dest)) return 0;
  return 1;
}

#define IN_CAP (1u << 20)
#define OUT_CAP (4u << 20)
static int fail(char *err, size_t cap, int code, const char *fmt, const char *a, const char *b) {
  if (err && cap) snprintf(err, cap, fmt, a, b);
  return code;
}

int inno_extract(const InnoSrc *src, const InnoLayout *l, const char *dest, InnoProgress progress, void *pctx, char *err, size_t errcap) {
  uint64_t total = inno_total_bytes(l), done = 0;
  unsigned char *in = malloc(IN_CAP), *out = malloc(OUT_CAP);
  struct xz_dec_lzma2 *dec = 0;
  int rc = 0, fd = -1;
  char path[1024], part[1040];
  if (!in || !out) { rc = fail(err, errcap, -10, "sem mem\xC3\xB3ria%s%s", "", ""); goto end; }
  mkdir(dest, 0775);
  for (int i = 0; i < l->nfiles && !rc; i++) {
    const InnoFile *f = &l->files[i];
    if (file_done(f, dest)) { done += f->csize; continue; }
    if (progress && progress(pctx, f->name, done, total)) { rc = fail(err, errcap, -1, "interrompido%s%s", "", ""); break; }
    Slices s = {src, l, f->slice, f->offset};
    size_t got;
    unsigned char head[5];
    if (slices_read(&s, head, 5, &got) || got != 5) { rc = fail(err, errcap, -2, "%s: n\xC3\xA3o consegui ler o instalador%s", f->name, ""); break; }
    if (memcmp(head, "zlb\x1a", 4)) { rc = fail(err, errcap, -3, "%s: este n\xC3\xA3o \xC3\xA9 o instalador da demo 1.40.4.8%s", f->name, ""); break; }
    if (head[4] > 40) { rc = fail(err, errcap, -3, "%s: instalador com formato inesperado%s", f->name, ""); break; }
    if (dec) xz_dec_lzma2_end(dec);
    dec = xz_dec_lzma2_create(XZ_DYNALLOC, 1u << 30);
    if (!dec || xz_dec_lzma2_reset(dec, head[4]) != XZ_OK) { rc = fail(err, errcap, -10, "%s: sem mem\xC3\xB3ria para descompactar%s", f->name, ""); break; }
    snprintf(path, sizeof path, "%s/%s", dest, f->name);
    snprintf(part, sizeof part, "%s.part", path);
    Sha1 sh;
    sha1_init(&sh);
    uint64_t consumed = 0, written = 0, saved_at = 0;
    if (ckpt_load(part, f, dec, &sh, &consumed, &written)) {          /* go on where an earlier run stopped */
      fd = open(part, O_WRONLY, 0664);
      if (fd < 0 || ftruncate(fd, (off_t)written) || lseek(fd, (off_t)written, SEEK_SET) < 0 || slices_seek(&s, f, 5 + consumed)) {
        if (fd >= 0) close(fd);
        fd = -1;
      } else {
        saved_at = written; done += consumed;
      }
    }
    if (fd < 0) {
      if (xz_dec_lzma2_reset(dec, head[4]) != XZ_OK) { rc = fail(err, errcap, -10, "%s: sem mem\xC3\xB3ria para descompactar%s", f->name, ""); break; }
      sha1_init(&sh);
      consumed = written = saved_at = 0;
      slices_seek(&s, f, 5);
      fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    }
    if (fd < 0) { rc = fail(err, errcap, -4, "%s: n\xC3\xA3o consegui criar o arquivo (%s)", f->name, strerror(errno)); break; }
    uint64_t cleft = f->csize - 1 - consumed;          /* the properties byte is part of the compressed size */
    struct xz_buf b = {in, 0, 0, out, 0, OUT_CAP};
    enum xz_ret xr = XZ_OK;
    while (written < f->size) {
      if (b.in_pos == b.in_size && cleft) {
        size_t want = cleft < IN_CAP ? (size_t)cleft : IN_CAP;
        if (slices_read(&s, in, want, &got) || got != want) { rc = fail(err, errcap, -2, "%s: a leitura do instalador parou%s", f->name, ""); break; }
        b.in_pos = 0; b.in_size = want; cleft -= want;
      }
      size_t in_before = b.in_pos;
      uint64_t room = f->size - written;
      b.out_pos = 0;
      b.out_size = room < OUT_CAP ? (size_t)room : OUT_CAP;
      xr = xz_dec_lzma2_run(dec, &b);
      done += b.in_pos - in_before; consumed += b.in_pos - in_before;
      if (b.out_pos) {
        sha1_add(&sh, out, b.out_pos);
        if (wr_all(fd, out, b.out_pos)) { rc = fail(err, errcap, -4, "%s: n\xC3\xA3o consegui gravar (%s)", f->name, errno == ENOSPC ? "sem espa\xC3\xA7o no aparelho" : strerror(errno)); break; }
        written += b.out_pos;
      }
      if (xr == XZ_STREAM_END) break;
      if (xr != XZ_OK) { rc = fail(err, errcap, -5, "%s: dados do instalador corrompidos%s", f->name, ""); break; }
      if (b.out_pos == 0 && b.in_pos == b.in_size && !cleft) { rc = fail(err, errcap, -5, "%s: o instalador acabou antes do arquivo%s", f->name, ""); break; }
      if (written - saved_at >= inno_checkpoint_every && written < f->size) {
        if (!fsync(fd)) ckpt_save(part, f, dec, &sh, consumed, written);
        saved_at = written;
      }
      if (progress && progress(pctx, f->name, done, total)) { rc = fail(err, errcap, -1, "interrompido%s%s", "", ""); break; }
    }
    cleft += b.in_size - b.in_pos;
    if (!rc && written != f->size) rc = fail(err, errcap, -5, "%s: tamanho diferente do esperado%s", f->name, "");
    if (!rc) {
      unsigned char h[20];
      sha1_done(&sh, h);
      if (memcmp(h, f->sha1, 20)) rc = fail(err, errcap, -6, "%s: o arquivo n\xC3\xA3o confere com o original (SHA-1 diferente)%s", f->name, "");
    }
    if (!rc && fsync(fd)) rc = fail(err, errcap, -4, "%s: n\xC3\xA3o consegui gravar (%s)", f->name, strerror(errno));
    close(fd); fd = -1;
    char state[1100];
    snprintf(state, sizeof state, "%s.state", part);
    if (rc == -5 || rc == -6) { unlink(part); unlink(state); }      /* bad data: start this file again next time */
    if (rc) break;                                                  /* anything else: the part and its saved state stay */
    unlink(state);
    if (rename(part, path)) { rc = fail(err, errcap, -4, "%s: n\xC3\xA3o consegui gravar (%s)", f->name, strerror(errno)); break; }
    char ok[1040], hx[41];
    snprintf(ok, sizeof ok, "%s.ok", path);
    hex20(f->sha1, hx);
    FILE *fp = fopen(ok, "w");
    if (fp) { fprintf(fp, "%s\n", hx); fclose(fp); }
    done += cleft;                                     /* bytes of the stream the decoder did not need */
    if (progress) progress(pctx, f->name, done, total);
  }
end:
  if (fd >= 0) close(fd);
  if (dec) xz_dec_lzma2_end(dec);
  free(in); free(out);
  return rc;
}

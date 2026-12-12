/* Part of runtime/vkr.c (the renderer written on Vulkan): reads a SPIR-V shader made ahead of time by
 * ci/shader_pack.py and finds, by name, what the renderer has to connect: inputs, outputs, the block of loose
 * uniforms with the place of every member, and the samplers. The numbers (locations, bindings) sit in the SPIR-V as
 * plain words; the renderer overwrites them when it joins a vertex and a fragment shader into a program. */
#ifndef VKR_SPV_H
#define VKR_SPV_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char name[64]; int location; uint32_t loc_word; int comps; } SpvIO;
typedef struct {
  char name[96];
  int offset;        /* byte offset inside the block */
  int stride;        /* bytes from one array element to the next (0: not an array) */
  int count;         /* array elements (1: not an array) */
  int comps;         /* numbers per element: 1..4, or 16 for a 4x4 matrix (9 for 3x3 ...) */
  int cols, col_stride; /* matrix: columns and bytes from one to the next (else 0) */
  int is_int;
} SpvUni;
typedef struct { char name[96]; int kind; uint32_t set_word, bind_word; int count; } SpvSamp;   /* kind: 0 2D, 1 cube, 2 3D; +8 shadow */
typedef struct {
  uint32_t *w; size_t n;
  SpvIO in[40], out[40]; int nin, nout;
  SpvUni *uni; int nuni; int block_size; uint32_t block_set_word, block_bind_word; int has_block;
  SpvSamp samp[40]; int nsamp;
  int stage;                                   /* 0 vertex, 1 fragment (execution model 0 / 4) */
} SpvMod;

static void spv_free(SpvMod *m) { free(m->w); free(m->uni); memset(m, 0, sizeof *m); }

/* 0 on success. The words are copied. */
static int spv_parse(SpvMod *m, const uint32_t *words, size_t n) {
  memset(m, 0, sizeof *m);
  if (n < 5 || words[0] != 0x07230203u) return -1;
  uint32_t bound = words[3];
  if (bound == 0 || bound > (1u << 22)) return -1;
  m->w = malloc(n * 4); if (!m->w) return -1;
  memcpy(m->w, words, n * 4); m->n = n;
  /* per id: where its defining instruction is, its name, and the words of its decorations */
  uint32_t *def = calloc(bound, 4), *name = calloc(bound, 4), *loc = calloc(bound, 4), *set = calloc(bound, 4), *bind = calloc(bound, 4), *astride = calloc(bound, 4);
  if (!def || !name || !loc || !set || !bind || !astride) { free(def); free(name); free(loc); free(set); free(bind); free(astride); return -1; }
  uint32_t *w = m->w;
  int rc = 0;
  for (size_t i = 5; i < n;) {
    uint32_t op = w[i] & 0xFFFF, len = w[i] >> 16;
    if (!len || i + len > n) { rc = -1; break; }
    switch (op) {
      case 15: if (len > 1) m->stage = w[i + 1] == 0 ? 0 : 1; break;                       /* OpEntryPoint */
      case 5: if (w[i + 1] < bound) name[w[i + 1]] = (uint32_t)(i + 2); break;                /* OpName */
      case 71:                                                                               /* OpDecorate */
        if (len >= 4 && w[i + 1] < bound) {
          if (w[i + 2] == 30) loc[w[i + 1]] = (uint32_t)(i + 3);
          else if (w[i + 2] == 34) set[w[i + 1]] = (uint32_t)(i + 3);
          else if (w[i + 2] == 33) bind[w[i + 1]] = (uint32_t)(i + 3);
          else if (w[i + 2] == 6) astride[w[i + 1]] = w[i + 3];
        }
        break;
      default:
        if ((op >= 19 && op <= 33) || op == 43) { if (w[i + (op == 43 ? 2 : 1)] < bound) def[w[i + (op == 43 ? 2 : 1)]] = (uint32_t)i; }
        else if (op == 59 && len >= 4 && w[i + 2] < bound) def[w[i + 2]] = (uint32_t)i;      /* OpVariable */
    }
    i += len;
  }
  #define OPC(id) (def[id] ? (w[def[id]] & 0xFFFF) : 0)
  for (size_t i = 5; rc == 0 && i < n;) {
    uint32_t op = w[i] & 0xFFFF, len = w[i] >> 16;
    if (op == 59 && len >= 4) {
      uint32_t tptr = w[i + 1], id = w[i + 2], sc = w[i + 3];
      const char *nm = name[id] ? (const char *)&w[name[id]] : "";
      uint32_t t = (tptr < bound && OPC(tptr) == 32) ? w[def[tptr] + 3] : 0;                 /* OpTypePointer: id, class, type */
      if ((sc == 1 || sc == 3) && nm[0] && strncmp(nm, "gl_", 3)) {
        SpvIO *io = sc == 1 ? (m->nin < 40 ? &m->in[m->nin++] : 0) : (m->nout < 40 ? &m->out[m->nout++] : 0);
        if (io) {
          snprintf(io->name, sizeof io->name, "%s", nm);
          io->loc_word = loc[id]; io->location = loc[id] ? (int)w[loc[id]] : -1;
          io->comps = (t && OPC(t) == 23) ? (int)w[def[t] + 3] : 1;
        }
      } else if (sc == 0 && t) {                                                            /* UniformConstant: a sampler (or an array of them) */
        uint32_t tt = t; int cnt = 1;
        if (OPC(tt) == 28) { uint32_t lc = w[def[tt] + 3]; cnt = (lc < bound && OPC(lc) == 43) ? (int)w[def[lc] + 3] : 1; tt = w[def[tt] + 2]; }
        if (OPC(tt) == 27 && m->nsamp < 40 && bind[id]) {                                    /* without a binding: not a sampler of the program's interface */                                                /* OpTypeSampledImage: id, image type */
          uint32_t img = w[def[tt] + 2];
          SpvSamp *s = &m->samp[m->nsamp++];
          snprintf(s->name, sizeof s->name, "%s", nm);
          int dim = OPC(img) == 25 ? (int)w[def[img] + 3] : 1, depth = OPC(img) == 25 ? (int)w[def[img] + 4] : 0;
          s->kind = (dim == 3 ? 1 : dim == 2 ? 2 : 0) + (depth == 1 ? 8 : 0);
          s->set_word = set[id]; s->bind_word = bind[id]; s->count = cnt;
        }
      } else if (sc == 2 && t && OPC(t) == 30 && !m->has_block) {                            /* Uniform: the block of loose uniforms */
        m->has_block = 1; m->block_set_word = set[id]; m->block_bind_word = bind[id];
        uint32_t st = t, nmem = (w[def[st]] >> 16) - 2;
        m->uni = calloc(nmem ? nmem : 1, sizeof *m->uni);
        if (!m->uni) { rc = -1; break; }
        for (size_t k = 5; k < n;) {                                                         /* member names and offsets of this struct */
          uint32_t o2 = w[k] & 0xFFFF, l2 = w[k] >> 16;
          if (!l2) break;
          if (o2 == 6 && w[k + 1] == st && w[k + 2] < nmem) snprintf(m->uni[w[k + 2]].name, sizeof m->uni[0].name, "%s", (const char *)&w[k + 3]);
          else if (o2 == 72 && l2 >= 5 && w[k + 1] == st && w[k + 2] < nmem) {
            if (w[k + 3] == 35) m->uni[w[k + 2]].offset = (int)w[k + 4];
            else if (w[k + 3] == 7) m->uni[w[k + 2]].col_stride = (int)w[k + 4];
          }
          k += l2;
        }
        for (uint32_t k = 0; k < nmem; k++) {
          SpvUni *u = &m->uni[k];
          uint32_t mt = w[def[st] + 2 + k];
          u->count = 1; u->comps = 1;
          if (OPC(mt) == 28) {                                                               /* OpTypeArray: id, element, length */
            uint32_t lc = w[def[mt] + 3];
            u->count = (lc < bound && OPC(lc) == 43) ? (int)w[def[lc] + 3] : 1;
            u->stride = (int)astride[mt];
            mt = w[def[mt] + 2];
          }
          if (OPC(mt) == 24) { u->cols = (int)w[def[mt] + 3]; uint32_t ct = w[def[mt] + 2]; int rows = OPC(ct) == 23 ? (int)w[def[ct] + 3] : 4; u->comps = u->cols * rows; if (!u->col_stride) u->col_stride = 16; mt = OPC(ct) == 23 ? w[def[ct] + 2] : ct; }
          else if (OPC(mt) == 23) { u->comps = (int)w[def[mt] + 3]; mt = w[def[mt] + 2]; }
          u->is_int = OPC(mt) == 21 || OPC(mt) == 20;
          int one = u->cols ? u->cols * u->col_stride : u->comps * 4;
          int end = u->offset + (u->count > 1 ? u->stride * (u->count - 1) + one : one);
          if (end > m->block_size) m->block_size = end;
        }
        m->nuni = (int)nmem;
      }
    }
    if (!len) break;
    i += len;
  }
  #undef OPC
  free(def); free(name); free(loc); free(set); free(bind); free(astride);
  if (rc) spv_free(m);
  return rc;
}
#endif

/* The game's data files, fetched by the app itself: a list of pieces (each one a file of a release on GitHub, at most
 * 1 GiB), written one after the other into the data files, each piece checked against its SHA-256 before the next one
 * starts. A fetch that was stopped (app closed, network gone, phone off) goes on where it was: what is already on the
 * device is read again and checked, not downloaded again. Nothing here knows about Android or about networks: the
 * bytes come from a callback (the app gives java.net through JNI, runtime ../../data/http_jni.c; tests give files). */
#ifndef RECOMP_FETCH_FILES_H
#define RECOMP_FETCH_FILES_H
#include <stddef.h>
#include <stdint.h>

typedef struct FetchPiece {
  const char *file;      /* the data file this piece belongs to; pieces of one file follow each other, in order */
  const char *asset;     /* name of the piece on the server */
  uint64_t size;
  const char *sha256;    /* 64 hex digits */
} FetchPiece;

/* Reads n bytes of `asset` starting at byte `off`. Returns how many it could read; fewer than n means it gave up
 * (told to stop, or the network stayed down). */
typedef int64_t (*FetchRead)(void *ctx, const char *asset, uint64_t off, void *buf, size_t n);
/* Called often. done/total: bytes of all files. checking: 1 while bytes already on the device are read again.
 * Returns nonzero to stop. */
typedef int (*FetchProgress)(void *ctx, const char *file, uint64_t done, uint64_t total, int checking);

uint64_t fetch_total(const FetchPiece *p, int n);
uint64_t fetch_have(const FetchPiece *p, int n, const char *dir);       /* bytes on the device already (whole files and parts) */
int fetch_complete(const FetchPiece *p, int n, const char *dir);        /* every file there with its full length */
int fetch_started(const FetchPiece *p, int n, const char *dir);         /* a part of some file is there */
/* 0: every file is there and checked. 1: stopped (asked to, or the reader gave up): call again to go on.
 * -1: cannot go on (err says why): no room, a file cannot be written, a piece arrived wrong three times. */
int fetch_files(const FetchPiece *p, int n, const char *dir, FetchRead rd, void *rctx, FetchProgress pg, void *pctx, char *err, size_t errn);
void fetch_sha256_hex(const void *data, size_t n, char hex[65]);        /* for tests */
#endif

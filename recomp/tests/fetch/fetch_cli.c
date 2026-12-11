/* Command-line use of the app's data fetch (android/game/fetch_files.c), for tests:
 *   fetch_cli <list> <source> <dest dir>
 * <list>: text, one piece per line: "<sha256> <bytes> <asset> <file>".
 * <source>: a folder that holds the assets, or "jni:https://.../" (built with -DWITH_JVM): the very network code of
 *   the Android app (data/http_jni.c: java.net.HttpURLConnection reached by JNI), on this machine's Java.
 * Environment, to behave as a bad day would:
 *   FETCH_STOP_AT=<bytes>     stop (as when the app is closed) once that many bytes of all files are there
 *   FETCH_FAIL_AT=<bytes>     the source gives up once after it delivered that many bytes (as a network that went away)
 *   FETCH_FLIP_AT=<bytes>     one byte delivered wrong, once, at that position of the bytes delivered */
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "fetch_files.h"

static const char *g_src;
static uint64_t g_delivered, g_fail_at, g_flip_at, g_stop_at, g_calls, g_checked, g_fetched;
static int64_t rd_dir(void *ctx, const char *asset, uint64_t off, void *buf, size_t n) {
  (void)ctx;
  char p[1024];
  snprintf(p, sizeof p, "%s/%s", g_src, asset);
  g_calls++;
  if (g_fail_at && g_delivered >= g_fail_at) { g_fail_at = 0; return 0; }
  int fd = open(p, O_RDONLY);
  if (fd < 0) return 0;
  size_t got = 0;
  while (got < n) {
    ssize_t k = pread(fd, (char *)buf + got, n - got, (off_t)(off + got));
    if (k <= 0) break;
    got += (size_t)k;
  }
  close(fd);
  if (g_flip_at && g_delivered <= g_flip_at && g_flip_at < g_delivered + got) { ((unsigned char *)buf)[g_flip_at - g_delivered] ^= 0x10; g_flip_at = 0; }
  g_delivered += got;
  return (int64_t)got;
}
#ifdef WITH_JVM
#include "http_jni.h"
static HttpJni g_http;
static JavaVM *g_vm;
static volatile int g_http_stop;
static char g_asset[256];
static uint64_t g_conn, g_netfail;
static void http_log(const char *line) { fprintf(stderr, "  %s\n", line); }
static int64_t rd_jni(void *ctx, const char *asset, uint64_t off, void *buf, size_t n) {
  (void)ctx;
  g_calls++;
  if (g_fail_at && g_delivered >= g_fail_at) { g_fail_at = 0; return 0; }
  if (strcmp(asset, g_asset)) {
    char url[700];
    if (g_asset[0]) { g_conn += g_http.connections; g_netfail += g_http.failures; http_jni_close(&g_http); }
    snprintf(url, sizeof url, "%s%s", g_src, asset);
    http_jni_init(&g_http, g_vm, url, &g_http_stop, http_log);
    snprintf(g_asset, sizeof g_asset, "%s", asset);
  }
  int64_t got = http_jni_read_at(&g_http, off, buf, n);
  if (got > 0) g_delivered += (uint64_t)got;
  return got;
}
#endif
static time_t g_t;
static int prog(void *ctx, const char *file, uint64_t done, uint64_t total, int checking) {
  (void)ctx;
  time_t t = time(0);
  if (checking) g_checked += 1; else g_fetched += 1;
  if (t - g_t >= 20) { g_t = t; fprintf(stderr, "  %s: %llu of %llu MiB%s\n", file, (unsigned long long)(done >> 20), (unsigned long long)(total >> 20), checking ? " (reading again what is there)" : ""); }
  return g_stop_at && !checking && done >= g_stop_at;
}
int main(int argc, char **argv) {
  if (argc < 4) { fprintf(stderr, "usage: %s list source dest\n", argv[0]); return 64; }
  static FetchPiece pieces[64];
  static char text[64][4][160];
  int n = 0;
  FILE *f = fopen(argv[1], "r");
  if (!f) { perror(argv[1]); return 66; }
  unsigned long long size;
  while (n < 64 && fscanf(f, "%159s %llu %159s %159s", text[n][0], &size, text[n][1], text[n][2]) == 4) {
    pieces[n].sha256 = text[n][0]; pieces[n].size = size; pieces[n].asset = text[n][1]; pieces[n].file = text[n][2]; n++;
  }
  fclose(f);
  FetchRead rd = rd_dir;
  g_src = argv[2];
  if (!strncmp(argv[2], "jni:", 4)) {
#ifdef WITH_JVM
    JNIEnv *env;
    JavaVMInitArgs args;
    memset(&args, 0, sizeof args);
    args.version = JNI_VERSION_1_6;
    if (JNI_CreateJavaVM(&g_vm, (void **)&env, &args) != JNI_OK) { fprintf(stderr, "no Java here\n"); return 69; }
    g_src = argv[2] + 4; rd = rd_jni;
#else
    fprintf(stderr, "built without -DWITH_JVM\n"); return 64;
#endif
  }
  if (getenv("FETCH_STOP_AT")) g_stop_at = strtoull(getenv("FETCH_STOP_AT"), 0, 10);
  if (getenv("FETCH_FAIL_AT")) g_fail_at = strtoull(getenv("FETCH_FAIL_AT"), 0, 10);
  if (getenv("FETCH_FLIP_AT")) g_flip_at = strtoull(getenv("FETCH_FLIP_AT"), 0, 10);
  char err[256] = "";
  time_t t0 = time(0);
  mkdir(argv[3], 0755);
  uint64_t before = fetch_have(pieces, n, argv[3]);
  int rc = fetch_files(pieces, n, argv[3], rd, 0, prog, 0, err, sizeof err);
  printf("result %d%s%s; %d pieces, %llu bytes in all; on the device before %llu, now %llu; delivered by the source in this run %llu bytes; %ld s; complete: %s\n", rc, err[0] ? ": " : "", err, n,
         (unsigned long long)fetch_total(pieces, n), (unsigned long long)before, (unsigned long long)fetch_have(pieces, n, argv[3]), (unsigned long long)g_delivered, (long)(time(0) - t0),
         fetch_complete(pieces, n, argv[3]) ? "yes" : "no");
#ifdef WITH_JVM
  if (rd == rd_jni) printf("java.net client: %llu connections, %llu failures%s%s\n", (unsigned long long)(g_conn + g_http.connections), (unsigned long long)(g_netfail + g_http.failures),
                           g_http.last_error[0] ? ", last error: " : "", g_http.last_error);
#endif
  return rc < 0 ? 2 : rc;
}

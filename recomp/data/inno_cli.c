/* Command-line use of the extractor (CI and tests):
 *   inno_cli <installer.zip | https://...> <dest dir> [layout.txt]
 * With a link, the zip is read from the network as it is unpacked and never stored: through the
 * curl program, or, with "jni:https://..." (built with -DWITH_JVM), through the very code the
 * Android app uses (http_jni.c: java.net.HttpURLConnection reached by JNI) on a desktop Java.
 * With a third argument the layout comes from that text file instead of the built-in one. */
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "inno_data.h"

static int g_fd;
static uint64_t g_last = ~0ull, g_seeks, g_bytes;
static int64_t rd(void *ctx, uint64_t off, void *buf, size_t n) {
  (void)ctx;
  if (off != g_last) g_seeks++;
  size_t got = 0;
  while (got < n) {
    ssize_t k = pread(g_fd, (char *)buf + got, n - got, (off_t)(off + got));
    if (k <= 0) break;
    got += (size_t)k;
  }
  g_last = off + got; g_bytes += got;
  return (int64_t)got;
}
/* the same reading over the network: one connection that is read in order; a new one whenever
 * the wanted place is not the next byte, or the connection fails */
static const char *g_url;
static FILE *g_pipe;
static uint64_t g_pipe_pos, g_retries;
static int64_t rd_url(void *ctx, uint64_t off, void *buf, size_t n) {
  (void)ctx;
  size_t got = 0;
  for (int attempt = 0; got < n && attempt < 6; attempt++) {
    if (!g_pipe || g_pipe_pos != off + got) {
      if (g_pipe) pclose(g_pipe);
      char cmd[1024];
      snprintf(cmd, sizeof cmd, "curl -sS --fail --connect-timeout 30 --speed-time 60 --speed-limit 1000 -r %llu- '%s'", (unsigned long long)(off + got), g_url);
      g_pipe = popen(cmd, "r");
      g_pipe_pos = off + got; g_seeks++;
      if (!g_pipe) return (int64_t)got;
    }
    size_t k = fread((char *)buf + got, 1, n - got, g_pipe);
    got += k; g_pipe_pos += k; g_bytes += k;
    if (got < n) { pclose(g_pipe); g_pipe = 0; g_retries++; sleep(2 + 2 * attempt); }
  }
  return (int64_t)got;
}
#ifdef WITH_JVM
#include "http_jni.h"
static HttpJni g_http;
static volatile int g_http_stop;
static void http_log(const char *line) { fprintf(stderr, "  %s\n", line); }
static int jvm_source(const char *url) {
  JavaVM *vm; JNIEnv *env;
  JavaVMInitArgs args;
  memset(&args, 0, sizeof args);
  args.version = JNI_VERSION_1_6;
  if (JNI_CreateJavaVM(&vm, (void **)&env, &args) != JNI_OK) return -1;
  http_jni_init(&g_http, vm, url, &g_http_stop, http_log);
  return 0;
}
#endif
static time_t g_t;
static uint64_t g_stop;      /* test: stop once this many compressed bytes were consumed */
static int prog(void *ctx, const char *file, uint64_t done, uint64_t total) {
  (void)ctx;
  time_t t = time(0);
  if (t - g_t >= 20) { g_t = t; fprintf(stderr, "  %s: %llu of %llu MiB\n", file, (unsigned long long)(done >> 20), (unsigned long long)(total >> 20)); }
  return g_stop && done >= g_stop;
}
int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: %s installer.zip dest [layout.txt]\n", argv[0]); return 64; }
  static char text[8192];
  const char *lt = inno_demo_layout_text;
  if (argc > 3) {
    FILE *f = fopen(argv[3], "r");
    if (!f) { perror(argv[3]); return 66; }
    text[fread(text, 1, sizeof text - 1, f)] = 0;
    fclose(f);
    lt = text;
  }
  InnoLayout l;
  if (inno_layout_parse(lt, &l)) { fprintf(stderr, "bad layout\n"); return 65; }
  int net = !strncmp(argv[1], "http", 4), jni = !strncmp(argv[1], "jni:", 4);
  InnoSrc src = {net ? rd_url : rd, 0};
  if (net) g_url = argv[1];
  else if (jni) {
#ifdef WITH_JVM
    if (jvm_source(argv[1] + 4)) { fprintf(stderr, "no Java here\n"); return 69; }
    src.read_at = http_jni_read_at; src.ctx = &g_http;
#else
    fprintf(stderr, "built without -DWITH_JVM\n"); return 64;
#endif
  } else {
    g_fd = open(argv[1], O_RDONLY);
    if (g_fd < 0) { perror(argv[1]); return 66; }
  }
  if (getenv("INNO_STOP_AT")) g_stop = strtoull(getenv("INNO_STOP_AT"), 0, 10);
  if (getenv("INNO_SAVE_EVERY")) inno_checkpoint_every = strtoull(getenv("INNO_SAVE_EVERY"), 0, 10);
  char err[256] = "";
  time_t t0 = time(0);
  int rc = inno_extract(&src, &l, argv[2], prog, 0, err, sizeof err);
  printf("result %d%s%s; %d files, %llu compressed bytes -> %llu bytes; read %llu bytes of the zip in %llu separate runs (%llu after a failure); %ld s; complete: %s\n", rc, err[0] ? ": " : "", err,
         l.nfiles, (unsigned long long)inno_total_bytes(&l), (unsigned long long)inno_unpacked_bytes(&l), (unsigned long long)g_bytes, (unsigned long long)g_seeks, (unsigned long long)g_retries, (long)(time(0) - t0),
         inno_complete(&l, argv[2]) ? "yes" : "no");
#ifdef WITH_JVM
  if (jni) printf("java.net client: %llu bytes over %llu connections, %llu failures, file size stated by the server %llu%s%s\n", (unsigned long long)g_http.bytes, (unsigned long long)g_http.connections,
                  (unsigned long long)g_http.failures, (unsigned long long)g_http.total, g_http.last_error[0] ? ", last error: " : "", g_http.last_error);
#endif
  return rc ? 1 : 0;
}

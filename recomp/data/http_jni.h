/* Reads a file over HTTPS by byte position, using the platform's own HTTPS client
 * (java.net.HttpURLConnection, reached through JNI: the package has no Java code).
 * Meant for inno_extract(): one connection is read in order; a new one is opened whenever the
 * wanted position is not the next byte or the connection breaks, at the position reached. */
#ifndef RECOMP_HTTP_JNI_H
#define RECOMP_HTTP_JNI_H
#include <jni.h>
#include <stddef.h>
#include <stdint.h>

typedef struct HttpJni {
  JavaVM *vm;
  char url[512];
  volatile int *stop;             /* set to nonzero by the owner to give up */
  void (*log)(const char *line);  /* may be 0 */
  /* state */
  jobject conn, stream, array;    /* global references */
  uint64_t pos;                   /* position of the next byte of the open stream */
  uint64_t total;                 /* size of the whole file as the server states it (0 = not known yet) */
  uint64_t connections, failures, bytes;
  char last_error[200];
  int waiting;                    /* seconds until the next attempt, while the network is down */
} HttpJni;

void http_jni_init(HttpJni *h, JavaVM *vm, const char *url, volatile int *stop, void (*log)(const char *line));
int64_t http_jni_read_at(void *ctx, uint64_t off, void *buf, size_t n);     /* ctx is the HttpJni */
void http_jni_close(HttpJni *h);
#endif

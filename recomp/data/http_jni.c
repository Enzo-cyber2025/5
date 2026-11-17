/* See http_jni.h. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "http_jni.h"

#define CHUNK (256 * 1024)
#define MAX_FAILS 60                 /* in a row; with the waits below that is about half an hour without network */

void http_jni_init(HttpJni *h, JavaVM *vm, const char *url, volatile int *stop, void (*log)(const char *line)) {
  memset(h, 0, sizeof *h);
  h->vm = vm; h->stop = stop; h->log = log;
  snprintf(h->url, sizeof h->url, "%s", url);
}
static JNIEnv *env_of(HttpJni *h) {
  JNIEnv *env = 0;
  if ((*h->vm)->GetEnv(h->vm, (void **)&env, JNI_VERSION_1_6) == JNI_OK) return env;
  if ((*h->vm)->AttachCurrentThread(h->vm, (void *)&env, 0) == JNI_OK) return env;
  return 0;
}
/* Clears a pending Java exception; keeps its text. Returns 1 when there was one. */
static int failed(JNIEnv *env, HttpJni *h, const char *what) {
  if (!(*env)->ExceptionCheck(env)) return 0;
  jthrowable ex = (*env)->ExceptionOccurred(env);
  (*env)->ExceptionClear(env);
  snprintf(h->last_error, sizeof h->last_error, "%s", what);
  if (ex) {
    jclass oc = (*env)->FindClass(env, "java/lang/Object");
    jmethodID ts = oc ? (*env)->GetMethodID(env, oc, "toString", "()Ljava/lang/String;") : 0;
    jstring s = ts ? (jstring)(*env)->CallObjectMethod(env, ex, ts) : 0;
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); s = 0; }
    if (s) {
      const char *c = (*env)->GetStringUTFChars(env, s, 0);
      if (c) { snprintf(h->last_error, sizeof h->last_error, "%s: %s", what, c); (*env)->ReleaseStringUTFChars(env, s, c); }
    }
  }
  return 1;
}
static void drop(JNIEnv *env, HttpJni *h) {
  if (h->stream) {
    jmethodID close = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, h->stream), "close", "()V");
    if (close) (*env)->CallVoidMethod(env, h->stream, close);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteGlobalRef(env, h->stream); h->stream = 0;
  }
  if (h->conn) {
    jmethodID dis = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, h->conn), "disconnect", "()V");
    if (dis) (*env)->CallVoidMethod(env, h->conn, dis);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteGlobalRef(env, h->conn); h->conn = 0;
  }
}
/* Opens the file at byte `off`. 0 = ok. */
static int open_at(JNIEnv *env, HttpJni *h, uint64_t off) {
  drop(env, h);
  if ((*env)->PushLocalFrame(env, 32) != 0) { (*env)->ExceptionClear(env); return -1; }
  int rc = -1;
  char range[64];
  snprintf(range, sizeof range, "bytes=%llu-", (unsigned long long)off);
  jclass ucls = (*env)->FindClass(env, "java/net/URL");
  jclass hcls = ucls ? (*env)->FindClass(env, "java/net/HttpURLConnection") : 0;
  if (failed(env, h, "java.net") || !hcls) goto out;
  jmethodID ctor = (*env)->GetMethodID(env, ucls, "<init>", "(Ljava/lang/String;)V");
  jmethodID openc = (*env)->GetMethodID(env, ucls, "openConnection", "()Ljava/net/URLConnection;");
  jmethodID setp = (*env)->GetMethodID(env, hcls, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
  jmethodID setct = (*env)->GetMethodID(env, hcls, "setConnectTimeout", "(I)V");
  jmethodID setrt = (*env)->GetMethodID(env, hcls, "setReadTimeout", "(I)V");
  jmethodID code = (*env)->GetMethodID(env, hcls, "getResponseCode", "()I");
  jmethodID gets = (*env)->GetMethodID(env, hcls, "getInputStream", "()Ljava/io/InputStream;");
  jmethodID geth = (*env)->GetMethodID(env, hcls, "getHeaderField", "(Ljava/lang/String;)Ljava/lang/String;");
  if (failed(env, h, "java.net methods") || !ctor || !openc || !setp || !setct || !setrt || !code || !gets || !geth) goto out;
  jobject url = (*env)->NewObject(env, ucls, ctor, (*env)->NewStringUTF(env, h->url));
  if (failed(env, h, "link") || !url) goto out;
  jobject conn = (*env)->CallObjectMethod(env, url, openc);
  if (failed(env, h, "connection") || !conn) goto out;
  (*env)->CallVoidMethod(env, conn, setct, 30000);
  (*env)->CallVoidMethod(env, conn, setrt, 60000);
  (*env)->CallVoidMethod(env, conn, setp, (*env)->NewStringUTF(env, "Range"), (*env)->NewStringUTF(env, range));
  (*env)->CallVoidMethod(env, conn, setp, (*env)->NewStringUTF(env, "Accept-Encoding"), (*env)->NewStringUTF(env, "identity"));
  (*env)->CallVoidMethod(env, conn, setp, (*env)->NewStringUTF(env, "User-Agent"), (*env)->NewStringUTF(env, "ETS2DemoR/1 (Android)"));
  if (failed(env, h, "request")) goto out;
  h->conn = (*env)->NewGlobalRef(env, conn);
  jint status = (*env)->CallIntMethod(env, conn, code);
  if (failed(env, h, "sem resposta do servidor")) goto out;
  if (status != 206 && !(status == 200 && off == 0)) {
    snprintf(h->last_error, sizeof h->last_error, "o servidor respondeu %d", (int)status);
    goto out;
  }
  /* "Content-Range: bytes 123-999/1000" tells the size of the whole file */
  jstring cr = (jstring)(*env)->CallObjectMethod(env, conn, geth, (*env)->NewStringUTF(env, status == 206 ? "Content-Range" : "Content-Length"));
  if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); cr = 0; }
  if (cr) {
    const char *c = (*env)->GetStringUTFChars(env, cr, 0);
    if (c) {
      const char *num = c;
      if (status == 206) { num = strchr(c, '/'); if (num) num++; }
      unsigned long long t = 0;
      if (num && sscanf(num, "%llu", &t) == 1) h->total = t;
      (*env)->ReleaseStringUTFChars(env, cr, c);
    }
  }
  jobject st = (*env)->CallObjectMethod(env, conn, gets);
  if (failed(env, h, "sem dados do servidor") || !st) goto out;
  h->stream = (*env)->NewGlobalRef(env, st);
  if (!h->array) {
    jbyteArray a = (*env)->NewByteArray(env, CHUNK);
    if (failed(env, h, "memory") || !a) goto out;
    h->array = (*env)->NewGlobalRef(env, a);
  }
  h->pos = off; h->connections++;
  rc = 0;
out:
  (*env)->PopLocalFrame(env, 0);
  if (rc) drop(env, h);
  return rc;
}

int64_t http_jni_read_at(void *ctx, uint64_t off, void *buf, size_t n) {
  HttpJni *h = ctx;
  JNIEnv *env = env_of(h);
  if (!env) { snprintf(h->last_error, sizeof h->last_error, "no Java environment on this thread"); return 0; }
  size_t got = 0;
  int fails = 0;
  jmethodID read = 0;
  while (got < n) {
    if (h->stop && *h->stop) break;
    if (!h->stream || h->pos != off + got) {
      read = 0;
      if (open_at(env, h, off + got)) goto again;
    }
    if (!read) {
      read = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, h->stream), "read", "([BII)I");
      if (failed(env, h, "stream") || !read) { drop(env, h); goto again; }
    }
    {
      size_t want = n - got < CHUNK ? n - got : CHUNK;
      jint k = (*env)->CallIntMethod(env, h->stream, read, h->array, 0, (jint)want);
      if (failed(env, h, "a conexao caiu")) { drop(env, h); goto again; }
      if (k <= 0) { snprintf(h->last_error, sizeof h->last_error, "o servidor fechou a conexao"); drop(env, h); goto again; }
      (*env)->GetByteArrayRegion(env, (jbyteArray)h->array, 0, k, (jbyte *)buf + got);
      got += (size_t)k; h->pos += (uint64_t)k; h->bytes += (uint64_t)k;
      fails = 0; h->waiting = 0;
      continue;
    }
  again:
    h->failures++;
    if (++fails > MAX_FAILS) break;
    if (h->log) { char line[300]; snprintf(line, sizeof line, "network: %s (attempt %d, at byte %llu)", h->last_error, fails, (unsigned long long)(off + got)); h->log(line); }
    int wait = fails < 6 ? 2 * fails : 30;
    for (h->waiting = wait; h->waiting > 0 && !(h->stop && *h->stop); h->waiting--) sleep(1);
  }
  return (int64_t)got;
}

void http_jni_close(HttpJni *h) {
  JNIEnv *env = env_of(h);
  if (!env) return;
  drop(env, h);
  if (h->array) { (*env)->DeleteGlobalRef(env, h->array); h->array = 0; }
}

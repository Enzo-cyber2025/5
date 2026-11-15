/* Android host for a statically recompiled Windows x86-64 program (no Java code).
 * The original .exe is embedded only as data (its .rdata/.data sections are the program's
 * initial memory); every instruction that runs is the C the recompiler generated, compiled
 * for this device's CPU. Vulkan calls made by the program go to the device's Vulkan driver
 * and its window is the activity's surface.
 *
 * Each run's console output is compared, byte for byte, with what the ORIGINAL executable
 * printed when its x86 machine code was executed on a PC (recorded at build time). */
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/window.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "rt_host.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RECOMP", __VA_ARGS__)
extern const unsigned char pe_blob[], pe_blob_end[];
extern const unsigned char expected_blob[], expected_blob_end[];

static pthread_t g_thread;
static int g_started;
static volatile int g_stop;
static char g_dir[512];
static char *g_out;
static size_t g_len, g_cap;

static void capture(void *ctx, const void *data, size_t n) {
  (void)ctx;
  if (g_len + n > g_cap) { g_cap = (g_len + n) * 2 + 4096; g_out = realloc(g_out, g_cap); }
  memcpy(g_out + g_len, data, n);
  g_len += n;
}

static void *worker(void *arg) {
  (void)arg;
  size_t want = (size_t)(expected_blob_end - expected_blob);
  int identical_runs = 0;
  for (int run = 0; !g_stop && run < 400; run++) {
    g_len = 0;
    int code = rt_run(pe_blob, (size_t)(pe_blob_end - pe_blob), capture, 0, "g01_scene.exe show");
    int same = g_len == want && memcmp(g_out, expected_blob, want) == 0;
    identical_runs += same;
    LOGI("RECOMP_RESULT run=%d exit=%d output_bytes=%zu expected_bytes=%zu identical=%d", run, code, g_len, want, same);
    if (run == 0 || !same) {
      char path[600];
      snprintf(path, sizeof path, "%s/output.txt", g_dir);
      FILE *f = fopen(path, "wb");
      if (f) { fwrite(g_out, 1, g_len, f); fclose(f); }
    }
    char path[600];
    snprintf(path, sizeof path, "%s/result.json", g_dir);
    FILE *f = fopen(path, "wb");
    if (f) {
      fprintf(f, "{\"runs\": %d, \"identical_runs\": %d, \"last_exit\": %d, \"output_bytes\": %zu, \"expected_bytes\": %zu, \"abi\": \"%s\"}\n",
              run + 1, identical_runs, code, g_len, want,
#if defined(__aarch64__)
              "arm64-v8a"
#elif defined(__x86_64__)
              "x86_64"
#else
              "other"
#endif
      );
      fclose(f);
    }
    if (code != 0 && !same) break;
  }
  return 0;
}

static void on_window_created(ANativeActivity *a, ANativeWindow *w) {
  (void)a;
  rt_host_window = w;
  LOGI("RECOMP_WINDOW %dx%d", ANativeWindow_getWidth(w), ANativeWindow_getHeight(w));
  if (!g_started) {
    g_started = 1;
    g_stop = 0;
    pthread_create(&g_thread, 0, worker, 0);
  }
}
static void on_window_destroyed(ANativeActivity *a, ANativeWindow *w) {
  (void)a; (void)w;
  if (g_started) {
    g_stop = 1;
    pthread_join(g_thread, 0);
    g_started = 0;
  }
  rt_host_window = 0;
}

/* Full screen without system bars (the program's window is the whole screen, as on the PC).
 * The only Java API the app touches: View.setSystemUiVisibility, called through JNI. */
static void hide_system_bars(ANativeActivity *a) {
  JNIEnv *env = a->env;
  jobject win = 0, decor = 0;
  jmethodID m = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, a->clazz), "getWindow", "()Landroid/view/Window;");
  if (m) win = (*env)->CallObjectMethod(env, a->clazz, m);
  if (win && !(*env)->ExceptionCheck(env)) {
    m = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, win), "getDecorView", "()Landroid/view/View;");
    if (m) decor = (*env)->CallObjectMethod(env, win, m);
  }
  if (decor && !(*env)->ExceptionCheck(env)) {
    m = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, decor), "setSystemUiVisibility", "(I)V");
    /* LAYOUT_STABLE | LAYOUT_HIDE_NAVIGATION | LAYOUT_FULLSCREEN | HIDE_NAVIGATION | FULLSCREEN | IMMERSIVE_STICKY */
    if (m) (*env)->CallVoidMethod(env, decor, m, 0x1706);
  }
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
}
static void on_focus(ANativeActivity *a, int focused) {
  if (focused) hide_system_bars(a);
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity *a, void *saved, size_t saved_size) {
  (void)saved; (void)saved_size;
  snprintf(g_dir, sizeof g_dir, "%s", a->internalDataPath ? a->internalDataPath : "/data/local/tmp");
  mkdir(g_dir, 0700);
  rt_host_file_dir = g_dir;
  a->callbacks->onNativeWindowCreated = on_window_created;
  a->callbacks->onNativeWindowDestroyed = on_window_destroyed;
  a->callbacks->onWindowFocusChanged = on_focus;
  ANativeActivity_setWindowFlags(a, AWINDOW_FLAG_FULLSCREEN | AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
  hide_system_bars(a);
  LOGI("RECOMP_HOST cpu=%s",
#if defined(__aarch64__)
       "arm64-v8a"
#elif defined(__x86_64__)
       "x86_64"
#else
       "other"
#endif
  );
  LOGI("recompiled program: %zu bytes of original image embedded as data, files in %s", (size_t)(pe_blob_end - pe_blob), g_dir);
}

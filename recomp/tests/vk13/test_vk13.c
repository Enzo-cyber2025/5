/* Checks, without a graphics processor, of the two pieces that make the app draw through Vulkan 1.3 or newer:
 *   1. runtime/vk_version.h: the Mesa way (OpenGL on Vulkan) is taken only when loader and device are new enough;
 *   2. runtime/vk_pass.c: it passes the calls on and reports versions, Vulkan 1.3 features and Vulkan 1.3 commands.
 * The "device" is tests/vk13/fake_vulkan.c. This program plays the part Mesa plays in the app.
 * Run: tests/vk13/run.sh <work dir>.   usage: test_vk13 <fake library> <pass-through library> */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void glog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fprintf(stderr, "[gl] "); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
#include "vk_version.h"

static int g_checks, g_bad;
static void check(int ok, const char *what, ...) {
  char line[300]; va_list ap; va_start(ap, what); vsnprintf(line, sizeof line, what, ap); va_end(ap);
  g_checks++;
  if (!ok) { g_bad++; printf("WRONG: %s\n", line); } else printf("ok: %s\n", line);
}
typedef void (*vk_fn)(void);
typedef uintptr_t (*fn6)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: test_vk13 <fake library> <pass-through library>\n"); return 2; }
  void *fake = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!fake) { fprintf(stderr, "%s\n", dlerror()); return 2; }
  int (*live)(void) = (int (*)(void))dlsym(fake, "fake_instances_live");
  int (*made)(void) = (int (*)(void))dlsym(fake, "fake_instances_made");
  unsigned long (*calls)(const char *) = (unsigned long (*)(const char *))dlsym(fake, "fake_calls");

  /* ---- 1. the version check ---- */
  static const struct { const char *loader, *device, *min; int want; } T[] = {
    {"1.3.0", "1.3.250", 0, 1},      /* the usual phone of 2023 and later */
    {"1.4.0", "1.4.303", 0, 1},      /* newer than asked for: taken */
    {"1.3.0", "1.2.170", 0, 0},      /* old device */
    {"1.1.0", "1.3.250", 0, 0},      /* new device behind an old loader: Mesa would work at 1.1 */
    {"1.0.0", "1.0.3", 0, 0},
    {"1.1.0", "1.1.128", "1.1", 1},  /* RECOMP_VK_MIN lowers the bar */
    {"1.3.0", "1.3.275", "1.4", 0},  /* and raises it */
    {"1.3.0", "1.3.0", 0, 1},        /* exactly 1.3.0 */
  };
  for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
    setenv("FAKE_VK_LOADER", T[i].loader, 1); setenv("FAKE_VK_DEVICE", T[i].device, 1);
    if (T[i].min) setenv("RECOMP_VK_MIN", T[i].min, 1); else unsetenv("RECOMP_VK_MIN");
    g_vk_too_old = 0; g_vk_probed = 0;
    int before = made();
    int got = vk_version_ok(fake);
    check(got == T[i].want, "loader %s, device %s, lowest accepted %s: Mesa on Vulkan %s", T[i].loader, T[i].device, T[i].min ? T[i].min : "1.3 (default)", T[i].want ? "used" : "not used");
    check(live() == 0 && made() == before + 1, "  the instance made for the question was destroyed again");
  }
  unsetenv("RECOMP_VK_MIN");

  /* ---- 2. the pass-through, with this program in Mesa's place ---- */
  setenv("FAKE_VK_LOADER", "1.3.0", 1); setenv("FAKE_VK_DEVICE", "1.3.250", 1);
  void *pass = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
  if (!pass) { fprintf(stderr, "%s\n", dlerror()); return 2; }
  int (*init)(void *) = (int (*)(void *))dlsym(pass, "vkpass_init");
  void (*report)(const char *) = (void (*)(const char *))dlsym(pass, "vkpass_report");
  void (*versions)(unsigned *, unsigned *, unsigned *) = (void (*)(unsigned *, unsigned *, unsigned *))dlsym(pass, "vkpass_versions");
  vk_fn (*gipa)(void *, const char *) = (vk_fn (*)(void *, const char *))dlsym(pass, "vkGetInstanceProcAddr");
  vk_fn (*gdpa)(void *, const char *) = (vk_fn (*)(void *, const char *))dlsym(pass, "vkGetDeviceProcAddr");
  check(init && report && versions && gipa && gdpa && init(fake) == 1, "pass-through loaded on top of the stand-in device");
  uint32_t lv = 0;
  ((int (*)(uint32_t *))gipa(0, "vkEnumerateInstanceVersion"))(&lv);
  struct { uint32_t sType; const void *pNext; const char *name; uint32_t appv; const char *engine; uint32_t engv, api; } app = {0, 0, "mesa", 0, "mesa", 0, lv};
  struct { uint32_t sType; const void *pNext; uint32_t flags; const void *app; uint32_t nl; const void *l; uint32_t ne; const void *e; } ici = {1, 0, 0, &app, 0, 0, 0, 0};
  void *inst = 0;
  int r = ((int (*)(const void *, const void *, void **))gipa(0, "vkCreateInstance"))(&ici, 0, &inst);
  check(r == 0 && inst, "instance created through the pass-through");
  void *pd = 0; uint32_t n = 1;
  ((int (*)(void *, uint32_t *, void **))gipa(inst, "vkEnumeratePhysicalDevices"))(inst, &n, &pd);
  uint32_t ne = 0;
  ((int (*)(void *, const char *, uint32_t *, void *))gipa(inst, "vkEnumerateDeviceExtensionProperties"))(pd, 0, &ne, 0);
  check(ne == 3, "device extensions passed on: %u of 3 (none hidden for a device without known trouble)", ne);
  /* the chain Mesa hands over: features2 -> 1.1 -> 1.2 -> 1.3 */
  struct { uint32_t sType; const void *pNext; uint32_t on[60]; } f13 = {53, 0, {0}}, f12 = {51, &f13, {0}}, f11 = {49, &f12, {0}}, f2 = {1000059000, &f11, {0}};
  f13.on[9] = 1; f13.on[12] = 1; f13.on[14] = 1;            /* synchronization2, dynamicRendering, maintenance4 */
  struct { uint32_t sType; const void *pNext; uint32_t flags, nq; const void *q; uint32_t nl; const void *l; uint32_t ne; const void *e; const void *feat; } dci = {3, &f2, 0, 0, 0, 0, 0, 2, 0, 0};
  void *dev = 0;
  r = ((int (*)(void *, const void *, const void *, void **))gipa(inst, "vkCreateDevice"))(pd, &dci, 0, &dev);
  check(r == 0 && dev, "device created through the pass-through");
  fn6 begin = (fn6)gdpa(dev, "vkCmdBeginRendering"), end = (fn6)gdpa(dev, "vkCmdEndRendering"), draw = (fn6)gdpa(dev, "vkCmdDraw"), submit2 = (fn6)gdpa(dev, "vkQueueSubmit2"),
      barrier2 = (fn6)gdpa(dev, "vkCmdPipelineBarrier2"), old_begin = (fn6)gdpa(dev, "vkCmdBeginRenderPass");
  check(begin && end && draw && submit2 && barrier2 && old_begin, "the Vulkan 1.3 names are there on a 1.3 device");
  for (int i = 0; i < 3; i++) { begin(1, 2, 3, 4, 5, 6); for (int k = 0; k < 5; k++) draw(1, 3, 1, 0, 0, 0); end(1, 0, 0, 0, 0, 0); }
  barrier2(1, 2, 0, 0, 0, 0); barrier2(1, 2, 0, 0, 0, 0);
  submit2(1, 1, 2, 0, 0, 0);
  check(calls("vkCmdBeginRendering") == 3 && calls("vkCmdEndRendering") == 3 && calls("vkCmdDraw") == 15 && calls("vkCmdPipelineBarrier2") == 2 && calls("vkQueueSubmit2") == 1 && calls("vkCmdBeginRenderPass") == 0,
        "every call reached the device: begin %lu, end %lu, draw %lu, barrier2 %lu, submit2 %lu; old render pass %lu",
        calls("vkCmdBeginRendering"), calls("vkCmdEndRendering"), calls("vkCmdDraw"), calls("vkCmdPipelineBarrier2"), calls("vkQueueSubmit2"), calls("vkCmdBeginRenderPass"));
  unsigned a = 0, b = 0, c = 0;
  versions(&a, &b, &c);
  check(a == (1u << 22 | 3u << 12) && b == a && c == (1u << 22 | 3u << 12 | 250), "versions noted: loader %u.%u.%u, instance %u.%u.%u, device %u.%u.%u", VKV(a), VKV(b), VKV(c));
  report("test");
  /* a 1.2 device: the 1.3 names are not there, and the report must say none were called */
  setenv("FAKE_VK_DEVICE", "1.2.170", 1);
  check(gdpa(dev, "vkCmdSetCullMode") == 0, "on a 1.2 device a Vulkan 1.3 name is not there");
  printf("RESULT vk13: %d checks, %d wrong\n", g_checks, g_bad);
  return g_bad != 0;
}

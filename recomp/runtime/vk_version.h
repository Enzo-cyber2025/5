/* Included by gl_host.c (and by tests/vk13/test_vk13.c). Needs glog(). */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* ---- which Vulkan the device has ----
 * Mesa (zink) turns the program's OpenGL into Vulkan and uses what the device's Vulkan version gives it. The app
 * draws that way only when the version is at least RECOMP_VK_MIN ("major.minor", default 1.3): both what the
 * system's loader offers and what the device offers, because Mesa works with the lower of the two. Read here,
 * before Mesa is loaded, with an instance of our own that is destroyed again. */
static uint32_t g_vk_loader, g_vk_dev, g_vk_min; static char g_vk_dev_name[256]; static int g_vk_probed, g_vk_too_old;
#define VKV(v) (unsigned)((v) >> 22 & 0x7F), (unsigned)((v) >> 12 & 0x3FF), (unsigned)((v) & 0xFFF)
static int vk_probe(void *vk) {
  typedef void (*fnp)(void);
  fnp (*gipa)(void *, const char *) = (fnp (*)(void *, const char *))dlsym(vk, "vkGetInstanceProcAddr");
  if (!gipa) return -1;
  int (*inst_ver)(uint32_t *) = (int (*)(uint32_t *))gipa(0, "vkEnumerateInstanceVersion");
  g_vk_loader = 1u << 22;                                  /* a loader without this function is Vulkan 1.0 */
  if (inst_ver) inst_ver(&g_vk_loader);
  int (*create)(const void *, const void *, void **) = (int (*)(const void *, const void *, void **))gipa(0, "vkCreateInstance");
  if (!create) return -1;
  struct { uint32_t sType; const void *pNext; const char *name; uint32_t appv; const char *engine; uint32_t engv, api; } app = {0, 0, "recomp", 0, "recomp", 0, g_vk_loader};
  struct { uint32_t sType; const void *pNext; uint32_t flags; const void *app; uint32_t nl; const void *l; uint32_t ne; const void *e; } ci = {1, 0, 0, &app, 0, 0, 0, 0};
  void *inst = 0;
  int r = create(&ci, 0, &inst);
  if (r != 0 || !inst) { glog("Vulkan: no instance could be created (%d)", r); return -1; }
  int (*enum_pd)(void *, uint32_t *, void **) = (int (*)(void *, uint32_t *, void **))gipa(inst, "vkEnumeratePhysicalDevices");
  void (*props)(void *, void *) = (void (*)(void *, void *))gipa(inst, "vkGetPhysicalDeviceProperties");
  void (*destroy)(void *, const void *) = (void (*)(void *, const void *))gipa(inst, "vkDestroyInstance");
  void *pd[8]; uint32_t n = 8;
  g_vk_dev = 0;
  if (enum_pd && props && enum_pd(inst, &n, pd) >= 0)
    for (uint32_t i = 0; i < n && i < 8; i++) {
      uint32_t *buf = calloc(1, 4096);                     /* version, driver version, vendor, device, type, then the name */
      props(pd[i], buf);
      if (buf[0] > g_vk_dev) { g_vk_dev = buf[0]; memcpy(g_vk_dev_name, (char *)(buf + 5), 255); }
      free(buf);
    }
  if (destroy) destroy(inst, 0);
  g_vk_probed = 1;
  return g_vk_dev ? 0 : -1;
}
/* 1: the Vulkan of this device is new enough for the Mesa way; 0: it is not (or it could not be read) */
static int vk_version_ok(void *vk) {
  const char *m = getenv("RECOMP_VK_MIN"); unsigned a = 1, b = 3;
  if (m && *m) sscanf(m, "%u.%u", &a, &b);
  g_vk_min = a << 22 | b << 12;
  if (vk_probe(vk) < 0) { glog("Vulkan: the version of this device could not be read: Mesa (OpenGL on Vulkan) is not used"); return 0; }
  glog("Vulkan on this device: the system's loader offers %u.%u.%u, the device \"%s\" offers %u.%u.%u; the app draws through Vulkan %u.%u or newer",
       VKV(g_vk_loader), g_vk_dev_name, VKV(g_vk_dev), a, b);
  if (g_vk_loader >> 12 < g_vk_min >> 12 || g_vk_dev >> 12 < g_vk_min >> 12) {
    g_vk_too_old = 1;
    glog("Vulkan: this is lower than %u.%u: Mesa (OpenGL on Vulkan) is not used", a, b);
    return 0;
  }
  return 1;
}

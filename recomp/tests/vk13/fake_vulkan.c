/* A stand-in "Vulkan library of the device" for tests/vk13: it answers the few calls that the version check
 * (runtime/vk_version.h) and the pass-through (runtime/vk_pass.c) make, and counts what reaches it.
 * FAKE_VK_LOADER and FAKE_VK_DEVICE ("major.minor.patch") give the versions it reports; a loader of 1.0 has no
 * vkEnumerateInstanceVersion, as in real life. Names that belong to Vulkan 1.3 exist only when the device is 1.3. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPORT __attribute__((visibility("default")))
typedef void (*vk_fn)(void);
static uint32_t ver(const char *env, uint32_t def) {
  const char *e = getenv(env); unsigned a = 0, b = 0, c = 0;
  if (!e || sscanf(e, "%u.%u.%u", &a, &b, &c) < 2) return def;
  return a << 22 | b << 12 | c;
}
static int g_inst, g_pd, g_dev, g_live, g_made;
static uint32_t g_asked;
static struct { char name[64]; unsigned long calls; } g_n[64]; static int g_nn;
static int slot(const char *name) {
  for (int i = 0; i < g_nn; i++) if (!strcmp(g_n[i].name, name)) return i;
  if (g_nn >= 64) return -1;
  snprintf(g_n[g_nn].name, sizeof g_n[g_nn].name, "%s", name);
  return g_nn++;
}
EXPORT unsigned long fake_calls(const char *name) { int k = slot(name); return k < 0 ? 0 : g_n[k].calls; }
EXPORT int fake_instances_live(void) { return g_live; }
EXPORT int fake_instances_made(void) { return g_made; }
EXPORT unsigned fake_version_asked(void) { return g_asked; }
static int EnumerateInstanceVersion(uint32_t *v) { *v = ver("FAKE_VK_LOADER", 1u << 22 | 3u << 12); return 0; }
static int CreateInstance(const void *ci, const void *alloc, void **out) {
  (void)alloc;
  const uint32_t *app = *(const uint32_t *const *)((const char *)ci + 24);
  g_asked = app ? app[11] : 0;
  if (ver("FAKE_VK_LOADER", 1u << 22 | 3u << 12) >> 12 == 1u << 10 && g_asked >> 12 > 1u << 10) return -9;   /* a 1.0 loader refuses a newer version */
  *out = &g_inst; g_live++; g_made++;
  return 0;
}
static void DestroyInstance(void *inst, const void *alloc) { (void)inst; (void)alloc; g_live--; }
static int EnumeratePhysicalDevices(void *inst, uint32_t *n, void **out) { (void)inst; if (out && *n) out[0] = &g_pd; *n = 1; return 0; }
static void GetPhysicalDeviceProperties(void *pd, uint32_t *buf) {
  (void)pd;
  buf[0] = ver("FAKE_VK_DEVICE", 1u << 22 | 3u << 12 | 250); buf[1] = 0x1400000; buf[2] = 0x1234; buf[3] = 7; buf[4] = 1;
  strcpy((char *)(buf + 5), "Stand-in GPU");
}
typedef struct { char name[256]; uint32_t version; } Ext;
static int EnumerateDeviceExtensionProperties(void *pd, const char *layer, uint32_t *n, Ext *out) {
  (void)pd; (void)layer;
  static const char *const names[] = {"VK_KHR_swapchain", "VK_KHR_dynamic_rendering", "VK_EXT_extended_dynamic_state"};
  if (!out) { *n = 3; return 0; }
  uint32_t give = *n < 3 ? *n : 3;
  for (uint32_t i = 0; i < give; i++) { memset(&out[i], 0, sizeof out[i]); strcpy(out[i].name, names[i]); out[i].version = 1; }
  *n = give;
  return give < 3 ? 5 : 0;
}
static int CreateDevice(void *pd, const void *ci, const void *alloc, void **out) { (void)pd; (void)ci; (void)alloc; *out = &g_dev; return 0; }
/* device commands: 16 of them, each counts its own calls */
#define CMD(k) static uintptr_t cmd##k(void) { g_n[k].calls++; return 0; }
CMD(0) CMD(1) CMD(2) CMD(3) CMD(4) CMD(5) CMD(6) CMD(7) CMD(8) CMD(9) CMD(10) CMD(11) CMD(12) CMD(13) CMD(14) CMD(15)
static const vk_fn g_cmds[16] = {(vk_fn)cmd0, (vk_fn)cmd1, (vk_fn)cmd2, (vk_fn)cmd3, (vk_fn)cmd4, (vk_fn)cmd5, (vk_fn)cmd6, (vk_fn)cmd7,
                                 (vk_fn)cmd8, (vk_fn)cmd9, (vk_fn)cmd10, (vk_fn)cmd11, (vk_fn)cmd12, (vk_fn)cmd13, (vk_fn)cmd14, (vk_fn)cmd15};
static int is_13_name(const char *name) {
  static const char *const n13[] = {"vkCmdBeginRendering", "vkCmdEndRendering", "vkCmdPipelineBarrier2", "vkQueueSubmit2", "vkCmdSetCullMode", 0};
  for (int i = 0; n13[i]; i++) if (!strcmp(name, n13[i])) return 1;
  return 0;
}
EXPORT vk_fn vkGetDeviceProcAddr(void *dev, const char *name) {
  (void)dev;
  if (is_13_name(name) && ver("FAKE_VK_DEVICE", 1u << 22 | 3u << 12) >> 12 < (1u << 10 | 3)) return 0;
  int k = slot(name);
  return k >= 0 && k < 16 ? g_cmds[k] : 0;
}
EXPORT vk_fn vkGetInstanceProcAddr(void *inst, const char *name) {
  (void)inst;
  if (!strcmp(name, "vkEnumerateInstanceVersion")) return ver("FAKE_VK_LOADER", 1u << 22 | 3u << 12) >> 12 == 1u << 10 ? 0 : (vk_fn)EnumerateInstanceVersion;
  if (!strcmp(name, "vkCreateInstance")) return (vk_fn)CreateInstance;
  if (!strcmp(name, "vkDestroyInstance")) return (vk_fn)DestroyInstance;
  if (!strcmp(name, "vkEnumeratePhysicalDevices")) return (vk_fn)EnumeratePhysicalDevices;
  if (!strcmp(name, "vkGetPhysicalDeviceProperties")) return (vk_fn)GetPhysicalDeviceProperties;
  if (!strcmp(name, "vkEnumerateDeviceExtensionProperties")) return (vk_fn)EnumerateDeviceExtensionProperties;
  if (!strcmp(name, "vkCreateDevice")) return (vk_fn)CreateDevice;
  if (!strcmp(name, "vkGetDeviceProcAddr")) return (vk_fn)vkGetDeviceProcAddr;
  return 0;
}

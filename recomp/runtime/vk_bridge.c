/* Vulkan bridge: the guest's vulkan-1.dll imports run on the host's Vulkan driver.
 * No Vulkan header is needed: calls are forwarded with their integer/pointer arguments
 * unchanged (none of the bridged entry points takes a floating-point argument by value).
 * Only two calls are adapted: instance creation (the Windows surface extension is replaced
 * by the host's) and surface creation (HWND -> ANativeWindow, or a headless surface). */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "win32.h"

typedef uint64_t (*vkfn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
enum {
#define VK_ENUM(dll, name, n) VKI_##name,
  VK_LIST(VK_ENUM) VKI_COUNT
};
static const char *const g_names[VKI_COUNT] = {
#define VK_NAME(dll, name, n) #name,
    VK_LIST(VK_NAME)};
static void *g_fn[VKI_COUNT];
static void *g_lib;
static int g_loaded, g_surface_kind; /* 0 none, 1 Android window, 2 headless */

static void *sym(const char *name) { return g_lib ? dlsym(g_lib, name) : 0; }
static void load(void) {
  if (g_loaded) return;
  g_loaded = 1;
  static const char *const libs[] = {"libvulkan.so.1", "libvulkan.so"};
  for (unsigned i = 0; i < 2 && !g_lib; i++) g_lib = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
  if (!g_lib) { fprintf(stderr, "[vk] no Vulkan loader on this host: %s\n", dlerror()); return; }
  for (int i = 0; i < VKI_COUNT; i++) g_fn[i] = sym(g_names[i]);
}
static uint64_t fwd(int i, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9) {
  load();
  if (!g_fn[i]) {
    fprintf(stderr, "[vk] %s is not available on this host\n", g_names[i]);
    return (uint64_t)(int64_t)-3; /* VK_ERROR_INITIALIZATION_FAILED */
  }
  return ((vkfn)g_fn[i])(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9);
}

/* the leading members of the structures the two adapted calls touch */
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; const void *pApplicationInfo; uint32_t enabledLayerCount;
                 const char *const *ppEnabledLayerNames; uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames; } InstanceCreateInfo;
typedef struct { char extensionName[256]; uint32_t specVersion; } ExtensionProperties;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; void *window; } AndroidSurfaceCreateInfo;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; } HeadlessSurfaceCreateInfo;

static int host_has_ext(const char *name) {
  int (*enumerate)(const char *, uint32_t *, ExtensionProperties *) = (int (*)(const char *, uint32_t *, ExtensionProperties *))sym("vkEnumerateInstanceExtensionProperties");
  uint32_t n = 0;
  if (!enumerate || enumerate(0, &n, 0) || !n) return 0;
  ExtensionProperties *p = calloc(n, sizeof *p);
  int found = 0;
  if (enumerate(0, &n, p) >= 0)
    for (uint32_t i = 0; i < n; i++) found |= !strcmp(p[i].extensionName, name);
  free(p);
  return found;
}

static uint64_t create_instance(uint64_t info, uint64_t alloc, uint64_t out) {
  load();
  InstanceCreateInfo ci = *(const InstanceCreateInfo *)info;
  const char *names[64];
  uint32_t n = 0;
  g_surface_kind = 0;
  for (uint32_t i = 0; i < ci.enabledExtensionCount && n < 64; i++) {
    const char *e = ci.ppEnabledExtensionNames[i];
    if (!strcmp(e, "VK_KHR_win32_surface")) {
      if (w32_host_window() && host_has_ext("VK_KHR_android_surface")) { e = "VK_KHR_android_surface"; g_surface_kind = 1; }
      else if (host_has_ext("VK_EXT_headless_surface")) { e = "VK_EXT_headless_surface"; g_surface_kind = 2; }
      else continue;
    } else if (!host_has_ext(e)) continue;
    names[n++] = e;
  }
  ci.enabledExtensionCount = n;
  ci.ppEnabledExtensionNames = names;
  return fwd(VKI_vkCreateInstance, (uint64_t)&ci, alloc, out, 0, 0, 0, 0, 0, 0, 0);
}

static uint64_t create_surface(uint64_t instance, uint64_t info, uint64_t alloc, uint64_t out) {
  (void)info;
  if (g_surface_kind == 1) {
    vkfn f = (vkfn)sym("vkCreateAndroidSurfaceKHR");
    AndroidSurfaceCreateInfo ci = {1000008000u, 0, 0, w32_host_window()};
    if (f) return f(instance, (uint64_t)&ci, alloc, out, 0, 0, 0, 0, 0, 0);
  } else if (g_surface_kind == 2) {
    vkfn f = (vkfn)sym("vkCreateHeadlessSurfaceEXT");
    HeadlessSurfaceCreateInfo ci = {1000256000u, 0, 0};
    if (f) return f(instance, (uint64_t)&ci, alloc, out, 0, 0, 0, 0, 0, 0);
  }
  return (uint64_t)(int64_t)-7; /* VK_ERROR_EXTENSION_NOT_PRESENT */
}

#define PAD_0 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
#define PAD_1 a0, 0, 0, 0, 0, 0, 0, 0, 0, 0
#define PAD_2 a0, a1, 0, 0, 0, 0, 0, 0, 0, 0
#define PAD_3 a0, a1, a2, 0, 0, 0, 0, 0, 0, 0
#define PAD_4 a0, a1, a2, a3, 0, 0, 0, 0, 0, 0
#define PAD_5 a0, a1, a2, a3, a4, 0, 0, 0, 0, 0
#define PAD_6 a0, a1, a2, a3, a4, a5, 0, 0, 0, 0
#define PAD_7 a0, a1, a2, a3, a4, a5, a6, 0, 0, 0
#define PAD_8 a0, a1, a2, a3, a4, a5, a6, a7, 0, 0
#define PAD_9 a0, a1, a2, a3, a4, a5, a6, a7, a8, 0
#define PAD_10 a0, a1, a2, a3, a4, a5, a6, a7, a8, a9
static uint64_t dispatch(int i, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9) {
  if (i == VKI_vkCreateInstance) return create_instance(a0, a1, a2);
  if (i == VKI_vkCreateWin32SurfaceKHR) return create_surface(a0, a1, a2, a3);
  return fwd(i, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9);
}
#define VK_DEF(dll, name, n) uint64_t w32_##name(W32_PARAMS_##n) { return dispatch(VKI_##name, PAD_##n); }
VK_LIST(VK_DEF)

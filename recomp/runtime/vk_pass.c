/* Vulkan pass-through for Mesa's zink (OpenGL on Vulkan).
   Mesa looks its Vulkan functions up through vkGetInstanceProcAddr and vkGetDeviceProcAddr of a library handle that
   the runtime gives it. This small library is that handle: it forwards everything to the device's Vulkan library,
   and on the way it can hide device extensions from Mesa (drivers that announce a feature and then get it wrong are
   common on phones) and it reports what Mesa asks the driver to do: failed calls, pipelines created, draws issued.
   It is a library of its own, loaded privately, so that its two lookup functions never stand in for the real ones
   anywhere else in the process.
     RECOMP_VK_HIDE=name,name,...   extensions not to show to Mesa ("VK_EXT_extended_dynamic_state2", ...); "none": show all
     RECOMP_VK_SAFE=1                hide every optional extension that changes how Mesa draws (slower, safer)
   Without either, the list comes from the device name (drivers with known trouble).
     RECOMP_VK_FORMAT=57=43          send pixel format 57 to the driver as 43 ("none": never)
     RECOMP_VK_LOG=N                 describe the first N pipelines and state commands (default 0: failures only)
   It also reports which Vulkan version is in use: what the system's loader offers, what Mesa creates its instance for,
   what the device offers, which Vulkan 1.3 features Mesa switches on when it creates the device, and how often the
   commands that only exist from Vulkan 1.3 on are called. (The lowest version the app accepts is checked before Mesa
   is loaded: gl_host.c, RECOMP_VK_MIN.) */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))
static void glog(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt);
  fprintf(stderr, "[vk] "); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
  va_end(ap);
}
typedef void (*vk_fn)(void);
typedef uintptr_t (*vk_fn6)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
static vk_fn (*vk_real_gipa)(void *, const char *), (*vk_real_gdpa)(void *, const char *);
static const char *vk_hide; static int vk_log_n;
static struct { unsigned long draws, pipelines, failed, binds, passes, submits; } vk_n;
static int vk_hidden(const char *name) {
  if (!vk_hide) return 0;
  size_t n = strlen(name);
  for (const char *p = vk_hide; (p = strstr(p, name)); p += n)
    if ((p == vk_hide || p[-1] == ',') && (p[n] == 0 || p[n] == ',')) return 1;
  return 0;
}
static void *vk_instance;
static uint32_t vk_fmt_from, vk_fmt_to;
/* Drivers known to get an extension wrong, found with the runtime's OpenGL self-test:
     SwiftShader (the software driver of Android emulators and containers): with VK_EXT_extended_dynamic_state in use,
     nothing that Mesa draws arrives in the picture (clears do). */
#define VK_SAFE_LIST "VK_EXT_extended_dynamic_state,VK_EXT_extended_dynamic_state2,VK_EXT_extended_dynamic_state3,VK_EXT_vertex_input_dynamic_state," \
                     "VK_EXT_graphics_pipeline_library,VK_EXT_descriptor_buffer,VK_EXT_color_write_enable"
/*   Samsung Xclipse (Exynos 2200/2400/1480/1580..., vendor 0x144D): the same Mesa 23 zink draws broken textures on the
     2024 drivers according to PojavLauncher reports (issues 5180, 6667, 6676) and is said to be fine on the 2025
     ones. Nobody here has an Xclipse device, so this rule is a precaution and not a tested fix: Mesa gets the short
     list of optional features (Mesa itself already drops extended_dynamic_state2 on AMD's own driver). */
static const char *vk_known_trouble(const char *device, uint32_t vendor) {
  if (strstr(device, "SwiftShader")) return "VK_EXT_extended_dynamic_state";
  if (vendor == 0x144D || strstr(device, "Xclipse")) return VK_SAFE_LIST;
  return 0;
}
static int vk_hide_set;
static char vk_dev_name[256]; static uint32_t vk_dev_vendor, vk_dev_type = 99, vk_dev_driver;
/* Vulkan versions seen: [0] offered by the system's loader, [1] the one Mesa created its instance for, [2] offered by the device */
static uint32_t vk_ver[3];
#define VK_V(v) (unsigned)((v) >> 22 & 0x7F), (unsigned)((v) >> 12 & 0x3FF), (unsigned)((v) & 0xFFF)
EXPORT void vkpass_versions(unsigned *loader, unsigned *instance, unsigned *device) {
  if (loader) *loader = vk_ver[0];
  if (instance) *instance = vk_ver[1];
  if (device) *device = vk_ver[2];
}
/* For the app: the Vulkan device Mesa is drawing with. Returns its type (1 integrated GPU, 2 discrete GPU, 3 virtual,
 * 4 CPU = software) or -1 when it is not known yet. */
EXPORT int vkpass_device(char *name, int cap, unsigned *vendor) {
  if (vk_dev_type == 99) return -1;
  if (name && cap > 0) snprintf(name, (size_t)cap, "%s", vk_dev_name);
  if (vendor) *vendor = vk_dev_vendor;
  return (int)vk_dev_type;
}
static void vk_choose_hidden(void *pd) {
  if (vk_hide_set) return;
  vk_hide_set = 1;
  char device[256] = "";
  void (*props)(void *, void *) = vk_instance ? (void (*)(void *, void *))vk_real_gipa(vk_instance, "vkGetPhysicalDeviceProperties") : 0;
  uint32_t vendor = 0, type = 0, drv = 0;
  if (props) { uint32_t *buf = calloc(1, 4096); props(pd, buf); drv = buf[1]; vendor = buf[2]; type = buf[4]; memcpy(device, (char *)(buf + 5), 255); free(buf); }   /* version, driver version, vendor, device, type, then the name */
  if (props) { uint32_t *buf = calloc(1, 4096); props(pd, buf); vk_ver[2] = buf[0]; free(buf); }
  snprintf(vk_dev_name, sizeof vk_dev_name, "%s", device); vk_dev_vendor = vendor; vk_dev_type = type; vk_dev_driver = drv;
  glog("Vulkan versions: the system's loader offers %u.%u.%u; Mesa created its instance for %u.%u.%u; the device offers %u.%u.%u", VK_V(vk_ver[0]), VK_V(vk_ver[1]), VK_V(vk_ver[2]));
  static const char *const kinds[] = {"other", "integrated GPU", "discrete GPU", "virtual GPU", "CPU (software)"};
  glog("Vulkan device in use: %s; kind: %s; vendor 0x%04X; driver version 0x%X; this is the system's own driver (libvulkan.so of the device), the app ships none",
       device[0] ? device : "?", type < 5 ? kinds[type] : "?", vendor, drv);
  const char *env = getenv("RECOMP_VK_HIDE"), *safe = getenv("RECOMP_VK_SAFE");
  if (env && *env) vk_hide = strcmp(env, "none") ? env : 0;
  else if (safe && *safe && strcmp(safe, "0")) vk_hide = VK_SAFE_LIST;
  else vk_hide = vk_known_trouble(device, vendor);
  glog("Vulkan device: %s; extensions kept from Mesa: %s%s", device[0] ? device : "?", vk_hide ? vk_hide : "none",
       env && *env ? " (RECOMP_VK_HIDE)" : vk_hide == 0 ? "" : safe && *safe && strcmp(safe, "0") ? " (safe mode)" : vendor == 0x144D || strstr(device, "Xclipse") ? " (precaution for Xclipse, not tested on one)" : " (known trouble of this driver)");
  const char *fenv = getenv("RECOMP_VK_FORMAT");            /* "57=43": send format 57 as 43; "none" */
  if (fenv && *fenv) { if (strchr(fenv, '=')) { vk_fmt_from = (uint32_t)atoi(fenv); vk_fmt_to = (uint32_t)atoi(strchr(fenv, '=') + 1); } }
  else if (strstr(device, "SwiftShader")) { vk_fmt_from = 57; vk_fmt_to = 43; }   /* its blending does not know A8B8G8R8_SRGB_PACK32, it knows R8G8B8A8_SRGB */
  if (vk_fmt_from) glog("pixel format %u is sent to the driver as %u", vk_fmt_from, vk_fmt_to);
}
typedef struct { char name[256]; uint32_t version; } VkExt;
static int (*vk_real_enum_ext)(void *, const char *, uint32_t *, VkExt *);
static int vk_enum_ext(void *pd, const char *layer, uint32_t *count, VkExt *out) {
  vk_choose_hidden(pd);
  uint32_t n = 0;
  int r = vk_real_enum_ext(pd, layer, &n, 0);
  if (r < 0) return r;
  VkExt *all = calloc(n ? n : 1, sizeof *all);
  r = vk_real_enum_ext(pd, layer, &n, all);
  static int told;
  int tell = !told && !layer;
  if (tell) {
    told = 1;
    char row[300]; int rn = 0;
    glog("device extensions: %u", n);
    for (uint32_t i = 0; i < n; i++) {
      const char *e = all[i].name; if (!strncmp(e, "VK_", 3)) e += 3;
      if (rn + (int)strlen(e) + 2 > 270) { glog("vkext: %s", row); rn = 0; }
      rn += snprintf(row + rn, sizeof row - (size_t)rn, "%s ", e);
    }
    if (rn) glog("vkext: %s", row);
  }
  uint32_t keep = 0;
  for (uint32_t i = 0; i < n; i++) if (!vk_hidden(all[i].name)) all[keep++] = all[i]; else if (tell) glog("hidden from Mesa: %s", all[i].name);
  if (!out) { *count = keep; free(all); return r < 0 ? r : 0; }
  uint32_t give = *count < keep ? *count : keep;
  memcpy(out, all, give * sizeof *all);
  *count = give; free(all);
  return give < keep ? 5 : 0;                               /* VK_INCOMPLETE */
}
/* calls that return a result code: report the failures */
enum { VK_R_MAX = 48 };
static struct { const char *name; vk_fn real; unsigned long calls; } vk_r[VK_R_MAX];
static uintptr_t vk_result(int k, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
  vk_r[k].calls++;
  int r = (int)((vk_fn6)vk_r[k].real)(a, b, c, d, e, f);
  if (r < 0 && vk_n.failed++ < 40) glog("%s failed with %d", vk_r[k].name, r);
  return (uintptr_t)(intptr_t)r;
}
/* commands without a result: count them, describe the first ones */
enum { VK_C_MAX = 48 };
static struct { const char *name; vk_fn real; unsigned long calls; } vk_c[VK_C_MAX];
static uintptr_t vk_command(int k, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) {
  if (vk_c[k].calls++ < (unsigned long)vk_log_n)
    glog("%s(%#lx, %#lx, %#lx, %#lx, %#lx)", vk_c[k].name, (unsigned long)(uint32_t)b, (unsigned long)(uint32_t)c, (unsigned long)(uint32_t)d, (unsigned long)(uint32_t)e, (unsigned long)(uint32_t)f);
  if (!strncmp(vk_c[k].name, "vkCmdDraw", 9)) vk_n.draws++;
  return ((vk_fn6)vk_c[k].real)(a, b, c, d, e, f);
}
#define VK_SLOT(k) \
  static uintptr_t vk_rs##k(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) { return vk_result(k, a, b, c, d, e, f); } \
  static uintptr_t vk_cs##k(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f) { return vk_command(k, a, b, c, d, e, f); }
VK_SLOT(0) VK_SLOT(1) VK_SLOT(2) VK_SLOT(3) VK_SLOT(4) VK_SLOT(5) VK_SLOT(6) VK_SLOT(7) VK_SLOT(8) VK_SLOT(9) VK_SLOT(10) VK_SLOT(11) VK_SLOT(12) VK_SLOT(13) VK_SLOT(14) VK_SLOT(15)
VK_SLOT(16) VK_SLOT(17) VK_SLOT(18) VK_SLOT(19) VK_SLOT(20) VK_SLOT(21) VK_SLOT(22) VK_SLOT(23) VK_SLOT(24) VK_SLOT(25) VK_SLOT(26) VK_SLOT(27) VK_SLOT(28) VK_SLOT(29) VK_SLOT(30) VK_SLOT(31)
VK_SLOT(32) VK_SLOT(33) VK_SLOT(34) VK_SLOT(35) VK_SLOT(36) VK_SLOT(37) VK_SLOT(38) VK_SLOT(39) VK_SLOT(40) VK_SLOT(41) VK_SLOT(42) VK_SLOT(43) VK_SLOT(44) VK_SLOT(45) VK_SLOT(46) VK_SLOT(47)
#define VK_ROW(k) vk_rs##k, vk_cs##k
static const vk_fn6 vk_slots[VK_R_MAX][2] = {
  {VK_ROW(0)}, {VK_ROW(1)}, {VK_ROW(2)}, {VK_ROW(3)}, {VK_ROW(4)}, {VK_ROW(5)}, {VK_ROW(6)}, {VK_ROW(7)}, {VK_ROW(8)}, {VK_ROW(9)}, {VK_ROW(10)}, {VK_ROW(11)}, {VK_ROW(12)}, {VK_ROW(13)}, {VK_ROW(14)}, {VK_ROW(15)},
  {VK_ROW(16)}, {VK_ROW(17)}, {VK_ROW(18)}, {VK_ROW(19)}, {VK_ROW(20)}, {VK_ROW(21)}, {VK_ROW(22)}, {VK_ROW(23)}, {VK_ROW(24)}, {VK_ROW(25)}, {VK_ROW(26)}, {VK_ROW(27)}, {VK_ROW(28)}, {VK_ROW(29)}, {VK_ROW(30)}, {VK_ROW(31)},
  {VK_ROW(32)}, {VK_ROW(33)}, {VK_ROW(34)}, {VK_ROW(35)}, {VK_ROW(36)}, {VK_ROW(37)}, {VK_ROW(38)}, {VK_ROW(39)}, {VK_ROW(40)}, {VK_ROW(41)}, {VK_ROW(42)}, {VK_ROW(43)}, {VK_ROW(44)}, {VK_ROW(45)}, {VK_ROW(46)}, {VK_ROW(47)}};
static const char *const vk_result_names[] = {
  "vkCreateShaderModule", "vkCreateRenderPass", "vkCreateRenderPass2", "vkCreateRenderPass2KHR", "vkCreateFramebuffer",
  "vkCreatePipelineLayout", "vkCreateDescriptorSetLayout", "vkAllocateDescriptorSets", "vkQueueSubmit", "vkAllocateMemory", "vkCreateBuffer", "vkCreateSampler",
  "vkCreateDescriptorUpdateTemplate", "vkCreateDescriptorUpdateTemplateKHR", "vkBeginCommandBuffer", "vkEndCommandBuffer", "vkCreateDescriptorPool", "vkBindImageMemory",
  "vkBindBufferMemory", "vkMapMemory", "vkCreateCommandPool", "vkAllocateCommandBuffers", "vkCreateComputePipelines", "vkCreatePipelineCache",
  "vkQueueSubmit2", "vkQueueSubmit2KHR", 0};
static const char *const vk_command_names[] = {
  "vkCmdDraw", "vkCmdDrawIndexed", "vkCmdDrawIndirect", "vkCmdDrawIndexedIndirect", "vkCmdBindPipeline", "vkCmdBeginRendering", "vkCmdBeginRenderingKHR", "vkCmdBeginRenderPass",
  "vkCmdBeginRenderPass2", "vkCmdBeginRenderPass2KHR", "vkCmdSetRasterizerDiscardEnable", "vkCmdSetRasterizerDiscardEnableEXT", "vkCmdSetCullMode", "vkCmdSetCullModeEXT",
  "vkCmdSetFrontFace", "vkCmdSetFrontFaceEXT", "vkCmdSetPrimitiveTopology", "vkCmdSetPrimitiveTopologyEXT", "vkCmdSetDepthTestEnable", "vkCmdSetDepthTestEnableEXT",
  "vkCmdSetStencilTestEnable", "vkCmdSetStencilTestEnableEXT", "vkCmdSetColorWriteEnableEXT", "vkCmdSetDepthBoundsTestEnable", "vkCmdSetDepthBoundsTestEnableEXT",
  "vkCmdSetDepthCompareOp", "vkCmdSetDepthCompareOpEXT", "vkCmdSetDepthWriteEnable", "vkCmdSetDepthWriteEnableEXT", "vkCmdSetPrimitiveRestartEnable", "vkCmdSetPrimitiveRestartEnableEXT",
  "vkCmdEndRendering", "vkCmdEndRenderingKHR", "vkCmdPipelineBarrier2", "vkCmdPipelineBarrier2KHR", "vkCmdSetStencilOp", "vkCmdSetStencilOpEXT", "vkCmdSetDepthBiasEnable", "vkCmdSetDepthBiasEnableEXT", 0};
/* Commands that are part of Vulkan itself only from version 1.3 on (before that they exist as extensions, under names
   with a suffix). A call to one of these names is a call of Vulkan 1.3. */
static const char *const vk_13_names[] = {
  "vkCmdBeginRendering", "vkCmdEndRendering", "vkCmdPipelineBarrier2", "vkQueueSubmit2", "vkCmdSetCullMode", "vkCmdSetFrontFace", "vkCmdSetPrimitiveTopology",
  "vkCmdSetDepthTestEnable", "vkCmdSetDepthWriteEnable", "vkCmdSetDepthCompareOp", "vkCmdSetDepthBoundsTestEnable", "vkCmdSetStencilTestEnable", "vkCmdSetStencilOp",
  "vkCmdSetRasterizerDiscardEnable", "vkCmdSetDepthBiasEnable", "vkCmdSetPrimitiveRestartEnable", 0};
static int vk_is_13(const char *name) { for (int i = 0; vk_13_names[i]; i++) if (!strcmp(name, vk_13_names[i])) return 1; return 0; }
/* ---- one pixel format standing in for another ----
   Mesa names the usual 8-bit sRGB colour format "A8B8G8R8 packed" (on these processors the same bytes as "R8G8B8A8").
   A driver may handle only the second name in full; then every use of the first is sent as the second. */
typedef struct { uint32_t *at[24]; int n; } VkSwap;
static void vk_swap(VkSwap *w, const uint32_t *p) { if (vk_fmt_from && p && *p == vk_fmt_from && w->n < 24) { w->at[w->n++] = (uint32_t *)p; *(uint32_t *)p = vk_fmt_to; } }
static void vk_swap_back(VkSwap *w) { while (w->n > 0) *w->at[--w->n] = vk_fmt_from; }
static void vk_swap_chain(VkSwap *w, const uint32_t *p) {     /* structures chained to a call's main structure */
  for (; p; p = *(const uint32_t *const *)(p + 2)) {
    if (p[0] == 1000147000) { const uint32_t *list = *(const uint32_t *const *)(p + 6); for (uint32_t k = 0; k < p[4] && list; k++) vk_swap(w, list + k); }        /* list of view formats */
    else if (p[0] == 1000044002) { const uint32_t *list = *(const uint32_t *const *)(p + 6); for (uint32_t k = 0; k < p[5] && list; k++) vk_swap(w, list + k); }   /* colour formats of a pipeline */
  }
}
static uint32_t vk_fmt(uint32_t f) { return vk_fmt_from && f == vk_fmt_from ? vk_fmt_to : f; }
static void (*vk_real_fmt_props)(void *, uint32_t, void *), (*vk_real_fmt_props2)(void *, uint32_t, void *);
static void vk_fmt_props(void *pd, uint32_t f, void *out) { vk_real_fmt_props(pd, vk_fmt(f), out); }
static void vk_fmt_props2(void *pd, uint32_t f, void *out) { vk_real_fmt_props2(pd, vk_fmt(f), out); }
static int (*vk_real_img_props)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, void *);
static int vk_img_props(void *pd, uint32_t f, uint32_t type, uint32_t tiling, uint32_t usage, uint32_t flags, void *out) { return vk_real_img_props(pd, vk_fmt(f), type, tiling, usage, flags, out); }
static int (*vk_real_img_props2)(void *, const uint32_t *, void *);
static int vk_img_props2(void *pd, const uint32_t *info, void *out) {
  VkSwap w = {.n = 0}; vk_swap(&w, info + 4); vk_swap_chain(&w, *(const uint32_t *const *)(info + 2));
  int r = vk_real_img_props2(pd, info, out); vk_swap_back(&w); return r;
}
static int (*vk_real_create_image)(void *, const uint32_t *, const void *, void *), (*vk_real_create_view)(void *, const uint32_t *, const void *, void *), (*vk_real_create_bufview)(void *, const uint32_t *, const void *, void *);
static int vk_create_image(void *dev, const uint32_t *ci, const void *alloc, void *out) {
  VkSwap w = {.n = 0}; vk_swap(&w, ci + 6); vk_swap_chain(&w, *(const uint32_t *const *)(ci + 2));
  int r = vk_real_create_image(dev, ci, alloc, out); vk_swap_back(&w);
  if (r < 0 && vk_n.failed++ < 40) glog("vkCreateImage failed with %d (format %u)", r, ci[6]);
  return r;
}
static int vk_create_view(void *dev, const uint32_t *ci, const void *alloc, void *out) {
  VkSwap w = {.n = 0}; vk_swap(&w, ci + 9);
  int r = vk_real_create_view(dev, ci, alloc, out); vk_swap_back(&w);
  if (r < 0 && vk_n.failed++ < 40) glog("vkCreateImageView failed with %d (format %u)", r, ci[9]);
  return r;
}
static int vk_create_bufview(void *dev, const uint32_t *ci, const void *alloc, void *out) {
  VkSwap w = {.n = 0}; vk_swap(&w, ci + 8);
  int r = vk_real_create_bufview(dev, ci, alloc, out); vk_swap_back(&w);
  return r;
}

/* pipelines: what Mesa asks for */
typedef struct { uint32_t sType; const void *pNext; uint32_t flags, stageCount; const void *pStages, *pVertexInput, *pInputAssembly, *pTess, *pViewport, *pRaster, *pMultisample, *pDepthStencil, *pBlend, *pDynamic;
                 uint64_t layout, renderPass; uint32_t subpass; uint64_t baseHandle; int32_t baseIndex; } VkGpci;
static int (*vk_real_pipelines)(void *, uint64_t, uint32_t, const VkGpci *, const void *, uint64_t *);
static int vk_pipelines(void *dev, uint64_t cache, uint32_t count, const VkGpci *ci, const void *alloc, uint64_t *out) {
  VkSwap w = {.n = 0};
  for (uint32_t i = 0; i < count; i++) vk_swap_chain(&w, ci[i].pNext);
  int r = vk_real_pipelines(dev, cache, count, ci, alloc, out);
  vk_swap_back(&w);
  for (uint32_t i = 0; i < count; i++) {
    if (vk_n.pipelines++ >= (unsigned long)vk_log_n && r >= 0) continue;
    const VkGpci *c = &ci[i];
    char dyn[400] = ""; int dn = 0;
    const uint32_t *ia = c->pInputAssembly, *rs = c->pRaster, *ms = c->pMultisample, *ds = c->pDepthStencil, *bl = c->pBlend, *dy = c->pDynamic;
    if (dy) { const uint32_t *list = *(const uint32_t *const *)(dy + 6); for (uint32_t k = 0; k < dy[5] && dn < 380; k++) dn += snprintf(dyn + dn, sizeof dyn - (size_t)dn, "%u ", list[k]); }
    char chain[200] = ""; int cn = 0;
    for (const uint32_t *p = c->pNext; p && cn < 180; p = *(const uint32_t *const *)(p + 2)) {
      cn += snprintf(chain + cn, sizeof chain - (size_t)cn, "%u", p[0]);
      if (p[0] == 1000044002) {                              /* rendering info: view mask, colour formats, depth, stencil */
        const uint32_t *fm = *(const uint32_t *const *)(p + 6);
        cn += snprintf(chain + cn, sizeof chain - (size_t)cn, "[colour formats:");
        for (uint32_t k = 0; k < p[5] && cn < 170; k++) cn += snprintf(chain + cn, sizeof chain - (size_t)cn, " %u", fm[k]);
        cn += snprintf(chain + cn, sizeof chain - (size_t)cn, " depth %u stencil %u]", p[8], p[9]);
      }
      cn += snprintf(chain + cn, sizeof chain - (size_t)cn, " ");
    }
    const uint32_t *att = bl ? *(const uint32_t *const *)(bl + 8) : 0;
    const uint32_t *mask = ms ? *(const uint32_t *const *)(ms + 8) : 0;
    glog("pipeline %lu -> %d: flags %#x stages %u; topology %u restart %u; depth-clamp %u DISCARD %u polygon %u cull %u front %u; samples %u sample-mask %s%#x alpha-to-coverage %u; "
         "depth test %u write %u stencil %u; blend attachments %u logic-op %u first: enable %u write-mask %#x; render pass %#llx subpass %u; dynamic states: %s; chained: %s",
         vk_n.pipelines, r, c->flags, c->stageCount, ia ? ia[5] : 99, ia ? ia[6] : 99, rs ? rs[5] : 99, rs ? rs[6] : 99, rs ? rs[7] : 99, rs ? rs[8] : 99, rs ? rs[9] : 99,
         ms ? ms[5] : 99, mask ? "" : "none ", mask ? mask[0] : 0, ms ? ms[10] : 99, ds ? ds[5] : 99, ds ? ds[6] : 99, ds ? ds[9] : 99,
         bl ? bl[7] : 99, bl ? bl[5] : 99, att && bl[7] ? att[0] : 99, att && bl[7] ? att[7] : 0, (unsigned long long)c->renderPass, c->subpass, dyn, chain);
  }
  return r;
}
typedef struct { float x, y, w, h, zmin, zmax; } VkVp;
static void (*vk_real_viewport)(void *, uint32_t, uint32_t, const VkVp *), (*vk_real_viewport_n)(void *, uint32_t, const VkVp *);
static unsigned long vk_vp_calls, vk_vpn_calls, vk_scn_calls; static int vk_vpn_core, vk_scn_core;   /* ...WithCount: calls, and whether Mesa asked for the Vulkan 1.3 name */
static void vk_vp_note(const char *what, uint32_t n, const VkVp *v) {
  if (vk_vp_calls++ < (unsigned long)vk_log_n && n && v) glog("%s: %u, first %.1f %.1f %.1f %.1f depth %.2f..%.2f", what, n, v->x, v->y, v->w, v->h, v->zmin, v->zmax);
}
static void vk_viewport(void *cmd, uint32_t first, uint32_t n, const VkVp *v) { vk_vp_note("vkCmdSetViewport", n, v); vk_real_viewport(cmd, first, n, v); }
static void vk_viewport_n(void *cmd, uint32_t n, const VkVp *v) { vk_vpn_calls++; vk_vp_note("vkCmdSetViewportWithCount", n, v); vk_real_viewport_n(cmd, n, v); }
static void (*vk_real_scissor)(void *, uint32_t, uint32_t, const int32_t *), (*vk_real_scissor_n)(void *, uint32_t, const int32_t *);
static unsigned long vk_sc_calls;
static void vk_sc_note(const char *what, uint32_t n, const int32_t *s) {
  if (vk_sc_calls++ < (unsigned long)vk_log_n && n && s) glog("%s: %u, first %d %d %d %d", what, n, s[0], s[1], s[2], s[3]);
}
static void vk_scissor(void *cmd, uint32_t first, uint32_t n, const int32_t *s) { vk_sc_note("vkCmdSetScissor", n, s); vk_real_scissor(cmd, first, n, s); }
static void vk_scissor_n(void *cmd, uint32_t n, const int32_t *s) { vk_scn_calls++; vk_sc_note("vkCmdSetScissorWithCount", n, s); vk_real_scissor_n(cmd, n, s); }

static vk_fn vk_wrap_device(const char *name, vk_fn real) {
  if (!real) return real;
  if (!strcmp(name, "vkCreateImage")) { vk_real_create_image = (void *)real; return (vk_fn)vk_create_image; }
  if (!strcmp(name, "vkCreateImageView")) { vk_real_create_view = (void *)real; return (vk_fn)vk_create_view; }
  if (!strcmp(name, "vkCreateBufferView")) { vk_real_create_bufview = (void *)real; return (vk_fn)vk_create_bufview; }
  if (!strcmp(name, "vkCreateGraphicsPipelines")) { vk_real_pipelines = (void *)real; return (vk_fn)vk_pipelines; }
  if (!strcmp(name, "vkCmdSetViewport")) { vk_real_viewport = (void *)real; return (vk_fn)vk_viewport; }
  if (!strcmp(name, "vkCmdSetViewportWithCount") || !strcmp(name, "vkCmdSetViewportWithCountEXT")) { vk_real_viewport_n = (void *)real; vk_vpn_core = !strcmp(name, "vkCmdSetViewportWithCount"); return (vk_fn)vk_viewport_n; }
  if (!strcmp(name, "vkCmdSetScissor")) { vk_real_scissor = (void *)real; return (vk_fn)vk_scissor; }
  if (!strcmp(name, "vkCmdSetScissorWithCount") || !strcmp(name, "vkCmdSetScissorWithCountEXT")) { vk_real_scissor_n = (void *)real; vk_scn_core = !strcmp(name, "vkCmdSetScissorWithCount"); return (vk_fn)vk_scissor_n; }
  for (int k = 0; vk_result_names[k] && k < VK_R_MAX; k++) if (!strcmp(name, vk_result_names[k])) { vk_r[k].name = vk_result_names[k]; vk_r[k].real = real; return (vk_fn)vk_slots[k][0]; }
  for (int k = 0; vk_command_names[k] && k < VK_C_MAX; k++) if (!strcmp(name, vk_command_names[k])) { vk_c[k].name = vk_command_names[k]; vk_c[k].real = real; return (vk_fn)vk_slots[k][1]; }
  return real;
}
EXPORT vk_fn vkGetDeviceProcAddr(void *dev, const char *name) { return vk_wrap_device(name, vk_real_gdpa(dev, name)); }
/* ---- which Vulkan version Mesa asks for, and what of Vulkan 1.3 it switches on ---- */
static int (*vk_real_inst_version)(uint32_t *);
static int vk_inst_version(uint32_t *v) { int r = vk_real_inst_version(v); if (r == 0 && v) vk_ver[0] = *v; return r; }
static int (*vk_real_create_instance)(const void *, const void *, void **);
static int vk_create_instance(const void *ci, const void *alloc, void **out) {
  const uint32_t *app = ci ? *(const uint32_t *const *)((const char *)ci + 24) : 0;      /* VkInstanceCreateInfo.pApplicationInfo */
  vk_ver[1] = app && app[11] ? app[11] : 1u << 22;                                       /* VkApplicationInfo.apiVersion; none given means 1.0 */
  int r = vk_real_create_instance(ci, alloc, out);
  glog("vkCreateInstance: Mesa asks for Vulkan %u.%u.%u -> %d", VK_V(vk_ver[1]), r);
  return r;
}
static int (*vk_real_create_device)(void *, const void *, const void *, void **);
static int vk_create_device(void *pd, const void *ci, const void *alloc, void **out) {
  static const char *const f13[] = {"robustImageAccess", "inlineUniformBlock", "descriptorBindingInlineUniformBlockUpdateAfterBind", "pipelineCreationCacheControl", "privateData",
    "shaderDemoteToHelperInvocation", "shaderTerminateInvocation", "subgroupSizeControl", "computeFullSubgroups", "synchronization2", "textureCompressionASTC_HDR",
    "shaderZeroInitializeWorkgroupMemory", "dynamicRendering", "shaderIntegerDotProduct", "maintenance4"};
  char on[700] = ""; int n = 0, seen = 0, dynr = -1;
  for (const uint32_t *p = ci ? *(const uint32_t *const *)((const char *)ci + 8) : 0; p; p = *(const uint32_t *const *)(p + 2)) {
    if (p[0] == 53) {                                        /* VkPhysicalDeviceVulkan13Features */
      seen = 1;
      for (int k = 0; k < 15; k++) if (p[4 + k] && n < 640) n += snprintf(on + n, sizeof on - (size_t)n, "%s ", f13[k]);
    } else if (p[0] == 1000044003) dynr = (int)p[4];         /* the extension form of dynamic rendering */
  }
  int r = vk_real_create_device(pd, ci, alloc, out);
  uint32_t ext = ci ? *(const uint32_t *)((const char *)ci + 48) : 0;
  if (seen) glog("vkCreateDevice -> %d, %u device extensions asked for; Vulkan 1.3 features Mesa switched on: %s", r, ext, n ? on : "none");
  else glog("vkCreateDevice -> %d, %u device extensions asked for; Mesa gave no Vulkan 1.3 feature list%s", r, ext, dynr < 0 ? "" : dynr ? " (dynamic rendering asked for as an extension)" : "");
  return r;
}
EXPORT vk_fn vkGetInstanceProcAddr(void *inst, const char *name) {
  if (inst && !vk_instance) vk_instance = inst;
  vk_fn f = vk_real_gipa(inst, name);
  if (!f) return f;
  if (!strcmp(name, "vkEnumerateDeviceExtensionProperties")) { vk_real_enum_ext = (void *)f; return (vk_fn)vk_enum_ext; }
  if (!strcmp(name, "vkGetDeviceProcAddr")) return (vk_fn)vkGetDeviceProcAddr;
  if (!strcmp(name, "vkEnumerateInstanceVersion")) { vk_real_inst_version = (void *)f; return (vk_fn)vk_inst_version; }
  if (!strcmp(name, "vkCreateInstance")) { vk_real_create_instance = (void *)f; return (vk_fn)vk_create_instance; }
  if (!strcmp(name, "vkCreateDevice")) { vk_real_create_device = (void *)f; return (vk_fn)vk_create_device; }
  if (!strcmp(name, "vkGetPhysicalDeviceFormatProperties")) { vk_real_fmt_props = (void *)f; return (vk_fn)vk_fmt_props; }
  if (!strcmp(name, "vkGetPhysicalDeviceFormatProperties2") || !strcmp(name, "vkGetPhysicalDeviceFormatProperties2KHR")) { vk_real_fmt_props2 = (void *)f; return (vk_fn)vk_fmt_props2; }
  if (!strcmp(name, "vkGetPhysicalDeviceImageFormatProperties")) { vk_real_img_props = (void *)f; return (vk_fn)vk_img_props; }
  if (!strcmp(name, "vkGetPhysicalDeviceImageFormatProperties2") || !strcmp(name, "vkGetPhysicalDeviceImageFormatProperties2KHR")) { vk_real_img_props2 = (void *)f; return (vk_fn)vk_img_props2; }
  return f;
}
EXPORT void vkpass_report(const char *when) {
  if (!vk_real_gipa) return;
  unsigned long binds = 0, passes = 0;
  for (int k = 0; k < VK_C_MAX; k++) if (vk_c[k].name) { if (!strcmp(vk_c[k].name, "vkCmdBindPipeline")) binds += vk_c[k].calls; else if (!strncmp(vk_c[k].name, "vkCmdBegin", 10)) passes += vk_c[k].calls; }
  glog("%s: pipelines created %lu, pipeline binds %lu, render passes begun %lu, draws issued %lu, failed calls %lu", when, vk_n.pipelines, binds, passes, vk_n.draws, vk_n.failed);
  char row[900] = ""; int rn = 0; unsigned long all13 = 0;
  for (int k = 0; k < VK_C_MAX; k++) if (vk_c[k].name && vk_c[k].calls && vk_is_13(vk_c[k].name)) { all13 += vk_c[k].calls; if (rn < 820) rn += snprintf(row + rn, sizeof row - (size_t)rn, "%s %lu, ", vk_c[k].name, vk_c[k].calls); }
  for (int k = 0; k < VK_R_MAX; k++) if (vk_r[k].name && vk_r[k].calls && vk_is_13(vk_r[k].name)) { all13 += vk_r[k].calls; if (rn < 820) rn += snprintf(row + rn, sizeof row - (size_t)rn, "%s %lu, ", vk_r[k].name, vk_r[k].calls); }
  if (vk_vpn_core && vk_vpn_calls) { all13 += vk_vpn_calls; if (rn < 820) rn += snprintf(row + rn, sizeof row - (size_t)rn, "vkCmdSetViewportWithCount %lu, ", vk_vpn_calls); }
  if (vk_scn_core && vk_scn_calls) { all13 += vk_scn_calls; if (rn < 820) rn += snprintf(row + rn, sizeof row - (size_t)rn, "vkCmdSetScissorWithCount %lu, ", vk_scn_calls); }
  glog("%s: calls of commands that exist only from Vulkan 1.3 on: %lu (%s); loader %u.%u.%u, instance %u.%u.%u, device %u.%u.%u", when, all13, rn ? row : "none", VK_V(vk_ver[0]), VK_V(vk_ver[1]), VK_V(vk_ver[2]));
}
/* vulkan_library: the handle of the device's Vulkan library. Returns 1 when the pass-through can be used. */
EXPORT int vkpass_init(void *vulkan_library) {
  vk_real_gipa = (vk_fn (*)(void *, const char *))dlsym(vulkan_library, "vkGetInstanceProcAddr");
  vk_real_gdpa = (vk_fn (*)(void *, const char *))dlsym(vulkan_library, "vkGetDeviceProcAddr");
  if (!vk_real_gipa || !vk_real_gdpa) { vk_real_gipa = 0; return 0; }
  vk_log_n = getenv("RECOMP_VK_LOG") ? atoi(getenv("RECOMP_VK_LOG")) : 0;
  int (*ver)(uint32_t *) = (int (*)(uint32_t *))vk_real_gipa(0, "vkEnumerateInstanceVersion");
  vk_ver[0] = 1u << 22;                                  /* a loader without this function is Vulkan 1.0 */
  if (ver) ver(&vk_ver[0]);
  glog("pass-through in place");
  return 1;
}

/* The renderer written on Vulkan.
 *
 * The game's own OpenGL layer is 51 small functions (ci-results/recomp/demo-android/render-sites.txt); they ask for 95
 * OpenGL operations. This file carries those operations out directly on Vulkan 1.3: no Mesa, no OpenGL library, no
 * shader compiler on the device (the game's shaders are turned into SPIR-V when the package is built:
 * ci/shader_pack.py, read here through vkr_pack_*). It is not a general OpenGL: it offers what the game was measured
 * to use, and says so in the log when it is asked for anything else.
 *
 * How OpenGL's conventions are kept:
 *   - rows: an image row here is the OpenGL row with the same number, so every coordinate (viewport, scissor, texture
 *     rows, blits, gl_FragCoord) is passed on unchanged. Only the finished picture is turned upside down, by whoever
 *     shows it. Because Vulkan's y axis points the other way, "counter-clockwise" swaps with "clockwise".
 *   - depth: the vertex shaders were given an ending that moves OpenGL's -1..1 into Vulkan's 0..1 (shader_pack.py).
 *   - order: OpenGL calls are recorded into one command buffer in the order they come and handed over at
 *     glFenceSync, glFinish, glReadPixels and when a mapped buffer is needed back.
 *
 * Interface for gl_host.c: vkr_init, vkr_sym, vkr_device, vkr_report. */
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vkr_policy.h"

int vkr_init(void *vulkan_library, int width, int height);
void *vkr_sym(const char *name);
int vkr_device(char *name, int cap, unsigned *vendor);
void vkr_report(const char *when);
void vkr_pack_set(const void *data, size_t size);
int vkr_present(uint8_t *rgba_top_down);
/* The screen. vkr_window: the window the finished pictures go to (Android: an ANativeWindow; elsewhere any non-null value asks for a
 * window that shows nothing, for tests); w, h: size of its pictures; 0 gives the window up. 1 when pictures can go to it straight from
 * the graphics processor. vkr_show: puts the finished picture on that window, with the app's controls over it (overlay: w * h RGBA,
 * rows from the top, colours already multiplied by their alpha; `changed` 0: the same as last time); readback (tests): the picture as
 * shown, w * h RGBA. 0: not shown this way (the caller copies it through the processor instead). vkr_direct: 1 while a window is set. */
int vkr_window(void *native_window, int w, int h);
int vkr_show(const uint8_t *overlay, int changed, uint8_t *readback);
int vkr_direct(void);
/* the type of the device that draws, as Vulkan gives it (1 integrated graphics processor, 2 separate one, 3 virtual, 4 the main
 * processor, 0 other; -1 nothing yet); loader and device versions as major << 22 | minor << 12 | patch */
int vkr_device_type(unsigned *loader_version, unsigned *device_version);
/* counters, for tests: 0 memory blocks held, 1 most held at once, 2 pieces handed out of them, 3 messages of the checking layer,
 * 4 pictures put on the screen by the graphics processor, 5 times the screen's pictures had to be made again,
 * 6 the validation layer's control (1 the layer reported the call that breaks a rule on purpose, 0 it did not, -1 no layer in use) */
long vkr_stat(int which);
int vkr_info(char *out, int cap);

#if !defined(__has_include) || __has_include(<vulkan/vulkan.h>)
#define VK_NO_PROTOTYPES
#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>
#endif
#ifndef VK_API_VERSION_1_3
/* built without the Vulkan headers (or with headers older than 1.3): the renderer is absent and the callers go on with the other ways of drawing */
int vkr_init(void *l, int w, int h) { (void)l; (void)w; (void)h; fprintf(stderr, "[vkr] this build has no Vulkan renderer (built without the Vulkan headers)\n"); return 0; }
void *vkr_sym(const char *n) { (void)n; return 0; }
int vkr_device(char *n, int c, unsigned *v) { (void)n; (void)c; (void)v; return -1; }
void vkr_report(const char *w) { (void)w; }
void vkr_pack_set(const void *d, size_t n) { (void)d; (void)n; }
int vkr_present(uint8_t *px) { (void)px; return 0; }
int vkr_window(void *n, int w, int h) { (void)n; (void)w; (void)h; return 0; }
int vkr_show(const uint8_t *o, int c, uint8_t *r) { (void)o; (void)c; (void)r; return 0; }
int vkr_direct(void) { return 0; }
int vkr_device_type(unsigned *l, unsigned *d) { (void)l; (void)d; return -1; }
long vkr_stat(int w) { (void)w; return 0; }
int vkr_info(char *out, int cap) { if (cap > 0) out[0] = 0; return 0; }
#else
#include "vkr_spv.h"
#include "vkr_show_spv.h"

static void vlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vlog(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt);
  fprintf(stderr, "[vkr] "); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
  va_end(ap);
}
/* something the game asked for that this renderer does not do: said once per kind, counted always */
static unsigned long g_unsupported;
static unsigned long g_validation_msgs;
static int g_sync_validation;                 /* RECOMP_VKR_VALIDATE=2: the layer also checks that what one command writes is made visible to the next that reads it */
static int g_validation_quiet, g_validation_control = -1;   /* the control at the start: one call that breaks a rule on purpose; 1 the layer reported it, 0 it did not */
/* what Khronos' checking layer says (RECOMP_VKR_VALIDATE=1): each kind of message once, all of them counted */
static VKAPI_ATTR VkBool32 VKAPI_CALL validation_said(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *d, void *user) {
  static int32_t seen[128]; static int n;
  (void)type; (void)user;
  g_validation_msgs++;
  if (g_validation_quiet) return VK_FALSE;                 /* the control: counted, not printed */
  int32_t key = d->messageIdNumber;
  const char *msg = d->pMessage ? d->pMessage : "(no text)", *show = msg;
  const char *use = strstr(msg, "usage: ");                /* a synchronization message: its kind is which command read or wrote after which (not the handles) */
  if (use) {
    uint32_t h = (uint32_t)key;
    for (const char *c = use; *c && c < use + 160 && strncmp(c, "_barriers", 9) && strncmp(c, "command", 7); c++) h = (h ^ (uint8_t)*c) * 16777619u;
    const char *fn = strstr(msg, "vkCmd");
    for (const char *c = fn; c && *c && *c != '(' && c < fn + 48; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    key = (int32_t)h;
    if (fn && fn < use) show = fn; else if (use - msg > 260) show = use - 260;
  }
  for (int i = 0; i < n; i++) if (seen[i] == key) return VK_FALSE;
  if (n < 128) seen[n++] = key;
  fprintf(stderr, "[vkr] VALIDATION %s: %.700s\n", (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ? "error" : "warning", show);
  return VK_FALSE;
}
static void once(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char g_once_seen[256][96]; static int g_once_n;
static void once(const char *fmt, ...) {
  char (*seen)[96] = g_once_seen; int n = g_once_n;
  char line[240];
  va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
  g_unsupported++;
  for (int i = 0; i < n; i++) if (!strncmp(seen[i], line, 95)) return;
  if (n < 256) { snprintf(seen[n], 96, "%s", line); g_once_n = n + 1; }
  fprintf(stderr, "[vkr] NOT DONE: %s\n", line);
}

/* ---- Vulkan functions, taken from the library by name ---- */
#define VKR_INSTANCE_FUNCS(X) \
  X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceFeatures2) \
  X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceFormatProperties) \
  X(CreateDevice) X(EnumerateDeviceExtensionProperties)
#define VKR_DEVICE_FUNCS(X) \
  X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(CreateCommandPool) X(AllocateCommandBuffers) X(FreeCommandBuffers) \
  X(BeginCommandBuffer) X(EndCommandBuffer) X(ResetCommandBuffer) X(QueueSubmit) X(CreateFence) X(DestroyFence) X(WaitForFences) X(GetFenceStatus) X(ResetFences) \
  X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) \
  X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
  X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule) \
  X(CreateDescriptorSetLayout) X(CreatePipelineLayout) X(CreateDescriptorPool) X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
  X(CreateGraphicsPipelines) X(DestroyPipeline) \
  X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) X(CmdSetViewport) X(CmdSetScissor) X(CmdSetDepthBias) X(CmdSetStencilReference) \
  X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask) X(CmdSetBlendConstants) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdBindDescriptorSets) \
  X(CmdDraw) X(CmdDrawIndexed) X(CmdClearAttachments) X(CmdPipelineBarrier) X(CmdCopyBuffer) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) \
  X(CmdBlitImage) X(CmdCopyImage) X(CmdPushConstants) X(CreateSemaphore) X(DestroySemaphore) X(CmdClearColorImage) X(CmdClearDepthStencilImage)
/* for the screen and for checking: used only when the library has them */
#define VKR_OPT_INSTANCE_FUNCS(X) \
  X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) \
  X(CreateDebugUtilsMessengerEXT) X(DestroyDebugUtilsMessengerEXT)
#define VKR_OPT_DEVICE_FUNCS(X) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR)
static struct {
  PFN_vkGetInstanceProcAddr GetInstanceProcAddr; PFN_vkCreateInstance CreateInstance; PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
#define X(n) PFN_vk##n n;
  VKR_INSTANCE_FUNCS(X) VKR_DEVICE_FUNCS(X) VKR_OPT_INSTANCE_FUNCS(X) VKR_OPT_DEVICE_FUNCS(X)
#undef X
#ifdef __ANDROID__
  PFN_vkCreateAndroidSurfaceKHR CreateAndroidSurfaceKHR;
#else
  PFN_vkCreateHeadlessSurfaceEXT CreateHeadlessSurfaceEXT;
#endif
} vk;

/* ---- the device ---- */
typedef struct { VkCommandBuffer cmd; VkFence fence; uint64_t serial; unsigned long frame; } Flight;
typedef struct { int kind; uint64_t serial; uint64_t a, b; } Trash;   /* kind: 1 buffer+memory, 2 image+memory, 3 image view, 4 pipeline, 5 shader module, 6 sampler */
static struct {
  int ok, w, h;
  VkInstance inst; VkPhysicalDevice pd; VkDevice dev; VkQueue queue; VkDebugUtilsMessengerEXT debug_messenger; uint32_t qfam;
  VkPhysicalDeviceProperties props; VkPhysicalDeviceMemoryProperties mem; VkPhysicalDeviceFeatures feats;
  uint32_t api, loader_api;
  VkCommandPool pool; VkCommandBuffer cmd; int in_pass;
  uint64_t serial, done;                       /* the command buffer being filled; the last one known to be finished */
  Flight flight[64]; int nflight;
  VkCommandBuffer spare[64]; int nspare; VkFence spare_fence[64]; int nspare_fence;
  Trash *trash; int ntrash, ctrash;
  VkSemaphore sem_wait, sem_signal;            /* for the next hand-over only: wait for this one (a window picture being free), signal that one */
  long mem_blocks, mem_blocks_most, mem_pieces;          /* memory blocks taken from the device (devices allow a few thousand) */
  int has_surface, has_swapchain, validate; unsigned long validation_msgs;
  /* counters for the report */
  unsigned long draws, passes, pipelines, flushes, waits, uploads, upload_bytes, barriers, clears, blits, buf_orphans, buf_stalls, desc_sets, frames, shader_misses, shaders, programs;
} V;

#define CHECK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) vlog("Vulkan error %d: %s", (int)r_, #call); } while (0)

/* ---- the device's memory, handed out in pieces ----
 * A device gives out only a few thousand memory blocks (4096 on many phones) and the game has more textures and buffers than that.
 * So memory is taken from the device in large blocks and each texture or buffer gets a piece of one. Textures and buffers have blocks
 * of their own (devices want distance between the two kinds); blocks for buffers are mapped once, for as long as they live.
 * What is larger than a quarter of a block gets a block to itself. RECOMP_VKR_NO_POOL=1: one block for every piece. */
typedef struct { VkDeviceSize off, size; } MFree;
typedef struct { VkDeviceMemory mem; VkDeviceSize size; uint8_t *map; uint32_t type; int kind, live, shared; MFree *fr; int nfr, cfr; } MBlock;
typedef struct Piece { int block; VkDeviceSize off, size; } Piece;
static MBlock *g_mb; static int g_nmb, g_cmb;
static VkDeviceSize g_mb_size = 32u << 20;
static int g_no_pool = -1;
static int mblock_new(uint32_t type, int kind, VkDeviceSize size, int shared) {
  int at = -1;
  for (int i = 0; i < g_nmb && at < 0; i++) if (!g_mb[i].mem) at = i;
  if (at < 0) {
    if (g_nmb == g_cmb) { g_cmb = g_cmb ? g_cmb * 2 : 64; g_mb = realloc(g_mb, (size_t)g_cmb * sizeof *g_mb); }
    at = g_nmb++;
  }
  MBlock *b = &g_mb[at];
  memset(b, 0, sizeof *b);
  VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, size, type};
  if (vk.AllocateMemory(V.dev, &ai, 0, &b->mem) != VK_SUCCESS) { b->mem = VK_NULL_HANDLE; return -1; }
  if (kind == 0) {
    void *p = 0;
    if (vk.MapMemory(V.dev, b->mem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) { vk.FreeMemory(V.dev, b->mem, 0); b->mem = VK_NULL_HANDLE; return -1; }
    b->map = p;
  }
  b->size = size; b->type = type; b->kind = kind; b->shared = shared;
  b->cfr = 16; b->fr = malloc((size_t)b->cfr * sizeof *b->fr); b->nfr = 1; b->fr[0] = (MFree){0, size};
  if (++V.mem_blocks > V.mem_blocks_most) V.mem_blocks_most = V.mem_blocks;
  return at;
}
static Piece *mblock_take(int bi, VkDeviceSize size, VkDeviceSize align) {
  MBlock *b = &g_mb[bi];
  for (int i = 0; i < b->nfr; i++) {
    VkDeviceSize at = (b->fr[i].off + align - 1) / align * align, end = b->fr[i].off + b->fr[i].size;
    if (at + size > end) continue;
    VkDeviceSize before = at - b->fr[i].off, after = end - (at + size);
    if (before && after) {                                 /* the free range splits in two */
      if (b->nfr == b->cfr) { b->cfr *= 2; b->fr = realloc(b->fr, (size_t)b->cfr * sizeof *b->fr); }
      memmove(&b->fr[i + 2], &b->fr[i + 1], (size_t)(b->nfr - i - 1) * sizeof *b->fr);
      b->fr[i].size = before; b->fr[i + 1] = (MFree){at + size, after}; b->nfr++;
    } else if (before) b->fr[i].size = before;
    else if (after) b->fr[i] = (MFree){at + size, after};
    else { memmove(&b->fr[i], &b->fr[i + 1], (size_t)(b->nfr - i - 1) * sizeof *b->fr); b->nfr--; }
    Piece *pc = malloc(sizeof *pc);
    *pc = (Piece){bi, at, size};
    b->live++; V.mem_pieces++;
    return pc;
  }
  return 0;
}
/* kind: 0 a buffer (mapped), 1 an image */
static Piece *mem_alloc(const VkMemoryRequirements *mr, uint32_t type, int kind) {
  if (g_no_pool < 0) { const char *e = getenv("RECOMP_VKR_NO_POOL"); g_no_pool = e && atoi(e) > 0; }
  VkDeviceSize size = mr->size ? mr->size : 1, align = mr->alignment ? mr->alignment : 1;
  if (kind == 0 && align < 64) align = 64;
  if (!g_no_pool && size <= g_mb_size / 4) {
    for (int i = 0; i < g_nmb; i++) {
      MBlock *b = &g_mb[i];
      if (!b->mem || !b->shared || b->type != type || b->kind != kind) continue;
      Piece *pc = mblock_take(i, size, align);
      if (pc) return pc;
    }
    int bi = mblock_new(type, kind, g_mb_size, 1);
    if (bi >= 0) return mblock_take(bi, size, align);
  }
  int bi = mblock_new(type, kind, size, 0);
  return bi < 0 ? 0 : mblock_take(bi, size, 1);
}
static void mem_free(Piece *pc) {
  if (!pc) return;
  MBlock *b = &g_mb[pc->block];
  int i = 0;
  while (i < b->nfr && b->fr[i].off < pc->off) i++;
  int join_prev = i > 0 && b->fr[i - 1].off + b->fr[i - 1].size == pc->off, join_next = i < b->nfr && pc->off + pc->size == b->fr[i].off;
  if (join_prev && join_next) { b->fr[i - 1].size += pc->size + b->fr[i].size; memmove(&b->fr[i], &b->fr[i + 1], (size_t)(b->nfr - i - 1) * sizeof *b->fr); b->nfr--; }
  else if (join_prev) b->fr[i - 1].size += pc->size;
  else if (join_next) { b->fr[i].off = pc->off; b->fr[i].size += pc->size; }
  else {
    if (b->nfr == b->cfr) { b->cfr *= 2; b->fr = realloc(b->fr, (size_t)b->cfr * sizeof *b->fr); }
    memmove(&b->fr[i + 1], &b->fr[i], (size_t)(b->nfr - i) * sizeof *b->fr);
    b->fr[i] = (MFree){pc->off, pc->size}; b->nfr++;
  }
  b->live--; V.mem_pieces--;
  free(pc);
  if (b->live) return;
  if (b->shared) {                                         /* one empty shared block of each kind stays, for what comes next */
    int other = 0;
    for (int k = 0; k < g_nmb; k++) if (&g_mb[k] != b && g_mb[k].mem && g_mb[k].shared && !g_mb[k].live && g_mb[k].type == b->type && g_mb[k].kind == b->kind) other = 1;
    if (!other) return;
  }
  vk.FreeMemory(V.dev, b->mem, 0);                         /* (frees the mapping with it) */
  free(b->fr);
  memset(b, 0, sizeof *b);
  V.mem_blocks--;
}
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
  for (uint32_t i = 0; i < V.mem.memoryTypeCount; i++)
    if ((bits >> i & 1) && (V.mem.memoryTypes[i].propertyFlags & want) == want) return i;
  return UINT32_MAX;
}
static int g_set_stale;                       /* something a descriptor set may name was given up: the set kept from the last draw is not used again */
/* RECOMP_VKR_LATE=n (tests): the device is taken to be n frames behind. A command buffer counts as finished only n frames
 * after it was handed over, unless somebody waits for it. A software device finishes at once, so without this nothing of
 * what the renderer does while the device is still busy (new memory for a buffer in use, a fence that is not there yet,
 * spare pieces of the rings, descriptor pools kept back) is ever carried out on a test machine; a telephone does it all the time. */
static int g_late;
static char g_lack[900];                      /* formats the game uses and this device does not take as they are (found at the start) */
/* RECOMP_VKR_DIRTY=1 (test sessions): what a graphics processor leaves in new memory is whatever was there before; a software
 * device hands out zeros, so a picture that depends on memory nobody wrote looks right there and wrong on a telephone. With this
 * switch every new image starts as loud magenta (depth 0.37, stencil 0x5A) and every new buffer as bytes 0xA5: what shows
 * never-written memory shows it on the software device too. */
static int g_dirty; static unsigned long g_dirty_imgs, g_dirty_bufs;
/* A new image that can be drawn into starts as zeros (depth 1). OpenGL leaves the content open, the game counts on what a
 * desktop driver gives: memory that holds nothing. A telephone's memory holds what was there before (seen as random pixels in
 * the truck's mirror). RECOMP_VKR_NO_INIT=1: as before, nothing is written. */
static int g_noinit; static unsigned long g_init_imgs;
static unsigned long g_lv_set, g_lv_views;       /* glTexParameter base/max level with a value that narrows the image; views made for it */
static int g_copy_plain;                      /* RECOMP_VKR_COPY_PLAIN=1 (tests): copies between buffers as they were before (see gl_CopyBufferSubData) */
/* how the program writes its buffers (the second REPORT line) */
static struct { unsigned long storage, storage_persist, data_same, data_new, sub, sub_busy, map_w, map_unsync, map_persist, map_inv_buf, map_inv_range, map_busy_noguard,
                inval, inval_mapped, inval_sub, fences, sync_asked, sync_notyet, copied, copied_bytes, persist_most, ck_ranges, ck_bytes, ck_changed,
                copy_n, copy_bytes, copy_kept, ck_copy_ranges, ck_copy_changed, pbo_reads; } BS;
/* With RECOMP_VKR_LATE: the parts of the program's buffers that the draws of a command buffer read are kept as they were when
 * the command buffer was handed over, and compared with the program's memory at the moment the command buffer counts as
 * finished (before the program can learn that it is). A difference: the program wrote over what a device that is behind
 * had still to read, and nothing the renderer answered had allowed it. On such a device the draw gets the new numbers. */
typedef struct { uint32_t name, flags; uint8_t *mem, *copy; size_t size, lo[32], hi[32]; int n, coarse; uint64_t serial; unsigned long frame; } Ck;
static Ck *g_ck_cur, *g_ck_wait;
static int g_nck_cur, g_cck_cur, g_nck_wait, g_cck_wait;
static void ck_flush(void) {                  /* the command buffer is handed over: keep what its draws read */
  for (int i = 0; i < g_nck_cur; i++) {
    Ck *c = &g_ck_cur[i];
    size_t total = 0;
    for (int j = 0; j < c->n; j++) total += c->hi[j] - c->lo[j];
    c->copy = malloc(total ? total : 1);
    if (!c->copy) continue;
    size_t at = 0;
    for (int j = 0; j < c->n; j++) { memcpy(c->copy + at, c->mem + c->lo[j], c->hi[j] - c->lo[j]); at += c->hi[j] - c->lo[j]; }
    BS.ck_ranges += (unsigned long)c->n; BS.ck_bytes += total;
    if (g_nck_wait == g_cck_wait) { g_cck_wait = g_cck_wait ? g_cck_wait * 2 : 256; g_ck_wait = realloc(g_ck_wait, (size_t)g_cck_wait * sizeof *g_ck_wait); }
    g_ck_wait[g_nck_wait++] = *c;
  }
  g_nck_cur = 0;
}
/* The same for the source of a copy between buffers (glCopyBufferSubData), with one difference: the bytes are kept as they are
 * at the call. OpenGL copies as of the call; a device copies when it gets to the command. */
typedef struct { uint8_t *mem, *copy; size_t off, len; uint64_t serial; uint32_t name; unsigned long frame; } CkCopy;
static CkCopy *g_ckc; static int g_nckc, g_cckc;
static void ckc_add(uint8_t *mem, uint32_t name, size_t off, size_t len) {
  if (g_nckc == g_cckc) { g_cckc = g_cckc ? g_cckc * 2 : 64; g_ckc = realloc(g_ckc, (size_t)g_cckc * sizeof *g_ckc); }
  CkCopy *c = &g_ckc[g_nckc];
  c->copy = malloc(len ? len : 1);
  if (!c->copy) return;
  memcpy(c->copy, mem + off, len);
  c->mem = mem; c->off = off; c->len = len; c->serial = V.serial; c->name = name; c->frame = V.frames;
  g_nckc++; BS.ck_copy_ranges++;
}
static void ckc_verify(void) {
  int k = 0;
  for (int i = 0; i < g_nckc; i++) {
    CkCopy *c = &g_ckc[i];
    if (c->serial > V.done) { g_ckc[k++] = *c; continue; }
    if (memcmp(c->copy, c->mem + c->off, c->len)) {
      size_t d = 0, nd = 0;
      while (d < c->len && c->copy[d] == c->mem[c->off + d]) d++;
      for (size_t q = d; q < c->len; q++) nd += c->copy[q] != c->mem[c->off + q];
      if (BS.ck_copy_changed++ < 24)
        vlog("COPYLATE: buffer %u: bytes %zu..%zu were the source of a copy between buffers recorded in command buffer %llu (frame %lu) and the program changed %zu of them, "
             "the first at %zu, before that command buffer counted as finished (frame %lu now)%s",
             c->name, c->off, c->off + c->len, (unsigned long long)c->serial, c->frame, nd, c->off + d, V.frames,
             g_copy_plain ? ": the device would have copied the new bytes" : ": harmless now, the copy was given the bytes of the call");
    }
    free(c->copy);
  }
  g_nckc = k;
}
static void ck_verify(void) {                 /* V.done has moved: before anything else happens, is the memory still what the draws were given? */
  int k = 0;
  for (int i = 0; i < g_nck_wait; i++) {
    Ck *c = &g_ck_wait[i];
    if (c->serial > V.done) { g_ck_wait[k++] = *c; continue; }
    size_t at = 0;
    for (int j = 0; j < c->n; j++) {
      size_t len = c->hi[j] - c->lo[j];
      if (memcmp(c->copy + at, c->mem + c->lo[j], len)) {
        size_t d = 0, nd = 0;
        while (d < len && c->copy[at + d] == c->mem[c->lo[j] + d]) d++;
        for (size_t q = d; q < len; q++) nd += c->copy[at + q] != c->mem[c->lo[j] + q];
        if (BS.ck_changed++ < 40)
          vlog("LATE: buffer %u (%zu bytes, storage flags %#x): bytes %zu..%zu were read by draws of command buffer %llu (frame %lu) and the program changed %zu of them, "
               "the first at %zu, before that command buffer counted as finished (frame %lu now)%s",
               c->name, c->size, c->flags, c->lo[j], c->hi[j], (unsigned long long)c->serial, c->frame, nd, c->lo[j] + d, V.frames, c->coarse ? " [ranges joined: may be more than the draws read]" : "");
      }
      at += len;
    }
    free(c->copy);
  }
  g_nck_wait = k;
}
static void trash(int kind, uint64_t a, uint64_t b) {
  if (!a && !b) return;
  if (kind == 3 || kind == 6 || kind == 1) g_set_stale = 1;
  if (V.ntrash == V.ctrash) { V.ctrash = V.ctrash ? V.ctrash * 2 : 256; V.trash = realloc(V.trash, (size_t)V.ctrash * sizeof *V.trash); }
  V.trash[V.ntrash++] = (Trash){kind, V.serial, a, b};
}
static void trash_empty(void) {
  int k = 0;
  for (int i = 0; i < V.ntrash; i++) {
    Trash *t = &V.trash[i];
    if (t->serial > V.done) { V.trash[k++] = *t; continue; }
    switch (t->kind) {
      case 1: if (t->a) vk.DestroyBuffer(V.dev, (VkBuffer)t->a, 0); mem_free((Piece *)(uintptr_t)t->b); break;
      case 2: if (t->a) vk.DestroyImage(V.dev, (VkImage)t->a, 0); mem_free((Piece *)(uintptr_t)t->b); break;
      case 3: vk.DestroyImageView(V.dev, (VkImageView)t->a, 0); break;
      case 4: vk.DestroyPipeline(V.dev, (VkPipeline)t->a, 0); break;
      case 5: vk.DestroyShaderModule(V.dev, (VkShaderModule)t->a, 0); break;
      case 6: vk.DestroySampler(V.dev, (VkSampler)t->a, 0); break;
    }
  }
  V.ntrash = k;
}
static void pools_recycle(void);
/* which command buffers has the device finished? */
static void flights_poll(int wait_all) {
  int k = 0;
  for (int i = 0; i < V.nflight; i++) {
    Flight *f = &V.flight[i];
    int fin = k == 0 && (wait_all ? (vk.WaitForFences(V.dev, 1, &f->fence, VK_TRUE, UINT64_MAX), 1)
                                  : (!g_late || V.frames >= f->frame + (unsigned long)g_late) && vk.GetFenceStatus(V.dev, f->fence) == VK_SUCCESS);
    if (fin) {
      V.done = f->serial;
      vk.ResetFences(V.dev, 1, &f->fence);
      vk.ResetCommandBuffer(f->cmd, 0);
      if (V.nspare < 64) V.spare[V.nspare++] = f->cmd;
      if (V.nspare_fence < 64) V.spare_fence[V.nspare_fence++] = f->fence; else vk.DestroyFence(V.dev, f->fence, 0);
    } else V.flight[k++] = *f;
  }
  V.nflight = k;
  if (g_nck_wait) ck_verify();
  if (g_nckc) ckc_verify();
  trash_empty();
  pools_recycle();
}
static void cmd_begin(void) {
  if (V.nspare) V.cmd = V.spare[--V.nspare];
  else {
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, V.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    CHECK(vk.AllocateCommandBuffers(V.dev, &ai, &V.cmd));
  }
  VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, 0};
  CHECK(vk.BeginCommandBuffer(V.cmd, &bi));
  V.serial++;
}
static void pass_end(void);
static void state_after_flush(void);
/* The queue is used by the thread that draws; the thread that owns the window takes this lock to give the screen's pictures up
 * (vkr_window with no window) while the other is between two hand-overs. */
static pthread_mutex_t g_qlock;
/* Hands the commands recorded so far to the device. wait: also wait until it has carried them out. Returns the serial handed over. */
static uint64_t flush(int wait) {
  pass_end();
  uint64_t s = V.serial;
  if (g_nck_cur) ck_flush();
  CHECK(vk.EndCommandBuffer(V.cmd));
  if (V.nflight == 64) flights_poll(1);
  VkFence fence;
  if (V.nspare_fence) fence = V.spare_fence[--V.nspare_fence];
  else { VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, 0}; CHECK(vk.CreateFence(V.dev, &fi, 0, &fence)); }
  VkPipelineStageFlags wst = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, V.sem_wait ? 1u : 0u, &V.sem_wait, &wst, 1, &V.cmd, V.sem_signal ? 1u : 0u, &V.sem_signal};
  pthread_mutex_lock(&g_qlock);
  CHECK(vk.QueueSubmit(V.queue, 1, &si, fence));
  pthread_mutex_unlock(&g_qlock);
  V.flight[V.nflight++] = (Flight){V.cmd, fence, s, V.frames};
  V.sem_wait = V.sem_signal = VK_NULL_HANDLE;
  V.flushes++;
  if (wait) { V.waits++; flights_poll(1); } else flights_poll(0);
  cmd_begin();
  state_after_flush();
  return s;
}
/* waits until the command buffer with this serial is finished (it must have been handed over); timeout in ns; 1 finished */
static int serial_wait(uint64_t serial, uint64_t timeout) {
  if (V.done >= serial) return 1;
  for (int i = 0; i < V.nflight; i++)
    if (V.flight[i].serial == serial) {
      if (g_late && !timeout) { flights_poll(0); return V.done >= serial; }
      if (vk.WaitForFences(V.dev, 1, &V.flight[i].fence, VK_TRUE, timeout) != VK_SUCCESS) return 0;
      flights_poll(0);
      if (V.done < serial) flights_poll(1);
      return 1;
    }
  flights_poll(0);
  return V.done >= serial;
}

/* ---- buffers and images of the device ---- */
typedef struct { VkBuffer buf; Piece *mem; uint8_t *map; size_t size; } DevBuf;
static int devbuf_new(DevBuf *b, size_t size, VkBufferUsageFlags usage) {
  memset(b, 0, sizeof *b);
  VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size ? size : 16, usage, VK_SHARING_MODE_EXCLUSIVE, 0, 0};
  if (vk.CreateBuffer(V.dev, &ci, 0, &b->buf) != VK_SUCCESS) return 0;
  VkMemoryRequirements mr; vk.GetBufferMemoryRequirements(V.dev, b->buf, &mr);
  uint32_t t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  if (t == UINT32_MAX) t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (t == UINT32_MAX || !(b->mem = mem_alloc(&mr, t, 0))) { vk.DestroyBuffer(V.dev, b->buf, 0); memset(b, 0, sizeof *b); vlog("no memory for a buffer of %zu bytes", size); return 0; }
  CHECK(vk.BindBufferMemory(V.dev, b->buf, g_mb[b->mem->block].mem, b->mem->off));
  b->map = g_mb[b->mem->block].map + b->mem->off; b->size = size;
  if (g_dirty && b->map && size) { memset(b->map, 0xA5, size); g_dirty_bufs++; }
  return 1;
}
#define BUF_USAGE (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)

typedef struct {
  VkImage img; Piece *mem; VkFormat fmt; int w, h, levels, layers, cube;
  VkImageAspectFlags aspect; VkImageLayout layout;
  VkImageView view;                 /* for sampling: every level and layer; depth only for depth+stencil */
  VkImageView *sub;                 /* for drawing into: two per level and layer (as the format is; sRGB taken as plain numbers), made when first needed */
  VkFormat plain;                   /* an sRGB format's twin without the conversion (else the format itself) */
  uint64_t busy;
} Img;
static VkImageAspectFlags fmt_aspect(VkFormat f) {
  switch (f) {
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_D32_SFLOAT: case VK_FORMAT_X8_D24_UNORM_PACK32: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: case VK_FORMAT_D16_UNORM_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
  }
}
static int fmt_is_block(VkFormat f) { return f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK; }
static void img_layout(Img *im, VkImageLayout want);
static int img_new(Img *im, VkFormat fmt, int w, int h, int levels, int cube, int attach) {
  memset(im, 0, sizeof *im);
  im->fmt = fmt; im->w = w; im->h = h; im->levels = levels; im->layers = cube ? 6 : 1; im->cube = cube; im->aspect = fmt_aspect(fmt);
  VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!fmt_is_block(fmt) && attach) usage |= (im->aspect & VK_IMAGE_ASPECT_COLOR_BIT) ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  im->plain = fmt == VK_FORMAT_R8G8B8A8_SRGB && attach ? VK_FORMAT_R8G8B8A8_UNORM : fmt;
  VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, (cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0) | (im->plain != fmt ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0), VK_IMAGE_TYPE_2D, fmt, {(uint32_t)w, (uint32_t)h, 1}, (uint32_t)levels, (uint32_t)im->layers,
                          VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED};
  VkResult r = vk.CreateImage(V.dev, &ci, 0, &im->img);
  if (r != VK_SUCCESS) { vlog("no image of format %d, %dx%d, %d levels (Vulkan error %d)", (int)fmt, w, h, levels, (int)r); memset(im, 0, sizeof *im); return 0; }
  VkMemoryRequirements mr; vk.GetImageMemoryRequirements(V.dev, im->img, &mr);
  uint32_t t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (t == UINT32_MAX) t = mem_type(mr.memoryTypeBits, 0);
  if (!(im->mem = mem_alloc(&mr, t, 1))) { vlog("no memory for an image %dx%d", w, h); vk.DestroyImage(V.dev, im->img, 0); memset(im, 0, sizeof *im); return 0; }
  CHECK(vk.BindImageMemory(V.dev, im->img, g_mb[im->mem->block].mem, im->mem->off));
  VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, im->img, cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D, fmt,
                              {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                              {(im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : im->aspect, 0, (uint32_t)levels, 0, (uint32_t)im->layers}};
  CHECK(vk.CreateImageView(V.dev, &vi, 0, &im->view));
  im->layout = VK_IMAGE_LAYOUT_UNDEFINED;
  if ((g_dirty || (attach && !g_noinit)) && !fmt_is_block(fmt) && V.cmd) {   /* see g_dirty and g_noinit: the new image starts as zeros, or as something nobody can take for a picture */
    pass_end();
    VkImageSubresourceRange all = {im->aspect, 0, (uint32_t)levels, 0, (uint32_t)im->layers};
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im->img, all};
    vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
    if (im->aspect & VK_IMAGE_ASPECT_COLOR_BIT) {
      VkClearColorValue c; memset(&c, 0, sizeof c);
      if (g_dirty) { c.float32[0] = 1.0f; c.float32[2] = 1.0f; c.float32[3] = 1.0f; }
      vk.CmdClearColorImage(V.cmd, im->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &all);
    } else {
      VkClearDepthStencilValue d = {1.0f, 0};
      if (g_dirty) { d.depth = 0.37f; d.stencil = 0x5A; }
      vk.CmdClearDepthStencilImage(V.cmd, im->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &d, 1, &all);
    }
    im->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    img_layout(im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);   /* a barrier after the clear: whatever writes this image next (an upload, a pass) is ordered after it */
    if (g_dirty) g_dirty_imgs++; else g_init_imgs++;
  }
  return 1;
}
static void img_free(Img *im) {
  if (!im->img) return;
  for (int i = 0; im->sub && i < im->levels * im->layers * 2; i++) if (im->sub[i]) trash(3, (uint64_t)im->sub[i], 0);
  free(im->sub);
  trash(3, (uint64_t)im->view, 0);
  trash(2, (uint64_t)im->img, (uint64_t)(uintptr_t)im->mem);
  memset(im, 0, sizeof *im);
}
/* plain: an sRGB image seen as plain numbers (what OpenGL does when GL_FRAMEBUFFER_SRGB is off: no conversion on writing) */
static VkImageView img_sub(Img *im, int level, int layer, int plain) {
  if (!im->sub) im->sub = calloc((size_t)(im->levels * im->layers * 2), sizeof *im->sub);
  if (im->plain == im->fmt) plain = 0;
  VkImageView *v = &im->sub[(level * im->layers + layer) * 2 + plain];
  if (!*v) {
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, im->img, VK_IMAGE_VIEW_TYPE_2D, plain ? im->plain : im->fmt,
                                {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                                {im->aspect, (uint32_t)level, 1, (uint32_t)layer, 1}};
    CHECK(vk.CreateImageView(V.dev, &vi, 0, v));
  }
  return *v;
}
static VkAccessFlags layout_access(VkImageLayout l) {
  switch (l) {
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return VK_ACCESS_SHADER_READ_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return VK_ACCESS_TRANSFER_READ_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return VK_ACCESS_TRANSFER_WRITE_BIT;
    default: return 0;
  }
}
/* brings the whole image into a layout; only between passes */
static void img_layout(Img *im, VkImageLayout want) {
  im->busy = V.serial;
  if (im->layout == want) return;
  VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, layout_access(im->layout), layout_access(want), im->layout, want,
                            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im->img, {im->aspect, 0, (uint32_t)im->levels, 0, (uint32_t)im->layers}};
  vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
  im->layout = want;
  V.barriers++;
}

/* ---- memory handed out piece by piece: for uploads (staging) and for the uniform values of each draw ----
 * Large buffers; a full one is put aside and used again once the device has finished everything that read from it. */
typedef struct { DevBuf b; size_t used; uint64_t serial; } Chunk;
typedef struct { Chunk cur, spare[8]; int nspare; size_t size; VkBufferUsageFlags usage; uint32_t gen; } Ring;
static Ring g_stage = {.size = 4u << 20, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
static Ring g_ubo = {.size = 1u << 20, .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
static uint8_t *ring_get(Ring *r, size_t size, size_t align, VkBuffer *buf, VkDeviceSize *off) {
  size_t at = (r->cur.used + align - 1) / align * align;
  if (!r->cur.b.buf || at + size > r->cur.b.size) {
    if (r->cur.b.buf) {
      if (r->nspare < 8 && r->cur.b.size == r->size) { r->cur.serial = V.serial; r->spare[r->nspare++] = r->cur; }
      else trash(1, (uint64_t)r->cur.b.buf, (uint64_t)(uintptr_t)r->cur.b.mem);
      memset(&r->cur, 0, sizeof r->cur);
    }
    for (int i = 0; i < r->nspare && !r->cur.b.buf && size <= r->size; i++)
      if (r->spare[i].serial <= V.done) { r->cur = r->spare[i]; r->spare[i] = r->spare[--r->nspare]; }
    if (!r->cur.b.buf && !devbuf_new(&r->cur.b, size > r->size ? size : r->size, r->usage)) return 0;
    r->cur.used = 0; at = 0; r->gen++;
  }
  *buf = r->cur.b.buf; *off = at;
  r->cur.used = at + size;
  return r->cur.b.map + at;
}
static uint8_t *stage_get(size_t size, VkBuffer *buf, VkDeviceSize *off) { return ring_get(&g_stage, size, 16, buf, off); }

/* ---- what OpenGL calls objects: tables by name ---- */
typedef struct { int used; DevBuf d; uint32_t flags; uint64_t busy; int mapped; int drawn, rewrites, ck; uint64_t ck_serial;
                 unsigned long n_map, n_vtx, n_idx, n_csrc, n_cdst, n_pbo; } Buf;                                     /* how often: mapped for writing, read by a draw as vertices, as indices, source and target of a copy, source of a texture upload */
   /* drawn: a draw has read it; rewrites: written again after that */
typedef struct Pending { struct Pending *next; int level, face, w, h; size_t size; uint8_t data[]; } Pending;
typedef struct { int w, h; uint32_t ifmt; } LevelDef;
typedef struct {
  int used; uint32_t target;                 /* 0 until first bound; 0x0DE1 2D, 0x8513 cube */
  Img im;
  LevelDef def[6][16];                       /* what the program defined, per face and level */
  Pending *pending;                          /* data given before the image exists */
  int want_mips;                             /* glGenerateMipmap was called: the image gets its full chain */
  uint32_t sampler_default;                  /* parameters set on the texture itself (glTexParameter): a sampler record of its own */
  int attachable;
  int lv_base, lv_max1;                      /* GL_TEXTURE_BASE_LEVEL; GL_TEXTURE_MAX_LEVEL + 1 (0: never set) */
  VkImageView lv_view; VkImage lv_img; int lv_b, lv_n;   /* the view of those levels alone, for which image, first level and count */
} Tex;
typedef struct {
  int used; uint32_t min, mag, wrap_s, wrap_t, wrap_r, cmp_mode, cmp_func; float aniso, lod_bias, min_lod, max_lod; float border[4];
  VkSampler vs; int dirty;
} Samp;
typedef struct { int used; Img im; uint32_t ifmt; } Rb;
typedef struct { int kind; uint32_t name; int level, face; } Att;      /* kind: 0 nothing, 1 texture, 2 renderbuffer */
typedef struct { int used; Att color[8], depth, stencil; uint32_t draw[8]; int ndraw; uint32_t read; } Fbo;
typedef struct { int enabled, size, integer, normalized; uint32_t type, rel, binding; } VAttr;
typedef struct { uint32_t buffer; int64_t offset; int stride, divisor; } VBind;
typedef struct { int used; VAttr attr[16]; VBind bind[16]; uint32_t element; } Vao;
typedef struct { int used; uint32_t type; uint64_t hash; int have_source, compiled; SpvMod mod; } Shader;
typedef struct { char name[96]; int vs, fs, count, is_sampler, samp; } ULoc;   /* vs, fs: index of the member in each stage's block, -1 none */
typedef struct {
  int used, linked; uint32_t vs, fs;
  SpvMod m[2]; VkShaderModule mod[2];
  ULoc *loc; int nloc;                       /* one record per uniform; an OpenGL location is first[i] + element */
  int *first, nlocs;
  struct { char name[96]; int kind, unit; } samp[32]; int nsamp;
  uint8_t *block[2]; int block_size[2]; int dirty[2];
  uint32_t ubo_off[2], ubo_gen[2]; VkBuffer ubo_buf[2];
  int attr_loc[16];                          /* ATTRn or any other input name -> location; by index of m[0].in */
  struct { char name[64]; uint32_t loc; } frag_bind[8]; int nfrag_bind;
  int nout;                                  /* colour outputs the fragment shader writes (highest location + 1) */
  uint32_t serial;                           /* changes at every link: part of the pipeline key */
} Prog;
typedef struct { uint64_t serial; } Sync;

#define TABLE(T, name) static T *name; static uint32_t name##_n; \
  static T *name##_get(uint32_t id) { return id && id < name##_n && name[id].used ? &name[id] : 0; } \
  static uint32_t name##_new(void) { \
    static uint32_t next = 1; \
    if (next >= name##_n) { uint32_t n = name##_n ? name##_n * 2 : 64; name = realloc(name, n * sizeof(T)); memset(name + name##_n, 0, (n - name##_n) * sizeof(T)); name##_n = n; } \
    memset(&name[next], 0, sizeof(T)); name[next].used = 1; return next++; }
TABLE(Buf, g_buf) TABLE(Tex, g_tex) TABLE(Samp, g_samp) TABLE(Rb, g_rb) TABLE(Fbo, g_fbo) TABLE(Vao, g_vao) TABLE(Shader, g_shader) TABLE(Prog, g_prog)

/* ---- OpenGL state ---- */
enum { UNITS = 32 };
static struct {
  uint32_t unit, tex2d[UNITS], texcube[UNITS], sampler[UNITS];
  uint32_t array_buffer, copy_read, copy_write, unpack_buffer, pack_buffer, uniform_buffer, tex_buffer;
  uint32_t vao, program, draw_fbo, read_fbo, rb;
  int blend, depth_test, cull, scissor, stencil, po_fill, depth_clamp, fb_srgb;
  uint32_t src_rgb, dst_rgb, src_a, dst_a, eq_rgb, eq_a;
  uint8_t cmask[4]; int dmask; uint32_t dfunc;
  struct { uint32_t func, ref, mask, sfail, zfail, zpass, wmask; } st[2];   /* front, back */
  uint32_t cull_mode, front;
  float po_factor, po_units, po_clamp; float dnear, dfar;
  int vp[4], sc[4]; float clear[4]; float clear_depth; int clear_stencil; float blend_color[4];
  int unpack_align, unpack_row, unpack_skip_rows, unpack_skip_px, pack_align, pack_row, pack_skip_rows, pack_skip_px;
  uint32_t err;
  Vao vao0; Fbo fbo0;
  int texset_dirty, fbo_dirty;
} S;
static uint32_t g_win_color, g_win_ds;      /* renderbuffers behind the window's framebuffer (name 0) */
static uint32_t g_white2d, g_whitecube, g_depth1;   /* stand-ins for a sampler with nothing bound */
static uint32_t g_samp_plain;               /* sampler used when neither a sampler object nor texture parameters say otherwise */

static Vao *cur_vao(void) { Vao *v = g_vao_get(S.vao); return v ? v : &S.vao0; }
static Fbo *fbo_of(uint32_t name) { Fbo *f = g_fbo_get(name); return f ? f : &S.fbo0; }

/* ---- formats ---- */
typedef struct { uint32_t gl; VkFormat vk; int px; int kind; } Fmt;   /* px: bytes per pixel (or per 4x4 block); kind: 0 plain, 1 blocks, 2 depth */
static VkFormat g_d24s8 = VK_FORMAT_D24_UNORM_S8_UINT, g_d24 = VK_FORMAT_X8_D24_UNORM_PACK32;
static int g_has_bc = 1; static unsigned long g_bc_unpacked;
static const Fmt *fmt_of(uint32_t ifmt) {
  static Fmt t[] = {
    {0x8058, VK_FORMAT_R8G8B8A8_UNORM, 4, 0}, {0x1908, VK_FORMAT_R8G8B8A8_UNORM, 4, 0}, {4, VK_FORMAT_R8G8B8A8_UNORM, 4, 0},
    {0x8C43, VK_FORMAT_R8G8B8A8_SRGB, 4, 0}, {0x8C42, VK_FORMAT_R8G8B8A8_SRGB, 4, 0},
    {0x8051, VK_FORMAT_R8G8B8A8_UNORM, 4, 0}, {0x1907, VK_FORMAT_R8G8B8A8_UNORM, 4, 0}, {3, VK_FORMAT_R8G8B8A8_UNORM, 4, 0}, {0x8C41, VK_FORMAT_R8G8B8A8_SRGB, 4, 0},
    {0x8229, VK_FORMAT_R8_UNORM, 1, 0}, {0x1903, VK_FORMAT_R8_UNORM, 1, 0}, {0x822B, VK_FORMAT_R8G8_UNORM, 2, 0}, {0x8227, VK_FORMAT_R8G8_UNORM, 2, 0},
    {0x822A, VK_FORMAT_R16_UNORM, 2, 0}, {0x822C, VK_FORMAT_R16G16_UNORM, 4, 0}, {0x805B, VK_FORMAT_R16G16B16A16_UNORM, 8, 0},
    {0x822D, VK_FORMAT_R16_SFLOAT, 2, 0}, {0x822F, VK_FORMAT_R16G16_SFLOAT, 4, 0}, {0x881A, VK_FORMAT_R16G16B16A16_SFLOAT, 8, 0}, {0x881B, VK_FORMAT_R16G16B16A16_SFLOAT, 8, 0},
    {0x822E, VK_FORMAT_R32_SFLOAT, 4, 0}, {0x8230, VK_FORMAT_R32G32_SFLOAT, 8, 0}, {0x8814, VK_FORMAT_R32G32B32A32_SFLOAT, 16, 0},
    {0x8C3A, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4, 0}, {0x8059, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, 0},
    {0x81A5, VK_FORMAT_D16_UNORM, 2, 2}, {0x81A6, VK_FORMAT_X8_D24_UNORM_PACK32, 4, 2}, {0x1902, VK_FORMAT_X8_D24_UNORM_PACK32, 4, 2}, {0x81A7, VK_FORMAT_D32_SFLOAT, 4, 2}, {0x8CAC, VK_FORMAT_D32_SFLOAT, 4, 2},
    {0x88F0, VK_FORMAT_D24_UNORM_S8_UINT, 4, 2}, {0x84F9, VK_FORMAT_D24_UNORM_S8_UINT, 4, 2}, {0x8CAD, VK_FORMAT_D32_SFLOAT_S8_UINT, 8, 2},
    {0x83F0, VK_FORMAT_BC1_RGB_UNORM_BLOCK, 8, 1}, {0x83F1, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, 1}, {0x83F2, VK_FORMAT_BC2_UNORM_BLOCK, 16, 1}, {0x83F3, VK_FORMAT_BC3_UNORM_BLOCK, 16, 1},
    {0x8C4C, VK_FORMAT_BC1_RGB_SRGB_BLOCK, 8, 1}, {0x8C4D, VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 8, 1}, {0x8C4E, VK_FORMAT_BC2_SRGB_BLOCK, 16, 1}, {0x8C4F, VK_FORMAT_BC3_SRGB_BLOCK, 16, 1},
    {0x8DBB, VK_FORMAT_BC4_UNORM_BLOCK, 8, 1}, {0x8DBC, VK_FORMAT_BC4_SNORM_BLOCK, 8, 1}, {0x8DBD, VK_FORMAT_BC5_UNORM_BLOCK, 16, 1}, {0x8DBE, VK_FORMAT_BC5_SNORM_BLOCK, 16, 1},
    {0x8E8C, VK_FORMAT_BC7_UNORM_BLOCK, 16, 1}, {0x8E8D, VK_FORMAT_BC7_SRGB_BLOCK, 16, 1},
  };
  static Fmt out;
  for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
    if (t[i].gl == ifmt) {
      out = t[i];
      if (out.vk == VK_FORMAT_D24_UNORM_S8_UINT) out.vk = g_d24s8;
      if (out.vk == VK_FORMAT_X8_D24_UNORM_PACK32) out.vk = g_d24;
      return &out;
    }
  return 0;
}
static size_t level_bytes(const Fmt *f, int w, int h) { return f->kind == 1 ? (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4) * (size_t)f->px : (size_t)w * (size_t)h * (size_t)f->px; }
/* Pixels as the program hands them (format, type) into the bytes of the image's format. Returns bytes written, 0 when not known. */
static size_t px_convert(uint8_t *dst, const Fmt *f, uint32_t format, uint32_t type, const uint8_t *src, int w, int h, int row_bytes_src) {
  size_t n = (size_t)w * (size_t)h;
  int spp = 0;                                             /* source bytes per pixel */
  if (type == 0x1401) spp = format == 0x1908 || format == 0x80E1 ? 4 : format == 0x1907 || format == 0x80E0 ? 3 : format == 0x8227 ? 2 : 1;
  else if (type == 0x8367 || type == 0x8035) spp = 4;      /* UNSIGNED_INT_8_8_8_8_REV: the same bytes as UNSIGNED_BYTE on this machine */
  else if (type == 0x140B) spp = 2 * (format == 0x1908 ? 4 : format == 0x8227 ? 2 : 1);
  else if (type == 0x1406) spp = 4 * (format == 0x1908 ? 4 : format == 0x1907 ? 3 : format == 0x8227 ? 2 : 1);
  else if (type == 0x1403) spp = 2 * (format == 0x1908 ? 4 : format == 0x8227 ? 2 : 1);
  else if (type == 0x1405 || type == 0x84FA) spp = 4;
  else if (type == 0x8368 || type == 0x8C3B) spp = 4;
  if (!spp) return 0;
  int stride = row_bytes_src ? row_bytes_src : w * spp;
  if (f->kind == 2) {                                      /* depth data from the program: rare, taken only when the bytes agree */
    if (spp != f->px) return 0;
    for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * (size_t)w * (size_t)f->px, src + (size_t)y * (size_t)stride, (size_t)w * (size_t)f->px);
    return n * (size_t)f->px;
  }
  if (type == 0x1401 || type == 0x8367 || type == 0x8035) {
    if (f->px == spp && format != 0x80E1) { for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * (size_t)w * (size_t)spp, src + (size_t)y * (size_t)stride, (size_t)w * (size_t)spp); return n * (size_t)spp; }
    if (f->px == 4 && (spp == 4 || spp == 3)) {
      int bgr = format == 0x80E1 || format == 0x80E0;
      for (int y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * (size_t)stride; uint8_t *d = dst + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; x++, s += spp, d += 4) { d[0] = s[bgr ? 2 : 0]; d[1] = s[1]; d[2] = s[bgr ? 0 : 2]; d[3] = spp == 4 ? s[3] : 255; }
      }
      return n * 4;
    }
    return 0;
  }
  if (f->px != spp) return 0;
  for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * (size_t)w * (size_t)spp, src + (size_t)y * (size_t)stride, (size_t)w * (size_t)spp);
  return n * (size_t)spp;
}

/* ---- buffers ---- */
static uint32_t *buf_binding(uint32_t target) {
  switch (target) {
    case 0x8892: return &S.array_buffer; case 0x8893: return &cur_vao()->element; case 0x8F36: return &S.copy_read; case 0x8F37: return &S.copy_write;
    case 0x88EC: return &S.unpack_buffer; case 0x88EB: return &S.pack_buffer; case 0x8A11: return &S.uniform_buffer; case 0x8C2A: return &S.tex_buffer;
  }
  once("buffer target %#x", target);
  return 0;
}
static Buf *buf_at(uint32_t target) { uint32_t *b = buf_binding(target); return b ? g_buf_get(*b) : 0; }
/* RECOMP_VKR_LATE: a draw of the command buffer being filled reads bytes lo..hi of this buffer. Only buffers the program
 * can still write are followed: made to stay mapped, mapped right now, or written again after a draw had read them. */
static void ck_use(Buf *b, uint32_t name, size_t lo, size_t hi) {
  if (!b->d.map || !((b->flags & 0x40) || b->mapped || b->rewrites)) return;
  if (hi > b->d.size) hi = b->d.size;
  if (lo >= hi) return;
  Ck *c = 0;
  if (b->ck_serial == V.serial && b->ck > 0 && b->ck <= g_nck_cur && g_ck_cur[b->ck - 1].mem == b->d.map && g_ck_cur[b->ck - 1].name == name) c = &g_ck_cur[b->ck - 1];
  if (!c) {
    if (g_nck_cur == g_cck_cur) { g_cck_cur = g_cck_cur ? g_cck_cur * 2 : 64; g_ck_cur = realloc(g_ck_cur, (size_t)g_cck_cur * sizeof *g_ck_cur); }
    c = &g_ck_cur[g_nck_cur++];
    memset(c, 0, sizeof *c);
    c->name = name; c->flags = b->flags; c->mem = b->d.map; c->size = b->d.size; c->serial = V.serial; c->frame = V.frames;
    b->ck = g_nck_cur; b->ck_serial = V.serial;
  }
  for (int j = 0; j < c->n; j++)
    if (lo <= c->hi[j] && hi >= c->lo[j]) { if (lo < c->lo[j]) c->lo[j] = lo; if (hi > c->hi[j]) c->hi[j] = hi; return; }
  if (c->n < 32) { c->lo[c->n] = lo; c->hi[c->n] = hi; c->n++; return; }
  c->coarse = 1;
  if (lo < c->lo[31]) c->lo[31] = lo;
  if (hi > c->hi[31]) c->hi[31] = hi;
}
static struct { int indexed, first, count, instances, base, have; uint32_t type; size_t index_off, vmin, vmax; } DR;   /* the draw being recorded, for ck_use */
static void buf_storage(Buf *b, size_t size, const void *data, uint32_t flags) {
  if (b->d.buf) { trash(1, (uint64_t)b->d.buf, (uint64_t)(uintptr_t)b->d.mem); memset(&b->d, 0, sizeof b->d); }
  devbuf_new(&b->d, size, BUF_USAGE);
  b->flags = flags; b->busy = 0;
  if (data && b->d.map) memcpy(b->d.map, data, size);
}
/* the program is about to write into the buffer from its own side while recorded commands may still read it */
static void buf_before_write(Buf *b, int discard, int unsynchronized) {
  if (!b->d.buf || b->busy <= V.done) return;
  if (discard) {                                           /* the program said the old content can go: new memory, the old stays for what was recorded */
    DevBuf old = b->d;
    if (devbuf_new(&b->d, old.size, BUF_USAGE)) { trash(1, (uint64_t)old.buf, (uint64_t)(uintptr_t)old.mem); b->busy = 0; V.buf_orphans++; S.texset_dirty = 1; return; }
    b->d = old;
  }
  if (unsynchronized) return;                              /* the program takes care itself that it does not write what is still to be read */
  V.buf_stalls++;
  if (b->busy >= V.serial) flush(1); else serial_wait(b->busy, UINT64_MAX);
}
static void gl_GenBuffers(int n, uint32_t *out) { for (int i = 0; i < n; i++) out[i] = g_buf_new(); }
static void gl_DeleteBuffers(int n, const uint32_t *names) {
  for (int i = 0; i < n; i++) {
    Buf *b = g_buf_get(names[i]);
    if (!b) continue;
    if (b->d.buf) trash(1, (uint64_t)b->d.buf, (uint64_t)(uintptr_t)b->d.mem);
    b->used = 0;
  }
}
static void gl_BindBuffer(uint32_t target, uint32_t name) { uint32_t *b = buf_binding(target); if (b) *b = name; }
static void gl_BufferStorage(uint32_t target, intptr_t size, const void *data, uint32_t flags) { Buf *b = buf_at(target); BS.storage++; if (flags & 0x40) { BS.storage_persist++; if ((unsigned long)size > BS.persist_most) BS.persist_most = (unsigned long)size; } if (b) buf_storage(b, (size_t)size, data, flags); }
static void gl_BufferData(uint32_t target, intptr_t size, const void *data, uint32_t usage) {
  Buf *b = buf_at(target); (void)usage;
  if (!b) return;
  if (b->d.buf && b->d.size == (size_t)size) { BS.data_same++; if (b->drawn) b->rewrites++; buf_before_write(b, 1, 0); if (data) memcpy(b->d.map, data, (size_t)size); }
  else { BS.data_new++; buf_storage(b, (size_t)size, data, 0x100 | 0x2); }
}
static void gl_BufferSubData(uint32_t target, intptr_t off, intptr_t size, const void *data) {
  Buf *b = buf_at(target);
  if (!b || !b->d.map || (size_t)(off + size) > b->d.size) return;
  BS.sub++; if (b->busy > V.done) BS.sub_busy++;
  if (b->drawn) b->rewrites++;
  buf_before_write(b, 0, 0);
  memcpy(b->d.map + off, data, (size_t)size);
}
static void *gl_MapBufferRange(uint32_t target, intptr_t off, intptr_t len, uint32_t access) {
  Buf *b = buf_at(target);
  if (!b || !b->d.map || (size_t)(off + len) > b->d.size) { S.err = 0x0502; return 0; }
  if (access & 0x2) {
    if (b->drawn) b->rewrites++;
    b->n_map++;
    BS.map_w++; if (access & 0x20) BS.map_unsync++; if (access & 0x40) BS.map_persist++; if (access & 0x8) BS.map_inv_buf++; if (access & 0x4) BS.map_inv_range++;
    if (!(access & 0x8) && (access & 0x60) && b->busy > V.done) BS.map_busy_noguard++;
    buf_before_write(b, (access & 0x8) != 0, (access & 0x20) || (access & 0x40));   /* write; INVALIDATE_BUFFER; UNSYNCHRONIZED or PERSISTENT */
  }
  else if (b->busy > V.done) { if (b->busy >= V.serial) flush(1); else serial_wait(b->busy, UINT64_MAX); }   /* reading: what was recorded has to be in */
  b->mapped = 1;
  return b->d.map + off;
}
static void *gl_MapBuffer(uint32_t target, uint32_t access) { Buf *b = buf_at(target); return b ? gl_MapBufferRange(target, 0, (intptr_t)b->d.size, access == 0x88B8 ? 1 : 2) : 0; }
static uint8_t gl_UnmapBuffer(uint32_t target) { Buf *b = buf_at(target); if (b) b->mapped = 0; return 1; }
static void gl_FlushMappedBufferRange(uint32_t target, intptr_t off, intptr_t len) { (void)target; (void)off; (void)len; }
/* the old content may go. A buffer the program holds mapped keeps its memory (the program writes through the address it has); the program then guards its writes with fences. */
static void gl_InvalidateBufferData(uint32_t name) { Buf *b = g_buf_get(name); BS.inval++; if (b && b->mapped) BS.inval_mapped++; if (b && !b->mapped) buf_before_write(b, 1, 0); }
/* a part of the content may go: only when the part is the whole buffer is there anything to gain (new memory holds nothing of the rest) */
static void gl_InvalidateBufferSubData(uint32_t name, intptr_t off, intptr_t len) {
  Buf *b = g_buf_get(name); BS.inval_sub++;
  if (b && !b->mapped && off == 0 && (size_t)len >= b->d.size) buf_before_write(b, 1, 0);
}
/* glCopyBufferSubData: one buffer's bytes into another. Whether the game brings its 2D vertices in this way is NOT measured
 * here: the COPIES and BUFUSE lines of the report count it per run. Two things about a copy that a software device does not show
 * and a graphics processor may:
 *  - the device copies when it gets to the command, not at the call. The source's bytes are therefore kept at the call (in the
 *    renderer's own upload memory) and the device copies from there: what the program writes into its buffer afterwards cannot
 *    reach a copy that was asked for before.
 *  - Vulkan asks for a barrier between a copy's write and the draws that read it, and between draws recorded before and the
 *    copy that overwrites what they read. Without them the result is undefined by the rules; whether a given device minds is
 *    not known here (the validation layer's synchronization checks, RECOMP_VKR_VALIDATE=2, tell whether the rules are kept).
 * RECOMP_VKR_COPY_PLAIN=1 (tests): as it was before, straight from the program's buffer and without the barriers. */
static void gl_CopyBufferSubData(uint32_t rt, uint32_t wt, intptr_t ro, intptr_t wo, intptr_t size) {
  Buf *r = buf_at(rt), *w = buf_at(wt);
  if (!r || !w || !r->d.buf || !w->d.buf || size <= 0 || ro < 0 || wo < 0 || (size_t)(ro + size) > r->d.size || (size_t)(wo + size) > w->d.size) { S.err = 0x0501; return; }
  uint32_t *rname = buf_binding(rt);
  BS.copy_n++; BS.copy_bytes += (unsigned long)size; r->n_csrc++; w->n_cdst++;
  pass_end();                                              /* in the order the program gave: after the draws recorded so far */
  if (g_late && r->d.map) ckc_add(r->d.map, rname ? *rname : 0, (size_t)ro, (size_t)size);
  if (g_copy_plain) {
    VkBufferCopy c = {(VkDeviceSize)ro, (VkDeviceSize)wo, (VkDeviceSize)size};
    vk.CmdCopyBuffer(V.cmd, r->d.buf, w->d.buf, 1, &c);
    r->busy = w->busy = V.serial;
    return;
  }
  VkBuffer src = r->d.buf; VkDeviceSize so = (VkDeviceSize)ro;
  if (r->d.map && (size_t)size <= g_stage.size) {
    VkBuffer sb; VkDeviceSize o;
    uint8_t *d = stage_get((size_t)size, &sb, &o);
    if (d) { memcpy(d, r->d.map + ro, (size_t)size); src = sb; so = o; BS.copy_kept++; }
  }
  if (src == r->d.buf) r->busy = V.serial;
  VkBufferMemoryBarrier before = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                                  VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, w->d.buf, (VkDeviceSize)wo, (VkDeviceSize)size};
  vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 1, &before, 0, 0);
  VkBufferCopy c = {so, (VkDeviceSize)wo, (VkDeviceSize)size};
  vk.CmdCopyBuffer(V.cmd, src, w->d.buf, 1, &c);
  VkBufferMemoryBarrier after = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                                 VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, w->d.buf, (VkDeviceSize)wo, (VkDeviceSize)size};
  vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 1, &after, 0, 0);
  V.barriers += 2;
  w->busy = V.serial;
}

/* ---- textures ---- */
static uint32_t *tex_binding(uint32_t target) {
  if (target == 0x0DE1) return &S.tex2d[S.unit];
  if (target == 0x8513 || (target >= 0x8515 && target <= 0x851A)) return &S.texcube[S.unit];
  once("texture target %#x", target);
  return 0;
}
static Tex *tex_at(uint32_t target) { uint32_t *b = tex_binding(target); return b ? g_tex_get(*b) : 0; }
static void gl_GenTextures(int n, uint32_t *out) { for (int i = 0; i < n; i++) out[i] = g_tex_new(); }
static void tex_lv_drop(Tex *t) { if (t->lv_view) trash(3, (uint64_t)t->lv_view, 0); t->lv_view = VK_NULL_HANDLE; t->lv_img = VK_NULL_HANDLE; }
/* What a shader reads of a texture: all the image's levels, or only base level..max level when the program narrowed them
 * (a level outside is not looked at in OpenGL, whatever it holds; a picture drawn into level 0 with the smaller levels never
 * written is read right only this way). */
static VkImageView tex_view(Tex *t) {
  Img *im = &t->im;
  int top = t->lv_max1 > 0 ? t->lv_max1 - 1 : im->levels - 1, b = t->lv_base > 0 ? t->lv_base : 0;
  if (top > im->levels - 1) top = im->levels - 1;
  if (top < 0) top = 0;
  if (b > top) b = top;
  if (!im->img || (b == 0 && top == im->levels - 1)) return im->view;
  if (t->lv_view && t->lv_img == im->img && t->lv_b == b && t->lv_n == top - b + 1) return t->lv_view;
  tex_lv_drop(t);
  VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, im->img, im->cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D, im->fmt,
                              {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                              {(im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : im->aspect, (uint32_t)b, (uint32_t)(top - b + 1), 0, (uint32_t)im->layers}};
  if (vk.CreateImageView(V.dev, &vi, 0, &t->lv_view) != VK_SUCCESS) { t->lv_view = VK_NULL_HANDLE; return im->view; }
  t->lv_img = im->img; t->lv_b = b; t->lv_n = top - b + 1; g_lv_views++;
  return t->lv_view;
}
static void tex_drop_pending(Tex *t) { while (t->pending) { Pending *p = t->pending; t->pending = p->next; free(p); } }
static void gl_DeleteTextures(int n, const uint32_t *names) {
  for (int i = 0; i < n; i++) {
    Tex *t = g_tex_get(names[i]);
    if (!t) continue;
    tex_drop_pending(t); tex_lv_drop(t); img_free(&t->im); t->used = 0;
    for (int u = 0; u < UNITS; u++) { if (S.tex2d[u] == names[i]) S.tex2d[u] = 0; if (S.texcube[u] == names[i]) S.texcube[u] = 0; }
    S.texset_dirty = 1; S.fbo_dirty = 1;
  }
}
static void gl_ActiveTexture(uint32_t unit) { if (unit >= 0x84C0 && unit < 0x84C0 + UNITS) S.unit = unit - 0x84C0; }
static void gl_BindTexture(uint32_t target, uint32_t name) {
  uint32_t *b = tex_binding(target);
  if (!b) return;
  Tex *t = g_tex_get(name);
  if (t && !t->target) t->target = target == 0x0DE1 ? 0x0DE1 : 0x8513;
  if (*b != name) { *b = name; S.texset_dirty = 1; }
}
/* records one copy of bytes into a level of the image; between passes */
static void img_upload(Img *im, int level, int face, int x, int y, int w, int h, const uint8_t *data, size_t size) {
  VkBuffer sb; VkDeviceSize so;
  uint8_t *p = stage_get(size, &sb, &so);
  if (!p) return;
  memcpy(p, data, size);
  pass_end();
  img_layout(im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy c = {so, 0, 0, {im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : im->aspect, (uint32_t)level, (uint32_t)face, 1}, {x, y, 0}, {(uint32_t)w, (uint32_t)h, 1}};
  vk.CmdCopyBufferToImage(V.cmd, sb, im->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
  V.uploads++; V.upload_bytes += size;
}
static int full_chain(int w, int h) { int n = 1; while (w > 1 || h > 1) { w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; n++; } return n; }
static void img_mips(Img *im);
/* Makes the Vulkan image of a texture once the program uses it: the levels it defined (all faces alike), then the data. 1 when there is an image. */
static int tex_realize(Tex *t) {
  if (t->im.img) {
    if (t->pending) {                                      /* data that came for an image that exists (kept when it arrived inside a pass) */
      for (Pending *p = t->pending; p; p = p->next) img_upload(&t->im, p->level, p->face, 0, 0, p->w, p->h, p->data, p->size);
      tex_drop_pending(t);
    }
    return 1;
  }
  LevelDef *d0 = &t->def[0][0];
  if (!d0->w || !d0->h) return 0;
  const Fmt *f = fmt_of(d0->ifmt);
  if (!f) { once("texture format %#x", d0->ifmt); return 0; }
  int cube = t->target == 0x8513, levels = 1;
  for (int l = 1; l < 16; l++) {
    int w = d0->w >> l ? d0->w >> l : 1, h = d0->h >> l ? d0->h >> l : 1;
    if (t->def[0][l].w != w || t->def[0][l].h != h || t->def[0][l].ifmt != d0->ifmt || (d0->w >> (l - 1) <= 1 && d0->h >> (l - 1) <= 1)) break;
    levels = l + 1;
  }
  if (t->want_mips) levels = full_chain(d0->w, d0->h);
  if (!img_new(&t->im, f->vk, d0->w, d0->h, levels, cube, f->kind != 1)) return 0;
  int got0 = 0;
  for (Pending *p = t->pending; p; p = p->next)
    if (p->level < levels) { img_upload(&t->im, p->level, p->face, 0, 0, p->w, p->h, p->data, p->size); got0 |= p->level == 0; }
  tex_drop_pending(t);
  if (t->want_mips && got0) img_mips(&t->im);
  S.texset_dirty = 1;
  return 1;
}
static void tex_define(Tex *t, int face, int level, uint32_t ifmt, int w, int h, const uint8_t *bytes, size_t size) {
  if (level < 0 || level >= 16) return;
  LevelDef *d = &t->def[face][level];
  int same = t->im.img && level < t->im.levels && d->w == w && d->h == h && d->ifmt == ifmt;
  if (t->im.img && !same) {                                /* a different shape: the image is made again at the next use */
    if (level == 0) { for (int f2 = 0; f2 < 6; f2++) for (int l = 1; l < 16; l++) if (f2 == face) t->def[f2][l].w = 0; tex_drop_pending(t); }
    tex_lv_drop(t); img_free(&t->im); S.texset_dirty = 1; S.fbo_dirty = 1;
  }
  d->w = w; d->h = h; d->ifmt = ifmt;
  if (t->target == 0x8513 && face != 0 && level == 0 && !t->def[0][0].w) t->def[0][0] = *d;
  if (!bytes) return;
  if (same && !V.in_pass) { img_upload(&t->im, level, face, 0, 0, w, h, bytes, size); return; }
  Pending *p = malloc(sizeof *p + size);
  if (!p) return;
  p->level = level; p->face = face; p->w = w; p->h = h; p->size = size; memcpy(p->data, bytes, size);
  p->next = 0;
  Pending **tail = &t->pending; while (*tail) tail = &(*tail)->next;
  *tail = p;
  if (same) S.texset_dirty = 1;
}
/* ---- BC (S3TC, RGTC) blocks unpacked on the processor, for devices whose Vulkan cannot sample them ---- */
static void bc_colour(const uint8_t *b, uint8_t out[16][4], int punch) {
  unsigned c0 = b[0] | (unsigned)b[1] << 8, c1 = b[2] | (unsigned)b[3] << 8;
  uint8_t c[4][4];
  for (int i = 0; i < 2; i++) {
    unsigned v = i ? c1 : c0, r = v >> 11 & 31, g = v >> 5 & 63, bl = v & 31;
    c[i][0] = (uint8_t)(r << 3 | r >> 2); c[i][1] = (uint8_t)(g << 2 | g >> 4); c[i][2] = (uint8_t)(bl << 3 | bl >> 2); c[i][3] = 255;
  }
  for (int k = 0; k < 3; k++) {
    if (c0 > c1 || !punch) { c[2][k] = (uint8_t)((2 * c[0][k] + c[1][k]) / 3); c[3][k] = (uint8_t)((c[0][k] + 2 * c[1][k]) / 3); }
    else { c[2][k] = (uint8_t)((c[0][k] + c[1][k]) / 2); c[3][k] = 0; }
  }
  c[2][3] = 255; c[3][3] = (c0 > c1 || !punch) ? 255 : 0;
  for (int i = 0; i < 16; i++) memcpy(out[i], c[b[4 + i / 4] >> (i % 4 * 2) & 3], 4);
}
static void bc_alpha(const uint8_t *b, uint8_t out[16]) {
  unsigned a[8]; a[0] = b[0]; a[1] = b[1];
  if (a[0] > a[1]) for (unsigned i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a[0] + i * a[1]) / 7;
  else { for (unsigned i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a[0] + i * a[1]) / 5; a[6] = 0; a[7] = 255; }
  uint64_t bits = 0;
  for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
  for (int i = 0; i < 16; i++) out[i] = (uint8_t)a[bits >> (3 * i) & 7];
}
/* which plain format stands in for a block format (0: not one this unpacks) and its bytes per pixel */
static uint32_t bc_plain(uint32_t ifmt, int *px) {
  switch (ifmt) {
    case 0x83F0: case 0x83F1: case 0x83F2: case 0x83F3: *px = 4; return 0x8058;
    case 0x8C4C: case 0x8C4D: case 0x8C4E: case 0x8C4F: *px = 4; return 0x8C43;
    case 0x8DBB: case 0x8DBC: *px = 1; return 0x8229;
    case 0x8DBD: case 0x8DBE: *px = 2; return 0x822B;
  }
  return 0;
}
static void bc_unpack(uint32_t ifmt, int w, int h, const uint8_t *src, uint8_t *dst, int px) {
  int kind = (ifmt == 0x83F0 || ifmt == 0x83F1 || ifmt == 0x8C4C || ifmt == 0x8C4D) ? 1 : (ifmt == 0x83F2 || ifmt == 0x8C4E) ? 2 : (ifmt == 0x83F3 || ifmt == 0x8C4F) ? 3 : px == 1 ? 4 : 5;
  for (int by = 0; by < (h + 3) / 4; by++)
    for (int bx = 0; bx < (w + 3) / 4; bx++) {
      uint8_t rgba[16][4], a[16], a2[16];
      if (kind == 1) { bc_colour(src, rgba, 1); if (ifmt == 0x83F0 || ifmt == 0x8C4C) for (int i = 0; i < 16; i++) rgba[i][3] = 255; src += 8; }
      else if (kind == 2) { bc_colour(src + 8, rgba, 0); for (int i = 0; i < 16; i++) rgba[i][3] = (uint8_t)((src[i / 2] >> (i % 2 * 4) & 15) * 17); src += 16; }
      else if (kind == 3) { bc_alpha(src, a); bc_colour(src + 8, rgba, 0); for (int i = 0; i < 16; i++) rgba[i][3] = a[i]; src += 16; }
      else if (kind == 4) { bc_alpha(src, a); src += 8; }
      else { bc_alpha(src, a); bc_alpha(src + 8, a2); src += 16; }
      for (int i = 0; i < 16; i++) {
        int x = bx * 4 + i % 4, y = by * 4 + i / 4;
        if (x >= w || y >= h) continue;
        uint8_t *d = dst + ((size_t)y * (size_t)w + (size_t)x) * (size_t)px;
        if (kind <= 3) memcpy(d, rgba[i], 4); else if (kind == 4) d[0] = a[i]; else { d[0] = a[i]; d[1] = a2[i]; }
      }
    }
}
static const uint8_t *unpack_src(const void *pixels, size_t need) {
  if (!S.unpack_buffer) return pixels;
  Buf *b = g_buf_get(S.unpack_buffer);
  if (!b || !b->d.map || (uintptr_t)pixels + need > b->d.size) return 0;
  b->n_pbo++; BS.pbo_reads++;
  return b->d.map + (uintptr_t)pixels;
}
static int face_of(uint32_t target) { return target >= 0x8515 && target <= 0x851A ? (int)(target - 0x8515) : 0; }
static void gl_TexImage2D(uint32_t target, int level, int ifmt, int w, int h, int border, uint32_t format, uint32_t type, const void *pixels) {
  Tex *t = tex_at(target); (void)border;
  if (!t) return;
  const Fmt *f = fmt_of((uint32_t)ifmt);
  if (!f || f->kind == 1) { once("glTexImage2D with format %#x", ifmt); return; }
  size_t size = level_bytes(f, w, h);
  uint8_t *tmp = 0;
  if ((pixels || S.unpack_buffer) && w > 0 && h > 0) {
    int row = (S.unpack_row ? S.unpack_row : w);
    int spp_guess = type == 0x1401 ? (format == 0x1908 || format == 0x80E1 ? 4 : format == 0x1907 || format == 0x80E0 ? 3 : format == 0x8227 ? 2 : 1) : 0;
    int stride = spp_guess ? ((row * spp_guess + S.unpack_align - 1) / S.unpack_align) * S.unpack_align : 0;
    const uint8_t *src = unpack_src(pixels, 1);
    tmp = src ? malloc(size ? size : 1) : 0;
    if (tmp && !px_convert(tmp, f, format, type, src, w, h, stride)) { once("glTexImage2D data as format %#x type %#x for %#x", format, type, ifmt); free(tmp); tmp = 0; }
  }
  tex_define(t, face_of(target), level, (uint32_t)ifmt, w, h, tmp, size);
  free(tmp);
}
static void gl_CompressedTexImage2D(uint32_t target, int level, uint32_t ifmt, int w, int h, int border, int size, const void *data) {
  Tex *t = tex_at(target); (void)border;
  if (!t) return;
  const Fmt *f = fmt_of(ifmt);
  if (!f || f->kind != 1) { once("glCompressedTexImage2D with format %#x", ifmt); return; }
  const uint8_t *src = unpack_src(data, (size_t)size);
  if ((size_t)size != level_bytes(f, w, h)) { once("glCompressedTexImage2D size %d for %dx%d of %#x", size, w, h, ifmt); return; }
  if (!g_has_bc) {                                         /* this device's Vulkan cannot sample BC blocks: unpacked here into a plain texture */
    int px = 0; uint32_t plain = bc_plain(ifmt, &px);
    uint8_t *tmp = plain && src ? malloc((size_t)w * (size_t)h * (size_t)px + 1) : 0;
    if (!plain) { once("block format %#x on a device without BC textures", ifmt); return; }
    if (tmp) bc_unpack(ifmt, w, h, src, tmp, px);
    tex_define(t, face_of(target), level, plain, w, h, tmp, (size_t)w * (size_t)h * (size_t)px);
    free(tmp); g_bc_unpacked++;
    return;
  }
  tex_define(t, face_of(target), level, ifmt, w, h, src, (size_t)size);
}
static void gl_TexSubImage2D(uint32_t target, int level, int x, int y, int w, int h, uint32_t format, uint32_t type, const void *pixels) {
  Tex *t = tex_at(target);
  if (!t || level < 0 || level >= 16 || w <= 0 || h <= 0) return;
  int face = face_of(target);
  const Fmt *f = fmt_of(t->def[face][level].ifmt ? t->def[face][level].ifmt : t->def[0][0].ifmt);
  if (!f || f->kind == 1) { once("glTexSubImage2D into format %#x", t->def[0][0].ifmt); return; }
  size_t size = level_bytes(f, w, h);
  const uint8_t *src = unpack_src(pixels, 1);
  uint8_t *tmp = src ? malloc(size) : 0;
  int row = (S.unpack_row ? S.unpack_row : w);
  int spp_guess = type == 0x1401 ? (format == 0x1908 || format == 0x80E1 ? 4 : format == 0x1907 || format == 0x80E0 ? 3 : format == 0x8227 ? 2 : 1) : 0;
  int stride = spp_guess ? ((row * spp_guess + S.unpack_align - 1) / S.unpack_align) * S.unpack_align : 0;
  if (!tmp || !px_convert(tmp, f, format, type, src, w, h, stride)) { once("glTexSubImage2D data as format %#x type %#x", format, type); free(tmp); return; }
  if (!tex_realize(t)) { free(tmp); return; }
  if (level < t->im.levels) img_upload(&t->im, level, face, x, y, w, h, tmp, size);
  free(tmp);
}
static void gl_CompressedTexSubImage2D(uint32_t target, int level, int x, int y, int w, int h, uint32_t format, int size, const void *data) {
  Tex *t = tex_at(target);
  if (!t || !tex_realize(t) || level >= t->im.levels) return;
  const uint8_t *src = unpack_src(data, (size_t)size);
  if (src && !g_has_bc) {
    int px = 0; uint32_t plain = bc_plain(format, &px);
    uint8_t *tmp = plain ? malloc((size_t)w * (size_t)h * (size_t)px + 1) : 0;
    if (tmp) { bc_unpack(format, w, h, src, tmp, px); img_upload(&t->im, level, face_of(target), x, y, w, h, tmp, (size_t)w * (size_t)h * (size_t)px); free(tmp); g_bc_unpacked++; }
    return;
  }
  if (src) img_upload(&t->im, level, face_of(target), x, y, w, h, src, (size_t)size);
}
/* every smaller level from the one above it; between passes */
static void img_mips(Img *im) {
  pass_end();
  img_layout(im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  for (int l = 1; l < im->levels; l++) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im->img, {im->aspect, (uint32_t)l, 1, 0, (uint32_t)im->layers}};
    vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
    int sw = im->w >> (l - 1) ? im->w >> (l - 1) : 1, sh = im->h >> (l - 1) ? im->h >> (l - 1) : 1, dw = im->w >> l ? im->w >> l : 1, dh = im->h >> l ? im->h >> l : 1;
    VkImageBlit r = {{im->aspect, (uint32_t)(l - 1), 0, (uint32_t)im->layers}, {{0, 0, 0}, {sw, sh, 1}}, {im->aspect, (uint32_t)l, 0, (uint32_t)im->layers}, {{0, 0, 0}, {dw, dh, 1}}};
    vk.CmdBlitImage(V.cmd, im->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_LINEAR);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
  }
}
static void gl_GenerateMipmap(uint32_t target) {
  Tex *t = tex_at(target);
  if (!t) return;
  if (!t->def[0][0].w) return;
  int want = full_chain(t->def[0][0].w, t->def[0][0].h);
  const Fmt *f = fmt_of(t->def[0][0].ifmt);
  if (!f || f->kind) { once("glGenerateMipmap on format %#x", t->def[0][0].ifmt); return; }
  if (t->im.img && t->im.levels < want) {                  /* the image was made with fewer levels: a new one, the first level copied over */
    Img old = t->im; memset(&t->im, 0, sizeof t->im);
    if (!img_new(&t->im, old.fmt, old.w, old.h, want, old.cube, 1)) { t->im = old; return; }
    tex_lv_drop(t);
    pass_end();
    img_layout(&old, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); img_layout(&t->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy c = {{old.aspect, 0, 0, (uint32_t)old.layers}, {0, 0, 0}, {old.aspect, 0, 0, (uint32_t)old.layers}, {0, 0, 0}, {(uint32_t)old.w, (uint32_t)old.h, 1}};
    vk.CmdCopyImage(V.cmd, old.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->im.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    img_free(&old);
    S.texset_dirty = 1; S.fbo_dirty = 1;
  }
  t->want_mips = 1;
  for (int fc = 0; fc < 6; fc++) for (int l = 1; l < want; l++) { t->def[fc][l].w = t->def[0][0].w >> l ? t->def[0][0].w >> l : 1; t->def[fc][l].h = t->def[0][0].h >> l ? t->def[0][0].h >> l : 1; t->def[fc][l].ifmt = t->def[0][0].ifmt; }
  if (!t->im.img) { tex_realize(t); return; }
  tex_realize(t);
  img_mips(&t->im);
}

/* ---- samplers ---- */
static void samp_defaults(Samp *s) { s->min = 0x2702; s->mag = 0x2601; s->wrap_s = s->wrap_t = s->wrap_r = 0x2901; s->cmp_mode = 0; s->cmp_func = 0x0203; s->aniso = 1; s->lod_bias = 0; s->min_lod = -1000; s->max_lod = 1000; s->dirty = 1; }
static void gl_GenSamplers(int n, uint32_t *out) { for (int i = 0; i < n; i++) { out[i] = g_samp_new(); samp_defaults(&g_samp[out[i]]); } }
static void gl_DeleteSamplers(int n, const uint32_t *names) {
  for (int i = 0; i < n; i++) { Samp *s = g_samp_get(names[i]); if (!s) continue; if (s->vs) trash(6, (uint64_t)s->vs, 0); s->used = 0; }
  S.texset_dirty = 1;
}
static void gl_BindSampler(uint32_t unit, uint32_t name) { if (unit < UNITS && S.sampler[unit] != name) { S.sampler[unit] = name; S.texset_dirty = 1; } }
static void samp_set(Samp *s, uint32_t pname, int iv, float fv) {
  switch (pname) {
    case 0x2801: s->min = (uint32_t)iv; break; case 0x2800: s->mag = (uint32_t)iv; break;
    case 0x2802: s->wrap_s = (uint32_t)iv; break; case 0x2803: s->wrap_t = (uint32_t)iv; break; case 0x8072: s->wrap_r = (uint32_t)iv; break;
    case 0x884C: s->cmp_mode = (uint32_t)iv; break; case 0x884D: s->cmp_func = (uint32_t)iv; break;
    case 0x84FE: s->aniso = fv; break; case 0x8501: s->lod_bias = fv; break; case 0x813A: s->min_lod = fv; break; case 0x813B: s->max_lod = fv; break;
    case 0x813C: case 0x813D: case 0x8A48: break;       /* base level, max level (taken as given by the levels defined), sRGB decode */
    default: once("sampler parameter %#x", pname); return;
  }
  s->dirty = 1; S.texset_dirty = 1;
}
static void gl_SamplerParameteri(uint32_t name, uint32_t pname, int v) { Samp *s = g_samp_get(name); if (s) samp_set(s, pname, v, (float)v); }
static void gl_SamplerParameterf(uint32_t name, uint32_t pname, float v) { Samp *s = g_samp_get(name); if (s) samp_set(s, pname, (int)v, v); }
static void gl_SamplerParameterfv(uint32_t name, uint32_t pname, const float *v) {
  Samp *s = g_samp_get(name);
  if (!s) return;
  if (pname == 0x1004) { memcpy(s->border, v, 16); s->dirty = 1; S.texset_dirty = 1; } else samp_set(s, pname, (int)v[0], v[0]);
}
static Samp *tex_own_sampler(Tex *t) {
  if (!t->sampler_default) { t->sampler_default = g_samp_new(); samp_defaults(&g_samp[t->sampler_default]); }
  return &g_samp[t->sampler_default];
}
static int tex_levels_param(Tex *t, uint32_t pname, int v) {
  if (pname != 0x813C && pname != 0x813D) return 0;
  if (v < 0) v = 0;
  if (v > 1000) v = 1000;
  int was_b = t->lv_base, was_m = t->lv_max1;
  if (pname == 0x813C) t->lv_base = v; else t->lv_max1 = v + 1;
  if (was_b != t->lv_base || was_m != t->lv_max1) {
    S.texset_dirty = 1;
    if ((pname == 0x813C && v > 0) || (pname == 0x813D && t->im.img && v < t->im.levels - 1)) {
      if (g_lv_set++ < 12) vlog("LEVELS: a texture %dx%d with %d levels in its image gets %s level %d", t->def[0][0].w, t->def[0][0].h, t->im.levels, pname == 0x813C ? "base" : "max", v);
    }
  }
  return 1;
}
static void gl_TexParameteri(uint32_t target, uint32_t pname, int v) { Tex *t = tex_at(target); if (t && !tex_levels_param(t, pname, v)) samp_set(tex_own_sampler(t), pname, v, (float)v); }
static void gl_TexParameterf(uint32_t target, uint32_t pname, float v) { Tex *t = tex_at(target); if (t && !tex_levels_param(t, pname, (int)v)) samp_set(tex_own_sampler(t), pname, (int)v, v); }
static VkSamplerAddressMode wrap_of(uint32_t w) {
  switch (w) { case 0x812F: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; case 0x8370: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; case 0x812D: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; case 0x2900: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; }
  return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}
static VkCompareOp cmp_of(uint32_t f) { return f >= 0x0200 && f <= 0x0207 ? (VkCompareOp)(f - 0x0200) : VK_COMPARE_OP_ALWAYS; }
static VkSampler samp_vk(Samp *s) {
  if (s->vs && !s->dirty) return s->vs;
  if (s->vs) trash(6, (uint64_t)s->vs, 0);
  int mip = s->min >= 0x2700;
  VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, 0, 0,
    s->mag == 0x2601 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, (s->min == 0x2601 || s->min == 0x2701 || s->min == 0x2703) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
    (s->min == 0x2702 || s->min == 0x2703) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
    wrap_of(s->wrap_s), wrap_of(s->wrap_t), wrap_of(s->wrap_r), s->lod_bias,
    (s->aniso > 1.0f && V.feats.samplerAnisotropy) ? VK_TRUE : VK_FALSE, s->aniso > V.props.limits.maxSamplerAnisotropy ? V.props.limits.maxSamplerAnisotropy : (s->aniso < 1 ? 1 : s->aniso),
    s->cmp_mode == 0x884E ? VK_TRUE : VK_FALSE, cmp_of(s->cmp_func), mip ? (s->min_lod < 0 ? 0 : s->min_lod) : 0, mip ? s->max_lod : 0.25f,
    (s->border[3] > 0.5f) ? (s->border[0] > 0.5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK) : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE};
  CHECK(vk.CreateSampler(V.dev, &ci, 0, &s->vs));
  s->dirty = 0;
  return s->vs;
}

/* ---- the shaders made ahead of time (ci/shader_pack.py) ---- */
/* zlib's uncompress, taken from the system's library when first needed (every Android has libz.so); 0 when it worked */
static int z_uncompress(unsigned char *dest, unsigned long *dest_len, const unsigned char *source, unsigned long source_len) {
  static int (*fn)(unsigned char *, unsigned long *, const unsigned char *, unsigned long); static int tried;
  if (!tried) {
    tried = 1;
    void *z = dlopen("libz.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!z) z = dlopen("libz.so", RTLD_NOW | RTLD_LOCAL);
    fn = z ? (int (*)(unsigned char *, unsigned long *, const unsigned char *, unsigned long))dlsym(z, "uncompress") : 0;
    if (!fn) vlog("no zlib on this device: the shaders made ahead of time cannot be unpacked");
  }
  return fn ? fn(dest, dest_len, source, source_len) : -1;
}
static const uint8_t *g_pack; static size_t g_pack_size; static uint32_t g_pack_count;
void vkr_pack_set(const void *data, size_t size);
void vkr_pack_set(const void *data, size_t size) {
  g_pack = 0; g_pack_count = 0;
  if (!data || size < 12 || memcmp(data, "VKSP0001", 8)) { vlog("the shader pack is not usable (%zu bytes)", size); return; }
  uint32_t n; memcpy(&n, (const uint8_t *)data + 8, 4);
  if (12 + (size_t)n * 24 > size) { vlog("the shader pack is cut short"); return; }
  g_pack = data; g_pack_size = size; g_pack_count = n;
  vlog("shader pack: %u shaders, %zu bytes", n, size);
}
/* the SPIR-V for a shader text, by the hash of the text; words to be freed by the caller */
static uint32_t *pack_find(uint64_t hash, size_t *nwords, int *stage) {
  uint32_t lo = 0, hi = g_pack_count;
  const uint8_t *tab = g_pack + 12;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2; uint64_t h; memcpy(&h, tab + (size_t)mid * 24, 8);
    if (h == hash) {
      uint32_t f[4]; memcpy(f, tab + (size_t)mid * 24 + 8, 16);
      size_t base = 12 + (size_t)g_pack_count * 24;
      if (base + f[0] + f[1] > g_pack_size || (f[2] & 3)) return 0;
      uint32_t *w = malloc(f[2] ? f[2] : 4);
      unsigned long got = f[2];
      if (!w || z_uncompress((unsigned char *)w, &got, g_pack + base + f[0], f[1]) != 0 || got != f[2]) { free(w); return 0; }
      *nwords = f[2] / 4; *stage = (int)f[3];
      return w;
    }
    if (h < hash) lo = mid + 1; else hi = mid;
  }
  return 0;
}

/* ---- shaders and programs ---- */
static uint32_t gl_CreateShader(uint32_t type) { uint32_t id = g_shader_new(); g_shader[id].type = type; return id; }
static void gl_DeleteShader(uint32_t id) { (void)id; }   /* a shader may be deleted while a program still has to be linked from it: it is kept (a few kilobytes each) */
static void gl_ShaderSource(uint32_t id, int count, const char *const *str, const int *len) {
  Shader *s = g_shader_get(id);
  if (!s) return;
  /* The name of a text is the FNV-1a 64 of it from its "#version" up to its last byte that is not blank or zero: the game hands the
     archive's text with a byte before it (session 41: 172 of 172 texts), so the bytes around the text must not count. ci/shader_pack.py
     names the texts the same way. */
  size_t total = 0;
  for (int i = 0; i < count; i++) total += !str[i] ? 0 : (len && len[i] >= 0) ? (size_t)len[i] : strlen(str[i]);
  char *all = malloc(total + 1); size_t at = 0;
  if (!all) return;
  for (int i = 0; i < count; i++) {
    size_t n = !str[i] ? 0 : (len && len[i] >= 0) ? (size_t)len[i] : strlen(str[i]);
    memcpy(all + at, str[i], n); at += n;
  }
  size_t b = 0, e = total;
  for (size_t k = 0; k + 8 <= total; k++) if (!memcmp(all + k, "#version", 8)) { b = k; break; }
  while (e > b && (all[e - 1] == 0 || all[e - 1] == ' ' || all[e - 1] == '\t' || all[e - 1] == '\r' || all[e - 1] == '\n')) e--;
  uint64_t h = 0xcbf29ce484222325ull;
  for (size_t k = b; k < e; k++) { h ^= (unsigned char)all[k]; h *= 0x100000001b3ull; }
  free(all);
  s->hash = h; s->have_source = 1; s->compiled = 0;
}
static void gl_CompileShader(uint32_t id) {
  Shader *s = g_shader_get(id);
  if (!s || !s->have_source) return;
  spv_free(&s->mod); s->compiled = 0;
  size_t n = 0; int stage = 0;
  uint32_t *w = g_pack ? pack_find(s->hash, &n, &stage) : 0;
  V.shaders++;
  if (!w) { V.shader_misses++; vlog("SHADER MISSING: text %016llx (%s) is not among the shaders made ahead of time", (unsigned long long)s->hash, s->type == 0x8B31 ? "vertex" : "fragment"); return; }
  if (spv_parse(&s->mod, w, n) == 0 && s->mod.stage == (s->type == 0x8B31 ? 0 : 1)) s->compiled = 1;
  else vlog("shader %016llx: the SPIR-V could not be read", (unsigned long long)s->hash);
  free(w);
}
static void gl_GetShaderiv(uint32_t id, uint32_t pname, int *out) {
  Shader *s = g_shader_get(id);
  *out = 0;
  if (!s) return;
  if (pname == 0x8B81) *out = s->compiled; else if (pname == 0x8B4F) *out = (int)s->type; else if (pname == 0x8B84) *out = s->compiled ? 0 : 64;
}
static void gl_GetShaderInfoLog(uint32_t id, int cap, int *len, char *out) {
  Shader *s = g_shader_get(id);
  int n = cap > 0 ? snprintf(out, (size_t)cap, "%s", s && !s->compiled ? "not among the shaders made ahead of time" : "") : 0;
  if (len) *len = n < cap ? n : (cap > 0 ? cap - 1 : 0);
}
static uint32_t g_prog_serial;
static uint32_t gl_CreateProgram(void) { return g_prog_new(); }
static void prog_clear(Prog *p) {
  for (int i = 0; i < 2; i++) { if (p->mod[i]) trash(5, (uint64_t)p->mod[i], 0); p->mod[i] = 0; spv_free(&p->m[i]); free(p->block[i]); p->block[i] = 0; }
  free(p->loc); free(p->first); p->loc = 0; p->first = 0; p->nloc = p->nlocs = p->nsamp = 0; p->linked = 0; p->ubo_buf[0] = p->ubo_buf[1] = 0;
}
static void pipelines_forget_program(uint32_t serial);
static void gl_DeleteProgram(uint32_t id) { Prog *p = g_prog_get(id); if (p) { pipelines_forget_program(p->serial); prog_clear(p); p->used = 0; if (S.program == id) S.program = 0; } }
static void gl_AttachShader(uint32_t id, uint32_t sh) {
  Prog *p = g_prog_get(id); Shader *s = g_shader_get(sh);
  if (p && s) { if (s->type == 0x8B31) p->vs = sh; else p->fs = sh; }
}
static void gl_DetachShader(uint32_t id, uint32_t sh) { (void)id; (void)sh; }
static void gl_BindFragDataLocation(uint32_t id, uint32_t loc, const char *name) {
  Prog *p = g_prog_get(id);
  if (!p || p->nfrag_bind >= 8) return;
  snprintf(p->frag_bind[p->nfrag_bind].name, 64, "%s", name); p->frag_bind[p->nfrag_bind++].loc = loc;
}
static struct { uint32_t prog; char name[64]; uint32_t loc; } g_attr_bind[64]; static int g_nattr_bind;
static void gl_BindAttribLocation(uint32_t id, uint32_t loc, const char *name) {
  if (g_nattr_bind < 64) { g_attr_bind[g_nattr_bind].prog = id; snprintf(g_attr_bind[g_nattr_bind].name, 64, "%s", name); g_attr_bind[g_nattr_bind++].loc = loc; }
}
static ULoc *prog_loc(Prog *p, const char *name) {
  for (int i = 0; i < p->nloc; i++) if (!strcmp(p->loc[i].name, name)) return &p->loc[i];
  p->loc = realloc(p->loc, (size_t)(p->nloc + 1) * sizeof *p->loc);
  ULoc *l = &p->loc[p->nloc++];
  memset(l, 0, sizeof *l); snprintf(l->name, sizeof l->name, "%s", name); l->vs = l->fs = -1; l->count = 1;
  return l;
}
static void gl_LinkProgram(uint32_t id) {
  Prog *p = g_prog_get(id);
  if (!p) return;
  pipelines_forget_program(p->serial);
  prog_clear(p);
  Shader *vs = g_shader_get(p->vs), *fs = g_shader_get(p->fs);
  V.programs++;
  if (!vs || !fs || !vs->compiled || !fs->compiled) { vlog("program %u cannot be linked: a shader is missing", id); return; }
  if (spv_parse(&p->m[0], vs->mod.w, vs->mod.n) || spv_parse(&p->m[1], fs->mod.w, fs->mod.n)) { prog_clear(p); return; }
  SpvMod *mv = &p->m[0], *mf = &p->m[1];
  /* vertex inputs: ATTRn is location n (what the game's layer assumes it can ask for), other names get the free ones */
  uint32_t taken = 0;
  for (int i = 0; i < mv->nin; i++) {
    int loc = -1;
    for (int k = 0; k < g_nattr_bind; k++) if (g_attr_bind[k].prog == id && !strcmp(g_attr_bind[k].name, mv->in[i].name)) loc = (int)g_attr_bind[k].loc;
    if (loc < 0 && !strncmp(mv->in[i].name, "ATTR", 4) && mv->in[i].name[4] >= '0' && mv->in[i].name[4] <= '9') loc = atoi(mv->in[i].name + 4);
    p->attr_loc[i < 16 ? i : 15] = loc;
    if (loc >= 0 && loc < 16) taken |= 1u << loc;
  }
  for (int i = 0; i < mv->nin && i < 16; i++) {
    if (p->attr_loc[i] < 0 || p->attr_loc[i] > 15) { int l = 0; while (l < 15 && (taken >> l & 1)) l++; p->attr_loc[i] = l; taken |= 1u << l; }
    if (mv->in[i].loc_word) mv->w[mv->in[i].loc_word] = (uint32_t)p->attr_loc[i];
  }
  /* what the vertex shader hands to the fragment shader: joined by name */
  int next = mv->nout;
  for (int i = 0; i < mv->nout; i++) if (mv->out[i].loc_word) mv->w[mv->out[i].loc_word] = (uint32_t)i;
  for (int i = 0; i < mf->nin; i++) {
    int at = -1;
    for (int k = 0; k < mv->nout; k++) if (!strcmp(mv->out[k].name, mf->in[i].name)) at = k;
    if (at < 0) at = next++;                               /* nothing writes it: a location of its own, the value is undefined as in OpenGL */
    if (mf->in[i].loc_word) mf->w[mf->in[i].loc_word] = (uint32_t)at;
  }
  /* colour outputs: where the program said (glBindFragDataLocation), else as the compiler numbered them */
  p->nout = 0;
  for (int i = 0; i < mf->nout; i++) {
    int loc = mf->out[i].location < 0 ? i : mf->out[i].location;
    for (int k = 0; k < p->nfrag_bind; k++) if (!strcmp(p->frag_bind[k].name, mf->out[i].name)) loc = (int)p->frag_bind[k].loc;
    if (mf->out[i].loc_word) mf->w[mf->out[i].loc_word] = (uint32_t)loc;
    if (loc + 1 > p->nout) p->nout = loc + 1;
  }
  /* bindings: 0 the vertex shader's uniforms, 1 the fragment shader's, 2.. the samplers of both */
  uint32_t binding = 2;
  for (int st = 0; st < 2; st++) {
    SpvMod *m = &p->m[st];
    if (m->has_block) {
      if (m->block_set_word) m->w[m->block_set_word] = 0;
      if (m->block_bind_word) m->w[m->block_bind_word] = (uint32_t)st;
      p->block_size[st] = (m->block_size + 15) & ~15;
      p->block[st] = calloc(1, (size_t)p->block_size[st] + 16);
      p->dirty[st] = 1;
      for (int k = 0; k < m->nuni; k++) { ULoc *l = prog_loc(p, m->uni[k].name); if (st) l->fs = k; else l->vs = k; if (m->uni[k].count > l->count) l->count = m->uni[k].count; }
    } else p->block_size[st] = 0;
    for (int k = 0; k < m->nsamp && p->nsamp < 32; k++) {
      m->w[m->samp[k].set_word] = 0; m->w[m->samp[k].bind_word] = binding;
      snprintf(p->samp[p->nsamp].name, 96, "%s", m->samp[k].name);
      p->samp[p->nsamp].kind = m->samp[k].kind | (st << 8) | ((int)binding << 16);
      p->samp[p->nsamp].unit = 0;
      ULoc *l = prog_loc(p, m->samp[k].name); l->is_sampler = 1;
      p->nsamp++; binding++;
    }
  }
  p->first = malloc((size_t)(p->nloc + 1) * sizeof(int));
  int at = 0;
  for (int i = 0; i < p->nloc; i++) { p->first[i] = at; at += p->loc[i].count; }
  p->nlocs = at;
  for (int st = 0; st < 2; st++) {
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, p->m[st].n * 4, p->m[st].w};
    if (vk.CreateShaderModule(V.dev, &ci, 0, &p->mod[st]) != VK_SUCCESS) { vlog("program %u: Vulkan refused the %s shader", id, st ? "fragment" : "vertex"); prog_clear(p); return; }
  }
  p->serial = ++g_prog_serial;
  p->linked = 1;
}
static void gl_GetProgramiv(uint32_t id, uint32_t pname, int *out) {
  Prog *p = g_prog_get(id);
  *out = 0;
  if (!p) return;
  switch (pname) {
    case 0x8B82: case 0x8B83: *out = p->linked; break;       /* LINK_STATUS, VALIDATE_STATUS */
    case 0x8B84: *out = p->linked ? 0 : 64; break;
    case 0x8B86: *out = p->nloc; break;                      /* ACTIVE_UNIFORMS */
    case 0x8B87: *out = 96; break;
    case 0x8B89: *out = p->m[0].nin; break;                  /* ACTIVE_ATTRIBUTES */
    case 0x8B8A: *out = 64; break;
    case 0x8B85: *out = 2; break;
    default: once("glGetProgramiv %#x", pname);
  }
}
static void gl_GetProgramInfoLog(uint32_t id, int cap, int *len, char *out) {
  Prog *p = g_prog_get(id);
  int n = cap > 0 ? snprintf(out, (size_t)cap, "%s", p && !p->linked ? "a shader of this program is not among the shaders made ahead of time" : "") : 0;
  if (len) *len = n < cap ? n : (cap > 0 ? cap - 1 : 0);
}
static int gl_GetAttribLocation(uint32_t id, const char *name) {
  Prog *p = g_prog_get(id);
  if (!p || !p->linked) return -1;
  for (int i = 0; i < p->m[0].nin && i < 16; i++) if (!strcmp(p->m[0].in[i].name, name)) return p->attr_loc[i];
  return -1;
}
static int gl_GetUniformLocation(uint32_t id, const char *name) {
  Prog *p = g_prog_get(id);
  if (!p || !p->linked || !name) return -1;
  char base[96]; snprintf(base, sizeof base, "%s", name);
  int el = 0; char *br = strchr(base, '[');
  if (br) { el = atoi(br + 1); *br = 0; }
  for (int i = 0; i < p->nloc; i++) if (!strcmp(p->loc[i].name, base)) return el < p->loc[i].count ? p->first[i] + el : -1;
  return -1;
}
static void gl_UseProgram(uint32_t id) { if (S.program != id) { S.program = id; S.texset_dirty = 1; } }
/* Writes `count` elements of `comps` numbers each (from 4-byte values) into the blocks of the current program, from an OpenGL location on. */
static void uniform_put(int location, int count, int comps, const void *values, int is_int, int matrix_cols) {
  Prog *p = g_prog_get(S.program);
  if (!p || !p->linked || location < 0 || location >= p->nlocs) return;
  int i = 0;
  while (i + 1 < p->nloc && p->first[i + 1] <= location) i++;
  ULoc *l = &p->loc[i];
  int el = location - p->first[i];
  if (l->is_sampler) {
    if (!is_int) return;
    int unit = *(const int *)values;
    for (int k = 0; k < p->nsamp; k++) if (!strcmp(p->samp[k].name, l->name) && p->samp[k].unit != unit) { p->samp[k].unit = unit; S.texset_dirty = 1; }
    return;
  }
  for (int st = 0; st < 2; st++) {
    int k = st ? l->fs : l->vs;
    if (k < 0) continue;
    SpvUni *u = &p->m[st].uni[k];
    int n = count; if (el + n > u->count) n = u->count - el;
    uint8_t *dst = p->block[st] + u->offset;
    const uint32_t *src = values;
    for (int e = 0; e < n; e++) {
      uint8_t *d = dst + (size_t)(el + e) * (size_t)(u->count > 1 ? u->stride : 0);
      const uint32_t *sv = src + (size_t)e * (size_t)comps;
      if (u->cols && matrix_cols) {                          /* a matrix: column by column, each at its stride */
        int rows = u->comps / u->cols, srows = comps / matrix_cols;
        for (int c = 0; c < u->cols && c < matrix_cols; c++) memcpy(d + c * u->col_stride, sv + c * srows, (size_t)(rows < srows ? rows : srows) * 4);
      } else if (u->cols) {                                  /* a matrix set through glUniform4fv and the like: rows of four as they come */
        int rows = u->comps / u->cols;
        for (int c = 0; c < u->cols && c * rows < comps; c++) memcpy(d + c * u->col_stride, sv + c * rows, (size_t)rows * 4);
      } else {
        int nc = comps < u->comps ? comps : u->comps;
        if (u->is_int == is_int) memcpy(d, sv, (size_t)nc * 4);
        else if (u->is_int) for (int c = 0; c < nc; c++) { int v = (int)((const float *)sv)[c]; memcpy(d + c * 4, &v, 4); }
        else for (int c = 0; c < nc; c++) { float v = (float)((const int *)sv)[c]; memcpy(d + c * 4, &v, 4); }
      }
    }
    p->dirty[st] = 1;
  }
}
static void gl_Uniform1fv(int l, int n, const float *v) { uniform_put(l, n, 1, v, 0, 0); }
static void gl_Uniform2fv(int l, int n, const float *v) { uniform_put(l, n, 2, v, 0, 0); }
static void gl_Uniform3fv(int l, int n, const float *v) { uniform_put(l, n, 3, v, 0, 0); }
static void gl_Uniform4fv(int l, int n, const float *v) { uniform_put(l, n, 4, v, 0, 0); }
static void gl_Uniform1iv(int l, int n, const int *v) { uniform_put(l, n, 1, v, 1, 0); }
static void gl_Uniform2iv(int l, int n, const int *v) { uniform_put(l, n, 2, v, 1, 0); }
static void gl_Uniform3iv(int l, int n, const int *v) { uniform_put(l, n, 3, v, 1, 0); }
static void gl_Uniform4iv(int l, int n, const int *v) { uniform_put(l, n, 4, v, 1, 0); }
static void gl_Uniform1i(int l, int a) { uniform_put(l, 1, 1, &a, 1, 0); }
static void gl_Uniform1f(int l, float a) { uniform_put(l, 1, 1, &a, 0, 0); }
static void gl_Uniform2f(int l, float a, float b) { float v[2] = {a, b}; uniform_put(l, 1, 2, v, 0, 0); }
static void gl_Uniform3f(int l, float a, float b, float c) { float v[3] = {a, b, c}; uniform_put(l, 1, 3, v, 0, 0); }
static void gl_Uniform4f(int l, float a, float b, float c, float d) { float v[4] = {a, b, c, d}; uniform_put(l, 1, 4, v, 0, 0); }
static void gl_UniformMatrix4fv(int l, int n, uint8_t transpose, const float *v) {
  if (!transpose) { uniform_put(l, n, 16, v, 0, 4); return; }
  for (int e = 0; e < n; e++) { float t[16]; for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) t[c * 4 + r] = v[e * 16 + r * 4 + c]; uniform_put(l + e, 1, 16, t, 0, 4); }
}
static void gl_UniformMatrix3fv(int l, int n, uint8_t transpose, const float *v) {
  if (!transpose) { uniform_put(l, n, 9, v, 0, 3); return; }
  for (int e = 0; e < n; e++) { float t[9]; for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) t[c * 3 + r] = v[e * 9 + r * 3 + c]; uniform_put(l + e, 1, 9, t, 0, 3); }
}

/* ---- renderbuffers and framebuffers ---- */
static void gl_GenRenderbuffers(int n, uint32_t *out) { for (int i = 0; i < n; i++) out[i] = g_rb_new(); }
static void gl_DeleteRenderbuffers(int n, const uint32_t *names) { for (int i = 0; i < n; i++) { Rb *r = g_rb_get(names[i]); if (r) { img_free(&r->im); r->used = 0; S.fbo_dirty = 1; } } }
static void gl_BindRenderbuffer(uint32_t target, uint32_t name) { (void)target; S.rb = name; }
static void rb_storage(Rb *r, uint32_t ifmt, int w, int h) {
  const Fmt *f = fmt_of(ifmt);
  img_free(&r->im); r->ifmt = ifmt; S.fbo_dirty = 1;
  if (!f || f->kind == 1) { once("renderbuffer format %#x", ifmt); return; }
  img_new(&r->im, f->vk, w, h, 1, 0, 1);
}
static void gl_RenderbufferStorage(uint32_t target, uint32_t ifmt, int w, int h) { Rb *r = g_rb_get(S.rb); (void)target; if (r) rb_storage(r, ifmt, w, h); }
static void gl_RenderbufferStorageMultisample(uint32_t target, int samples, uint32_t ifmt, int w, int h) {
  if (samples > 1) once("multisampled renderbuffer (%d samples): made with one sample", samples);
  gl_RenderbufferStorage(target, ifmt, w, h);
}
static void gl_GenFramebuffers(int n, uint32_t *out) { for (int i = 0; i < n; i++) { out[i] = g_fbo_new(); g_fbo[out[i]].draw[0] = 0x8CE0; g_fbo[out[i]].ndraw = 1; g_fbo[out[i]].read = 0x8CE0; } }
static void gl_DeleteFramebuffers(int n, const uint32_t *names) {
  for (int i = 0; i < n; i++) { Fbo *f = g_fbo_get(names[i]); if (!f) continue; f->used = 0; if (S.draw_fbo == names[i]) S.draw_fbo = 0; if (S.read_fbo == names[i]) S.read_fbo = 0; }
  S.fbo_dirty = 1;
}
static void gl_BindFramebuffer(uint32_t target, uint32_t name) {
  if (target == 0x8D40 || target == 0x8CA9) { if (S.draw_fbo != name) { S.draw_fbo = name; S.fbo_dirty = 1; } }
  if (target == 0x8D40 || target == 0x8CA8) S.read_fbo = name;
}
static Fbo *fbo_target(uint32_t target) { return fbo_of(target == 0x8CA8 ? S.read_fbo : S.draw_fbo); }
static void fbo_attach(uint32_t target, uint32_t attachment, Att a) {
  Fbo *f = fbo_target(target);
  if (f == &S.fbo0) return;
  if (attachment >= 0x8CE0 && attachment < 0x8CE8) f->color[attachment - 0x8CE0] = a;
  else if (attachment == 0x8D00) f->depth = a;
  else if (attachment == 0x8D20) f->stencil = a;
  else if (attachment == 0x821A) f->depth = f->stencil = a;
  else once("framebuffer attachment %#x", attachment);
  S.fbo_dirty = 1;
}
static void gl_FramebufferTexture2D(uint32_t target, uint32_t attachment, uint32_t textarget, uint32_t tex, int level) {
  Tex *t = g_tex_get(tex);
  if (t && !t->target) t->target = textarget == 0x0DE1 ? 0x0DE1 : 0x8513;
  fbo_attach(target, attachment, (Att){tex ? 1 : 0, tex, level, face_of(textarget)});
}
static void gl_FramebufferRenderbuffer(uint32_t target, uint32_t attachment, uint32_t rbtarget, uint32_t rb) { (void)rbtarget; fbo_attach(target, attachment, (Att){rb ? 2 : 0, rb, 0, 0}); }
static Img *att_img(const Att *a) {
  if (a->kind == 1) { Tex *t = g_tex_get(a->name); return t && tex_realize(t) && a->level < t->im.levels ? &t->im : 0; }
  if (a->kind == 2) { Rb *r = g_rb_get(a->name); return r && r->im.img ? &r->im : 0; }
  return 0;
}
static uint32_t gl_CheckFramebufferStatus(uint32_t target) {
  Fbo *f = fbo_target(target);
  if (f == &S.fbo0) return 0x8CD5;
  int any = 0;
  for (int i = 0; i < 8; i++) if (f->color[i].kind) { if (!att_img(&f->color[i])) return 0x8CD6; any = 1; }
  if (f->depth.kind) { if (!att_img(&f->depth)) return 0x8CD6; any = 1; }
  return any ? 0x8CD5 : 0x8CD7;
}
static void gl_DrawBuffers(int n, const uint32_t *bufs) {
  Fbo *f = fbo_of(S.draw_fbo);
  f->ndraw = n > 8 ? 8 : n;
  for (int i = 0; i < f->ndraw; i++) f->draw[i] = bufs[i];
  S.fbo_dirty = 1;
}
static void gl_DrawBuffer(uint32_t buf) { gl_DrawBuffers(1, &buf); }
static void gl_ReadBuffer(uint32_t buf) { fbo_of(S.read_fbo)->read = buf; }

/* ---- plain state ---- */
static int g_dyn_dirty;                       /* viewport, scissor and the other values set outside the pipeline have to be sent again */
static void set_cap(uint32_t cap, int on) {
  switch (cap) {
    case 0x0BE2: S.blend = on; break; case 0x0B71: S.depth_test = on; break; case 0x0B44: S.cull = on; break;
    case 0x0C11: S.scissor = on; g_dyn_dirty = 1; break; case 0x0B90: S.stencil = on; break; case 0x8037: S.po_fill = on; g_dyn_dirty = 1; break;
    case 0x864F: S.depth_clamp = on; break;
    case 0x8DB9: if (S.fb_srgb != on) { S.fb_srgb = on; S.fbo_dirty = 1; } break;
    case 0x809D: case 0x884F: case 0x0BD0: case 0x8642: case 0x0B10: case 0x0B20: case 0x809E: case 0x8C89: case 0x92E0: case 0x8242: case 0x8861: break;   /* multisample, seamless cube maps, dither, point size, smoothing, alpha to coverage, discard, debug output, point sprite: nothing to do here */
    default: once("glEnable/glDisable %#x", cap);
  }
}
static void gl_Enable(uint32_t cap) { set_cap(cap, 1); }
static void gl_Disable(uint32_t cap) { set_cap(cap, 0); }
static uint8_t gl_IsEnabled(uint32_t cap) {
  switch (cap) { case 0x0BE2: return (uint8_t)S.blend; case 0x0B71: return (uint8_t)S.depth_test; case 0x0B44: return (uint8_t)S.cull; case 0x0C11: return (uint8_t)S.scissor; case 0x0B90: return (uint8_t)S.stencil; case 0x8037: return (uint8_t)S.po_fill; }
  return 0;
}
static void gl_BlendFunc(uint32_t s, uint32_t d) { S.src_rgb = S.src_a = s; S.dst_rgb = S.dst_a = d; }
static void gl_BlendFuncSeparate(uint32_t sr, uint32_t dr, uint32_t sa, uint32_t da) { S.src_rgb = sr; S.dst_rgb = dr; S.src_a = sa; S.dst_a = da; }
static void gl_BlendEquation(uint32_t e) { S.eq_rgb = S.eq_a = e; }
static void gl_BlendEquationSeparate(uint32_t rgb, uint32_t a) { S.eq_rgb = rgb; S.eq_a = a; }
static void gl_BlendColor(float r, float g, float b, float a) { S.blend_color[0] = r; S.blend_color[1] = g; S.blend_color[2] = b; S.blend_color[3] = a; g_dyn_dirty = 1; }
static void gl_ColorMask(uint8_t r, uint8_t g, uint8_t b, uint8_t a) { S.cmask[0] = r; S.cmask[1] = g; S.cmask[2] = b; S.cmask[3] = a; }
static void gl_DepthMask(uint8_t on) { S.dmask = on; }
static void gl_DepthFunc(uint32_t f) { S.dfunc = f; }
static void gl_DepthRange(double n, double f) { S.dnear = (float)n; S.dfar = (float)f; g_dyn_dirty = 1; }
static void gl_DepthRangef(float n, float f) { S.dnear = n; S.dfar = f; g_dyn_dirty = 1; }
static void gl_CullFace(uint32_t m) { S.cull_mode = m; }
static void gl_FrontFace(uint32_t m) { S.front = m; }
static void gl_PolygonOffsetClamp(float factor, float units, float clamp) { S.po_factor = factor; S.po_units = units; S.po_clamp = clamp; g_dyn_dirty = 1; }
static void gl_PolygonOffset(float factor, float units) { gl_PolygonOffsetClamp(factor, units, 0); }
static void gl_Viewport(int x, int y, int w, int h) { S.vp[0] = x; S.vp[1] = y; S.vp[2] = w; S.vp[3] = h; g_dyn_dirty = 1; }
static void gl_Scissor(int x, int y, int w, int h) { S.sc[0] = x; S.sc[1] = y; S.sc[2] = w; S.sc[3] = h; g_dyn_dirty = 1; }
static void gl_ClearColor(float r, float g, float b, float a) { S.clear[0] = r; S.clear[1] = g; S.clear[2] = b; S.clear[3] = a; }
static void gl_ClearDepth(double d) { S.clear_depth = (float)d; }
static void gl_ClearDepthf(float d) { S.clear_depth = d; }
static void gl_ClearStencil(int s) { S.clear_stencil = s; }
static void gl_StencilFuncSeparate(uint32_t face, uint32_t func, int ref, uint32_t mask) {
  for (int i = 0; i < 2; i++) if (face == 0x0408 || face == (i ? 0x0405u : 0x0404u)) { S.st[i].func = func; S.st[i].ref = (uint32_t)ref; S.st[i].mask = mask; }
  g_dyn_dirty = 1;
}
static void gl_StencilFunc(uint32_t func, int ref, uint32_t mask) { gl_StencilFuncSeparate(0x0408, func, ref, mask); }
static void gl_StencilOpSeparate(uint32_t face, uint32_t sfail, uint32_t zfail, uint32_t zpass) {
  for (int i = 0; i < 2; i++) if (face == 0x0408 || face == (i ? 0x0405u : 0x0404u)) { S.st[i].sfail = sfail; S.st[i].zfail = zfail; S.st[i].zpass = zpass; }
}
static void gl_StencilOp(uint32_t sfail, uint32_t zfail, uint32_t zpass) { gl_StencilOpSeparate(0x0408, sfail, zfail, zpass); }
static void gl_StencilMaskSeparate(uint32_t face, uint32_t mask) { for (int i = 0; i < 2; i++) if (face == 0x0408 || face == (i ? 0x0405u : 0x0404u)) S.st[i].wmask = mask; g_dyn_dirty = 1; }
static void gl_StencilMask(uint32_t mask) { gl_StencilMaskSeparate(0x0408, mask); }
static void gl_PixelStorei(uint32_t pname, int v) {
  switch (pname) {
    case 0x0CF5: S.unpack_align = v; break; case 0x0CF2: S.unpack_row = v; break; case 0x0CF3: S.unpack_skip_rows = v; break; case 0x0CF4: S.unpack_skip_px = v; break;
    case 0x0D05: S.pack_align = v; break; case 0x0D02: S.pack_row = v; break; case 0x0D03: S.pack_skip_rows = v; break; case 0x0D04: S.pack_skip_px = v; break;
    default: once("glPixelStorei %#x", pname);
  }
}
static void gl_PolygonMode(uint32_t face, uint32_t mode) { (void)face; if (mode != 0x1B02) once("glPolygonMode %#x (wireframe)", mode); }
static void gl_Hint(uint32_t a, uint32_t b) { (void)a; (void)b; }
static void gl_LineWidth(float w) { (void)w; }
static void gl_PointSize(float w) { (void)w; }
static uint32_t gl_GetError(void) { uint32_t e = S.err; S.err = 0; return e; }

/* ---- vertex arrays ---- */
static void gl_GenVertexArrays(int n, uint32_t *out) { for (int i = 0; i < n; i++) { out[i] = g_vao_new(); for (int k = 0; k < 16; k++) { g_vao[out[i]].attr[k].binding = (uint32_t)k; g_vao[out[i]].attr[k].size = 4; g_vao[out[i]].attr[k].type = 0x1406; } } }
static void gl_DeleteVertexArrays(int n, const uint32_t *names) { for (int i = 0; i < n; i++) { Vao *v = g_vao_get(names[i]); if (v) v->used = 0; if (S.vao == names[i]) S.vao = 0; } }
static void gl_BindVertexArray(uint32_t name) { S.vao = name; }
static void gl_EnableVertexAttribArray(uint32_t i) { if (i < 16) cur_vao()->attr[i].enabled = 1; }
static void gl_DisableVertexAttribArray(uint32_t i) { if (i < 16) cur_vao()->attr[i].enabled = 0; }
static void gl_VertexAttribFormat(uint32_t i, int size, uint32_t type, uint8_t normalized, uint32_t rel) { if (i < 16) { VAttr *a = &cur_vao()->attr[i]; a->size = size; a->type = type; a->normalized = normalized; a->integer = 0; a->rel = rel; } }
static void gl_VertexAttribIFormat(uint32_t i, int size, uint32_t type, uint32_t rel) { if (i < 16) { VAttr *a = &cur_vao()->attr[i]; a->size = size; a->type = type; a->normalized = 0; a->integer = 1; a->rel = rel; } }
static void gl_VertexAttribBinding(uint32_t i, uint32_t b) { if (i < 16 && b < 16) cur_vao()->attr[i].binding = b; }
static void gl_VertexBindingDivisor(uint32_t b, uint32_t d) { if (b < 16) cur_vao()->bind[b].divisor = (int)d; }
static void gl_BindVertexBuffer(uint32_t b, uint32_t buf, intptr_t off, int stride) { if (b < 16) { VBind *vb = &cur_vao()->bind[b]; vb->buffer = buf; vb->offset = off; vb->stride = stride; } }
static void gl_BindVertexBuffers(uint32_t first, int n, const uint32_t *bufs, const intptr_t *offs, const int *strides) {
  for (int i = 0; i < n; i++) if (first + (uint32_t)i < 16) { VBind *vb = &cur_vao()->bind[first + (uint32_t)i]; vb->buffer = bufs ? bufs[i] : 0; vb->offset = bufs ? offs[i] : 0; vb->stride = bufs ? strides[i] : 16; }
}
static int type_bytes(uint32_t type) { switch (type) { case 0x1400: case 0x1401: return 1; case 0x1402: case 0x1403: case 0x140B: return 2; } return 4; }
static void gl_VertexAttribPointer(uint32_t i, int size, uint32_t type, uint8_t normalized, int stride, const void *ptr) {
  if (i >= 16) return;
  int comps = size == 0x80E1 ? 4 : size;
  gl_VertexAttribFormat(i, size, type, normalized, 0);
  cur_vao()->attr[i].binding = i;
  gl_BindVertexBuffer(i, S.array_buffer, (intptr_t)ptr, stride ? stride : (type == 0x8D9F || type == 0x8368 ? 4 : comps * type_bytes(type)));
}
static void gl_VertexAttribDivisor(uint32_t i, uint32_t d) { if (i < 16) { cur_vao()->attr[i].binding = i; cur_vao()->bind[i].divisor = (int)d; } }
static VkFormat attr_format(const VAttr *a) {
  int n = a->size == 0x80E1 ? 4 : a->size;
  if (n < 1 || n > 4) return VK_FORMAT_UNDEFINED;
  #define PICK(f1, f2, f3, f4) (n == 1 ? f1 : n == 2 ? f2 : n == 3 ? f3 : f4)
  switch (a->type) {
    case 0x1406: return PICK(VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT);
    case 0x140B: return PICK(VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT);
    case 0x1401:
      if (a->size == 0x80E1) return VK_FORMAT_B8G8R8A8_UNORM;
      if (a->integer) return PICK(VK_FORMAT_R8_UINT, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8A8_UINT);
      if (a->normalized) return PICK(VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM);
      return PICK(VK_FORMAT_R8_USCALED, VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8A8_USCALED);
    case 0x1400:
      if (a->integer) return PICK(VK_FORMAT_R8_SINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R8G8B8A8_SINT);
      if (a->normalized) return PICK(VK_FORMAT_R8_SNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8A8_SNORM);
      return PICK(VK_FORMAT_R8_SSCALED, VK_FORMAT_R8G8_SSCALED, VK_FORMAT_R8G8B8_SSCALED, VK_FORMAT_R8G8B8A8_SSCALED);
    case 0x1403:
      if (a->integer) return PICK(VK_FORMAT_R16_UINT, VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16A16_UINT);
      if (a->normalized) return PICK(VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM);
      return PICK(VK_FORMAT_R16_USCALED, VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16A16_USCALED);
    case 0x1402:
      if (a->integer) return PICK(VK_FORMAT_R16_SINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R16G16B16A16_SINT);
      if (a->normalized) return PICK(VK_FORMAT_R16_SNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM);
      return PICK(VK_FORMAT_R16_SSCALED, VK_FORMAT_R16G16_SSCALED, VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16A16_SSCALED);
    case 0x1405: return a->integer ? PICK(VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT) : VK_FORMAT_UNDEFINED;
    case 0x1404: return a->integer ? PICK(VK_FORMAT_R32_SINT, VK_FORMAT_R32G32_SINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32A32_SINT) : VK_FORMAT_UNDEFINED;
    case 0x8D9F: return a->normalized ? VK_FORMAT_A2B10G10R10_SNORM_PACK32 : VK_FORMAT_A2B10G10R10_SSCALED_PACK32;
    case 0x8368: return a->normalized ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_A2B10G10R10_USCALED_PACK32;
  }
  #undef PICK
  return VK_FORMAT_UNDEFINED;
}

/* ---- where the drawing goes: the pass ---- */
static struct {
  int n, w, h; Img *color[8]; VkImageView cview[8]; VkFormat cfmt[8];
  Img *ds; VkImageView dsview; VkFormat dsfmt; int has_stencil;
  int valid;
} P;
static int g_tex_check = 1;                   /* the textures the program samples have to be looked at again before the next draw */
static VkPipeline g_bound_pipeline; static int g_bind_sets = 1;
static void pass_end(void) {
  if (!V.in_pass) return;
  vk.CmdEndRendering(V.cmd);
  V.in_pass = 0; g_tex_check = 1;
}
static void state_after_flush(void) { g_bound_pipeline = 0; g_dyn_dirty = 1; g_bind_sets = 1; g_tex_check = 1; }
static void target_resolve(void) {
  memset(&P, 0, sizeof P);
  Fbo *f = fbo_of(S.draw_fbo);
  Att win_c = {2, g_win_color, 0, 0}, win_d = {2, g_win_ds, 0, 0};
  int w = 1 << 30, h = 1 << 30;
  for (int i = 0; i < (f == &S.fbo0 ? 1 : f->ndraw); i++) {
    const Att *a = 0;
    if (f == &S.fbo0) a = (f->draw[0] == 0) ? 0 : &win_c;
    else if (f->draw[i] >= 0x8CE0 && f->draw[i] < 0x8CE8) a = &f->color[f->draw[i] - 0x8CE0];
    Img *im = a ? att_img(a) : 0;
    P.n = i + 1;
    if (!im || !(im->aspect & VK_IMAGE_ASPECT_COLOR_BIT)) continue;
    P.color[i] = im; P.cview[i] = img_sub(im, a->level, a->face, !S.fb_srgb); P.cfmt[i] = S.fb_srgb ? im->fmt : im->plain;
    int lw = im->w >> a->level ? im->w >> a->level : 1, lh = im->h >> a->level ? im->h >> a->level : 1;
    if (lw < w) w = lw;
    if (lh < h) h = lh;
  }
  while (P.n > 0 && !P.color[P.n - 1]) P.n--;
  const Att *d = f == &S.fbo0 ? &win_d : (f->depth.kind ? &f->depth : f->stencil.kind ? &f->stencil : 0);
  Img *di = d ? att_img(d) : 0;
  if (di && !(di->aspect & VK_IMAGE_ASPECT_COLOR_BIT)) {
    P.ds = di; P.dsview = img_sub(di, d->level, d->face, 0); P.dsfmt = di->fmt; P.has_stencil = (di->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
    int lw = di->w >> d->level ? di->w >> d->level : 1, lh = di->h >> d->level ? di->h >> d->level : 1;
    if (lw < w) w = lw;
    if (lh < h) h = lh;
  }
  P.w = w; P.h = h;
  P.valid = (P.n > 0 || P.ds) && w < (1 << 30);
}
static int pass_begin(void) {
  if (V.in_pass && !S.fbo_dirty) return 1;
  pass_end();
  target_resolve();                            /* may record uploads (a texture used for the first time) */
  pass_end();
  S.fbo_dirty = 0;
  if (!P.valid) return 0;
  VkRenderingAttachmentInfo ca[8], da;
  for (int i = 0; i < P.n; i++) {
    if (P.color[i]) img_layout(P.color[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    ca[i] = (VkRenderingAttachmentInfo){VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, 0, P.color[i] ? P.cview[i] : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, {{{0}}}};
  }
  if (P.ds) {
    img_layout(P.ds, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    da = (VkRenderingAttachmentInfo){VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, 0, P.dsview, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, {{{0}}}};
  }
  VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, 0, 0, {{0, 0}, {(uint32_t)P.w, (uint32_t)P.h}}, 1, 0, (uint32_t)P.n, ca, P.ds ? &da : 0, P.ds && P.has_stencil ? &da : 0};
  vk.CmdBeginRendering(V.cmd, &ri);
  V.in_pass = 1; V.passes++;
  g_dyn_dirty = 1;
  return 1;
}
static VkRect2D scissor_rect(void) {
  int x0 = 0, y0 = 0, x1 = P.w, y1 = P.h;
  if (S.scissor) {
    if (S.sc[0] > x0) x0 = S.sc[0];
    if (S.sc[1] > y0) y0 = S.sc[1];
    if (S.sc[0] + S.sc[2] < x1) x1 = S.sc[0] + S.sc[2];
    if (S.sc[1] + S.sc[3] < y1) y1 = S.sc[1] + S.sc[3];
  }
  if (x1 < x0) x1 = x0;
  if (y1 < y0) y1 = y0;
  return (VkRect2D){{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
}
static void gl_Clear(uint32_t mask) {
  if (!pass_begin()) return;
  VkClearAttachment at[9]; uint32_t n = 0;
  int any = S.cmask[0] | S.cmask[1] | S.cmask[2] | S.cmask[3], all = S.cmask[0] && S.cmask[1] && S.cmask[2] && S.cmask[3];
  if ((mask & 0x4000) && any) {
    if (!all) once("glClear with only some colour channels allowed: all are cleared");
    for (int i = 0; i < P.n; i++) if (P.color[i]) { at[n] = (VkClearAttachment){VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)i, {{{0}}}}; memcpy(at[n].clearValue.color.float32, S.clear, 16); n++; }
  }
  VkImageAspectFlags a = 0;
  if ((mask & 0x100) && S.dmask && P.ds) a |= VK_IMAGE_ASPECT_DEPTH_BIT;
  if ((mask & 0x400) && P.ds && P.has_stencil) a |= VK_IMAGE_ASPECT_STENCIL_BIT;
  if (a) { at[n] = (VkClearAttachment){a, 0, {{{0}}}}; at[n].clearValue.depthStencil = (VkClearDepthStencilValue){S.clear_depth, (uint32_t)S.clear_stencil}; n++; }
  VkClearRect r = {scissor_rect(), 0, 1};
  if (n && r.rect.extent.width && r.rect.extent.height) { vk.CmdClearAttachments(V.cmd, n, at, 1, &r); V.clears++; }
}

/* ---- pipelines: one per combination of program, vertex layout, target formats and fixed state ---- */
typedef struct {
  uint32_t prog;
  uint8_t topo, ncolor, blend, depth_test, depth_write, depth_func, cull, front, stencil, po, depth_clamp, cmask;
  uint16_t src_rgb, dst_rgb, src_a, dst_a, eq_rgb, eq_a;
  struct { uint16_t func, sfail, zfail, zpass; } st[2];
  uint32_t cfmt[8], dsfmt, has_stencil;
  struct { uint8_t used, binding; uint16_t pad; uint32_t fmt, rel; } attr[16];
  struct { uint32_t stride; uint32_t rate; } bind[16];
} PKey;
typedef struct { PKey key; VkPipeline pipe; int used; } PEntry;
static PEntry *g_pipes; static uint32_t g_pipes_cap, g_pipes_n;
static uint32_t key_hash(const PKey *k) { uint32_t h = 2166136261u; const uint8_t *b = (const uint8_t *)k; for (size_t i = 0; i < sizeof *k; i++) { h ^= b[i]; h *= 16777619u; } return h; }
static void pipelines_forget_program(uint32_t serial) {
  if (!serial) return;
  for (uint32_t i = 0; i < g_pipes_cap; i++) if (g_pipes[i].used == 1 && g_pipes[i].key.prog == serial) { trash(4, (uint64_t)g_pipes[i].pipe, 0); g_pipes[i].used = 2; g_pipes[i].pipe = 0; }   /* 2: a hole that keeps the chain together */
  g_bound_pipeline = 0;
}
static VkBlendFactor blend_factor(uint32_t f) {
  switch (f) {
    case 0: return VK_BLEND_FACTOR_ZERO; case 1: return VK_BLEND_FACTOR_ONE;
    case 0x300: return VK_BLEND_FACTOR_SRC_COLOR; case 0x301: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR; case 0x302: return VK_BLEND_FACTOR_SRC_ALPHA; case 0x303: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 0x304: return VK_BLEND_FACTOR_DST_ALPHA; case 0x305: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA; case 0x306: return VK_BLEND_FACTOR_DST_COLOR; case 0x307: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 0x308: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE; case 0x8001: return VK_BLEND_FACTOR_CONSTANT_COLOR; case 0x8002: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 0x8003: return VK_BLEND_FACTOR_CONSTANT_ALPHA; case 0x8004: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
  }
  once("blend factor %#x", f);
  return VK_BLEND_FACTOR_ONE;
}
static VkBlendOp blend_op(uint32_t e) { switch (e) { case 0x8007: return VK_BLEND_OP_MIN; case 0x8008: return VK_BLEND_OP_MAX; case 0x800A: return VK_BLEND_OP_SUBTRACT; case 0x800B: return VK_BLEND_OP_REVERSE_SUBTRACT; } return VK_BLEND_OP_ADD; }
static VkStencilOp stencil_op(uint32_t o) {
  switch (o) { case 0: return VK_STENCIL_OP_ZERO; case 0x1E01: return VK_STENCIL_OP_REPLACE; case 0x1E02: return VK_STENCIL_OP_INCREMENT_AND_CLAMP; case 0x1E03: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case 0x150A: return VK_STENCIL_OP_INVERT; case 0x8507: return VK_STENCIL_OP_INCREMENT_AND_WRAP; case 0x8508: return VK_STENCIL_OP_DECREMENT_AND_WRAP; }
  return VK_STENCIL_OP_KEEP;
}
static VkDescriptorSetLayout g_layout_cache[2][2][33]; static VkPipelineLayout g_playout_cache[2][2][33];
/* the layout of a program's one descriptor set: 0 and 1 the two uniform blocks (when there), 2.. the samplers */
static VkPipelineLayout prog_layout(Prog *p, VkDescriptorSetLayout *dsl) {
  int hv = p->block_size[0] > 0, hf = p->block_size[1] > 0;
  /* samplers of the vertex stage come first in p->samp; which stage sees a binding matters to Vulkan, so both may */
  if (!g_playout_cache[hv][hf][p->nsamp]) {
    VkDescriptorSetLayoutBinding b[34]; uint32_t n = 0;
    if (hv) b[n++] = (VkDescriptorSetLayoutBinding){0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, 0};
    if (hf) b[n++] = (VkDescriptorSetLayoutBinding){1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0};
    for (int i = 0; i < p->nsamp; i++) b[n++] = (VkDescriptorSetLayoutBinding){(uint32_t)(2 + i), VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0};
    VkDescriptorSetLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, n, b};
    CHECK(vk.CreateDescriptorSetLayout(V.dev, &ci, 0, &g_layout_cache[hv][hf][p->nsamp]));
    VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &g_layout_cache[hv][hf][p->nsamp], 0, 0};
    CHECK(vk.CreatePipelineLayout(V.dev, &pi, 0, &g_playout_cache[hv][hf][p->nsamp]));
  }
  if (dsl) *dsl = g_layout_cache[hv][hf][p->nsamp];
  return g_playout_cache[hv][hf][p->nsamp];
}
static VkPipeline pipeline_make(Prog *p, const PKey *k) {
  VkPipelineShaderStageCreateInfo st[2] = {
    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, p->mod[0], "main", 0},
    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, p->mod[1], "main", 0}};
  VkVertexInputBindingDescription vb[16]; VkVertexInputAttributeDescription va[16]; uint32_t nb = 0, na = 0;
  for (uint32_t i = 0; i < 16; i++) if (k->bind[i].rate) vb[nb++] = (VkVertexInputBindingDescription){i, k->bind[i].stride, k->bind[i].rate == 2 ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
  for (uint32_t i = 0; i < 16; i++) if (k->attr[i].used) va[na++] = (VkVertexInputAttributeDescription){i, k->attr[i].binding, (VkFormat)k->attr[i].fmt, k->attr[i].rel};
  VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, nb, vb, na, va};
  VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, (VkPrimitiveTopology)k->topo, VK_FALSE};
  VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0};
  VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, 0, 0, k->depth_clamp && V.feats.depthClamp, VK_FALSE, VK_POLYGON_MODE_FILL,
    !k->cull ? VK_CULL_MODE_NONE : k->cull == 1 ? VK_CULL_MODE_FRONT_BIT : k->cull == 2 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_AND_BACK,
    k->front ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE, k->po, 0, 0, 0, 1.0f};
  VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT, VK_FALSE, 0, 0, VK_FALSE, VK_FALSE};
  VkStencilOpState so[2];
  for (int i = 0; i < 2; i++) so[i] = (VkStencilOpState){stencil_op(k->st[i].sfail), stencil_op(k->st[i].zpass), stencil_op(k->st[i].zfail), cmp_of(k->st[i].func), 0, 0, 0};
  VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, 0, 0, k->depth_test, k->depth_write, cmp_of(0x0200u + k->depth_func), VK_FALSE, k->stencil, so[0], so[1], 0, 1};
  VkPipelineColorBlendAttachmentState ba[8];
  for (int i = 0; i < k->ncolor; i++)
    ba[i] = (VkPipelineColorBlendAttachmentState){k->blend, blend_factor(k->src_rgb), blend_factor(k->dst_rgb), blend_op(k->eq_rgb), blend_factor(k->src_a), blend_factor(k->dst_a), blend_op(k->eq_a), k->cmask};
  VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, VK_FALSE, VK_LOGIC_OP_COPY, k->ncolor, ba, {0, 0, 0, 0}};
  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
  VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 7, dyn};
  VkFormat cf[8]; for (int i = 0; i < 8; i++) cf[i] = (VkFormat)k->cfmt[i];
  VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, 0, 0, k->ncolor, cf, (fmt_aspect((VkFormat)k->dsfmt) & VK_IMAGE_ASPECT_DEPTH_BIT) && k->dsfmt ? (VkFormat)k->dsfmt : VK_FORMAT_UNDEFINED, k->has_stencil ? (VkFormat)k->dsfmt : VK_FORMAT_UNDEFINED};
  VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, st, &vi, &ia, 0, &vp, &rs, &ms, &ds, &cb, &dy, prog_layout(p, 0), VK_NULL_HANDLE, 0, VK_NULL_HANDLE, 0};
  VkPipeline pipe = 0;
  VkResult r = vk.CreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &ci, 0, &pipe);
  if (r != VK_SUCCESS) { vlog("Vulkan refused a pipeline (error %d)", (int)r); return 0; }
  V.pipelines++;
  return pipe;
}
static VkPipeline pipeline_get(Prog *p, const PKey *k) {
  if (g_pipes_n * 2 >= g_pipes_cap) {
    uint32_t cap = g_pipes_cap ? g_pipes_cap * 2 : 1024; PEntry *old = g_pipes; uint32_t ocap = g_pipes_cap;
    g_pipes = calloc(cap, sizeof *g_pipes); g_pipes_cap = cap; g_pipes_n = 0;
    for (uint32_t i = 0; i < ocap; i++) if (old[i].used == 1) { uint32_t h = key_hash(&old[i].key) & (cap - 1); while (g_pipes[h].used) h = (h + 1) & (cap - 1); g_pipes[h] = old[i]; g_pipes_n++; }
    free(old);
  }
  uint32_t h = key_hash(k) & (g_pipes_cap - 1);
  while (g_pipes[h].used) { if (g_pipes[h].used == 1 && !memcmp(&g_pipes[h].key, k, sizeof *k)) return g_pipes[h].pipe; h = (h + 1) & (g_pipes_cap - 1); }
  g_pipes[h].key = *k; g_pipes[h].pipe = pipeline_make(p, k); g_pipes[h].used = 1; g_pipes_n++;
  return g_pipes[h].pipe;
}

/* ---- descriptor sets: from pools that are emptied once the device has finished with them ---- */
typedef struct { VkDescriptorPool pool; uint64_t serial; } DPool;
static DPool g_dpool, g_dpool_old[32]; static int g_ndpool_old; static uint32_t g_dpool_gen = 1;
static VkDescriptorPool g_dpool_spare[32]; static int g_ndpool_spare;
static void pools_recycle(void) {
  int k = 0;
  for (int i = 0; i < g_ndpool_old; i++) {
    if (g_dpool_old[i].serial <= V.done && g_ndpool_spare < 32) { vk.ResetDescriptorPool(V.dev, g_dpool_old[i].pool, 0); g_dpool_spare[g_ndpool_spare++] = g_dpool_old[i].pool; }
    else g_dpool_old[k++] = g_dpool_old[i];
  }
  g_ndpool_old = k;
}
static VkDescriptorSet set_alloc(VkDescriptorSetLayout layout) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!g_dpool.pool) {
      if (g_ndpool_spare) g_dpool.pool = g_dpool_spare[--g_ndpool_spare];
      else {
        VkDescriptorPoolSize sz[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2048}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192}};
        VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1024, 2, sz};
        CHECK(vk.CreateDescriptorPool(V.dev, &ci, 0, &g_dpool.pool));
      }
      g_dpool_gen++;
    }
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, g_dpool.pool, 1, &layout};
    VkDescriptorSet set = 0;
    if (vk.AllocateDescriptorSets(V.dev, &ai, &set) == VK_SUCCESS) { V.desc_sets++; return set; }
    if (g_ndpool_old == 32) { flush(1); }                  /* every pool is in use: wait for the device, which frees them */
    if (g_ndpool_old < 32) { g_dpool.serial = V.serial; g_dpool_old[g_ndpool_old++] = g_dpool; }
    g_dpool.pool = 0;
  }
  return 0;
}

/* ---- drawing ---- */
static DevBuf g_zero;                         /* what an input reads when the program gave no array for it: 0, 0, 0, 1 */
static struct { VkDescriptorSet set; uint32_t gen, prog; uint64_t key[68]; } g_set_cache;
static Tex *sampler_tex(const Prog *p, int i, Samp **samp) {
  int unit = p->samp[i].unit, kind = p->samp[i].kind & 0xFF;
  if (unit < 0 || unit >= UNITS) unit = 0;
  uint32_t name = (kind & 7) == 1 ? S.texcube[unit] : S.tex2d[unit];
  Tex *t = g_tex_get(name);
  if (!t || !tex_realize(t)) t = g_tex_get((kind & 7) == 1 ? g_whitecube : (kind & 8) ? g_depth1 : g_white2d);
  Samp *s = g_samp_get(S.sampler[unit]);
  if (!s) s = t->sampler_default ? &g_samp[t->sampler_default] : g_samp_get(g_samp_plain);
  *samp = s;
  return t;
}
/* does the device take this format as vertex data? asked once per format */
static int vfmt_ok(VkFormat f) {
  static uint8_t seen[256];
  if ((unsigned)f >= 256) return 1;
  if (!seen[f]) { VkFormatProperties fp; memset(&fp, 0, sizeof fp); vk.GetPhysicalDeviceFormatProperties(V.pd, f, &fp); seen[f] = (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) ? 1 : 2; }
  return seen[f] == 1;
}
static int is_target(const Img *im) { if (P.ds == im) return 1; for (int i = 0; i < P.n; i++) if (P.color[i] == im) return 1; return 0; }
/* Everything a draw needs is brought into place; 0 when the draw cannot be done. */
static int draw_ready(uint32_t mode, int indexed, uint32_t index_type) {
  Prog *p = g_prog_get(S.program);
  if (!p || !p->linked) return 0;
  if (S.vp[2] <= 0 || S.vp[3] <= 0) return 0;
  for (int round = 0;; round++) {
    if (round == 3) return 0;
    /* textures first: making or filling one, or changing how it is used, can only be done between passes */
    if (g_tex_check || S.texset_dirty || S.fbo_dirty) {
      if (S.fbo_dirty) { pass_end(); target_resolve(); }
      for (int i = 0; i < p->nsamp; i++) {
        Samp *s; Tex *t = sampler_tex(p, i, &s);
        if (t->im.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
          if (is_target(&t->im)) { once("a texture is drawn into and read in the same draw"); continue; }
          pass_end(); img_layout(&t->im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
      }
      g_tex_check = 0;
    }
    if (!pass_begin()) return 0;
    if (g_tex_check) continue;                             /* beginning the pass recorded something that ended it again */
    /* the uniform values of this draw */
    uint32_t align = (uint32_t)V.props.limits.minUniformBufferOffsetAlignment; if (align < 16) align = 16;
    VkBuffer ubuf[2] = {0, 0};
    for (int st = 0; st < 2; st++) {
      if (!p->block_size[st]) continue;
      if (p->dirty[st] || p->ubo_gen[st] != g_ubo.gen || !p->ubo_buf[st]) {   /* changed, or the buffer its last copy was in is no longer the current one */
        VkDeviceSize off;
        uint8_t *d = ring_get(&g_ubo, (size_t)p->block_size[st], align, &p->ubo_buf[st], &off);
        if (!d) return 0;
        memcpy(d, p->block[st], (size_t)p->block_size[st]);
        p->ubo_off[st] = (uint32_t)off; p->ubo_gen[st] = g_ubo.gen; p->dirty[st] = 0;
      }
      ubuf[st] = p->ubo_buf[st];
    }
    /* the descriptor set: the same as for the draw before when nothing it names changed */
    uint64_t key[68]; memset(key, 0, sizeof key);
    VkDescriptorImageInfo ii[32];
    for (int i = 0; i < p->nsamp; i++) {
      Samp *s; Tex *t = sampler_tex(p, i, &s);
      ii[i] = (VkDescriptorImageInfo){samp_vk(s), tex_view(t), t->im.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : t->im.layout};
      key[i * 2] = (uint64_t)ii[i].sampler; key[i * 2 + 1] = (uint64_t)ii[i].imageView;
    }
    key[64] = (uint64_t)ubuf[0]; key[65] = (uint64_t)ubuf[1]; key[66] = p->serial; key[67] = (uint64_t)p->nsamp;
    if (!g_set_cache.set || g_set_stale || g_set_cache.gen != g_dpool_gen || g_set_cache.prog != p->serial || memcmp(key, g_set_cache.key, sizeof key)) {
      g_set_stale = 0;
      VkDescriptorSetLayout dsl; prog_layout(p, &dsl);
      VkDescriptorSet set = set_alloc(dsl);
      if (!set) return 0;
      if (!V.in_pass) { g_set_cache.set = 0; continue; }   /* the device had to be waited for: begin again */
      VkWriteDescriptorSet wr[34]; VkDescriptorBufferInfo bi[2]; uint32_t n = 0;
      for (int st = 0; st < 2; st++) if (p->block_size[st]) {
        bi[st] = (VkDescriptorBufferInfo){ubuf[st], 0, (VkDeviceSize)p->block_size[st]};
        wr[n++] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set, (uint32_t)st, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 0, &bi[st], 0};
      }
      for (int i = 0; i < p->nsamp; i++) wr[n++] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set, (uint32_t)(2 + i), 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[i], 0, 0};
      if (n) vk.UpdateDescriptorSets(V.dev, n, wr, 0, 0);
      g_set_cache.set = set; g_set_cache.gen = g_dpool_gen; g_set_cache.prog = p->serial; memcpy(g_set_cache.key, key, sizeof key);
      g_bind_sets = 1;
    }
    S.texset_dirty = 0;
    break;
  }
  /* the pipeline */
  static const uint8_t topo[7] = {VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, 255, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN};
  if (mode > 6 || topo[mode] == 255) { once("draw mode %#x", mode); return 0; }
  PKey k; memset(&k, 0, sizeof k);
  k.prog = p->serial; k.topo = topo[mode];
  k.ncolor = (uint8_t)P.n;
  for (int i = 0; i < P.n; i++) k.cfmt[i] = (uint32_t)P.cfmt[i];
  k.dsfmt = (uint32_t)P.dsfmt; k.has_stencil = (uint32_t)P.has_stencil;
  k.blend = (uint8_t)S.blend;
  if (S.blend) { k.src_rgb = (uint16_t)S.src_rgb; k.dst_rgb = (uint16_t)S.dst_rgb; k.src_a = (uint16_t)S.src_a; k.dst_a = (uint16_t)S.dst_a; k.eq_rgb = (uint16_t)S.eq_rgb; k.eq_a = (uint16_t)S.eq_a; }
  k.cmask = (uint8_t)((S.cmask[0] ? 1 : 0) | (S.cmask[1] ? 2 : 0) | (S.cmask[2] ? 4 : 0) | (S.cmask[3] ? 8 : 0));
  k.depth_test = (uint8_t)(S.depth_test && P.ds); k.depth_write = (uint8_t)(k.depth_test && S.dmask); k.depth_func = (uint8_t)(k.depth_test ? S.dfunc - 0x0200 : 7);
  k.cull = (uint8_t)(!S.cull ? 0 : S.cull_mode == 0x0404 ? 1 : S.cull_mode == 0x0405 ? 2 : 3);
  k.front = (uint8_t)(S.front == 0x0900);                  /* rows run the other way in Vulkan: OpenGL's clockwise is Vulkan's counter-clockwise */
  k.stencil = (uint8_t)(S.stencil && P.has_stencil);
  if (k.stencil) for (int i = 0; i < 2; i++) { k.st[i].func = (uint16_t)S.st[i].func; k.st[i].sfail = (uint16_t)S.st[i].sfail; k.st[i].zfail = (uint16_t)S.st[i].zfail; k.st[i].zpass = (uint16_t)S.st[i].zpass; }
  k.po = (uint8_t)S.po_fill; k.depth_clamp = (uint8_t)S.depth_clamp;
  Vao *v = cur_vao();
  if (g_late && DR.have) {                                 /* which vertices does this draw read? (tests only: the indices are looked through) */
    DR.vmin = (size_t)(DR.first > 0 ? DR.first : 0); DR.vmax = DR.vmin + (size_t)DR.count - 1;
    Buf *e = indexed ? g_buf_get(v->element) : 0;
    size_t isz = index_type == 0x1403 ? 2 : 4;
    if (indexed && e && e->d.map && (index_type == 0x1403 || index_type == 0x1405) && DR.index_off + (size_t)DR.count * isz <= e->d.size) {
      uint32_t lo = UINT32_MAX, hi = 0;
      const uint8_t *ip = e->d.map + DR.index_off;
      for (int i = 0; i < DR.count; i++) { uint32_t x; if (isz == 2) { uint16_t t; memcpy(&t, ip + (size_t)i * 2, 2); x = t; } else memcpy(&x, ip + (size_t)i * 4, 4); if (x < lo) lo = x; if (x > hi) hi = x; }
      int64_t a0 = (int64_t)lo + DR.base, a1 = (int64_t)hi + DR.base;
      DR.vmin = a0 > 0 ? (size_t)a0 : 0; DR.vmax = a1 > 0 ? (size_t)a1 : 0;
    } else if (indexed) DR.have = 0;
  }
  VkBuffer vbuf[16]; VkDeviceSize voff[16]; uint32_t vmask = 0, missing = 0;
  for (int i = 0; i < p->m[0].nin && i < 16; i++) {
    int loc = p->attr_loc[i];
    VAttr *a = &v->attr[loc];
    VBind *b = &v->bind[a->binding];
    Buf *buf = a->enabled ? g_buf_get(b->buffer) : 0;
    VkFormat f = buf ? attr_format(a) : VK_FORMAT_UNDEFINED;
    k.attr[loc].used = 1;
    if (!buf || !buf->d.buf || f == VK_FORMAT_UNDEFINED) {
      if (a->enabled && buf) once("vertex data of type %#x, %d numbers%s", a->type, a->size, a->normalized ? ", normalized" : "");
      missing |= 1u << loc;
      continue;
    }
    if (!vfmt_ok(f)) once("vertex data in Vulkan format %d (OpenGL type %#x, %d numbers%s): this device does not take that format as vertex data, what the shader reads is not defined", (int)f, a->type, a->size, a->normalized ? ", normalized" : "");
    k.attr[loc].binding = (uint8_t)a->binding; k.attr[loc].fmt = (uint32_t)f; k.attr[loc].rel = a->rel;
    k.bind[a->binding].rate = b->divisor ? 2 : 1; k.bind[a->binding].stride = (uint32_t)b->stride;
    if (b->divisor > 1) once("instance data stepping every %d instances: stepped every instance", b->divisor);
    vbuf[a->binding] = buf->d.buf; voff[a->binding] = (VkDeviceSize)b->offset; vmask |= 1u << a->binding;
    buf->busy = V.serial; buf->drawn = 1; buf->n_vtx++;
    if (g_late && DR.have) {
      size_t st = (size_t)b->stride, o = (size_t)b->offset;
      if (b->divisor) ck_use(buf, b->buffer, o, o + (size_t)DR.instances * (st ? st : 64));
      else ck_use(buf, b->buffer, o + DR.vmin * st, o + DR.vmax * st + (st ? st : 64));
    }
  }
  if (missing) {                                           /* inputs without an array read 0, 0, 0, 1 from a binding nothing else uses */
    int zb = 15; while (zb >= 0 && (vmask >> zb & 1)) zb--;
    if (zb < 0) return 0;
    for (int loc = 0; loc < 16; loc++) if (missing >> loc & 1) { k.attr[loc].binding = (uint8_t)zb; k.attr[loc].fmt = VK_FORMAT_R32G32B32A32_SFLOAT; k.attr[loc].rel = 0; }
    k.bind[zb].rate = 2; k.bind[zb].stride = 0;
    vbuf[zb] = g_zero.buf; voff[zb] = 0; vmask |= 1u << zb;
  }
  VkPipeline pipe = pipeline_get(p, &k);
  if (!pipe) return 0;
  if (pipe != g_bound_pipeline) { vk.CmdBindPipeline(V.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); g_bound_pipeline = pipe; }
  if (g_dyn_dirty) {
    VkViewport vp = {(float)S.vp[0], (float)S.vp[1], (float)S.vp[2], (float)S.vp[3], S.dnear < 0 ? 0 : S.dnear > 1 ? 1 : S.dnear, S.dfar < 0 ? 0 : S.dfar > 1 ? 1 : S.dfar};
    VkRect2D sc = scissor_rect();
    vk.CmdSetViewport(V.cmd, 0, 1, &vp); vk.CmdSetScissor(V.cmd, 0, 1, &sc);
    vk.CmdSetDepthBias(V.cmd, S.po_units, V.feats.depthBiasClamp ? S.po_clamp : 0, S.po_factor);
    vk.CmdSetStencilCompareMask(V.cmd, VK_STENCIL_FACE_FRONT_BIT, S.st[0].mask); vk.CmdSetStencilCompareMask(V.cmd, VK_STENCIL_FACE_BACK_BIT, S.st[1].mask);
    vk.CmdSetStencilWriteMask(V.cmd, VK_STENCIL_FACE_FRONT_BIT, S.st[0].wmask); vk.CmdSetStencilWriteMask(V.cmd, VK_STENCIL_FACE_BACK_BIT, S.st[1].wmask);
    vk.CmdSetStencilReference(V.cmd, VK_STENCIL_FACE_FRONT_BIT, S.st[0].ref); vk.CmdSetStencilReference(V.cmd, VK_STENCIL_FACE_BACK_BIT, S.st[1].ref);
    vk.CmdSetBlendConstants(V.cmd, S.blend_color);
    g_dyn_dirty = 0;
  }
  {
    uint32_t dyn[2], nd = 0;
    if (p->block_size[0]) dyn[nd++] = p->ubo_off[0];
    if (p->block_size[1]) dyn[nd++] = p->ubo_off[1];
    vk.CmdBindDescriptorSets(V.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, prog_layout(p, 0), 0, 1, &g_set_cache.set, nd, dyn);
    g_bind_sets = 0;
  }
  for (uint32_t i = 0; i < 16; i++) if (vmask >> i & 1) vk.CmdBindVertexBuffers(V.cmd, i, 1, &vbuf[i], &voff[i]);
  if (indexed) {
    Buf *e = g_buf_get(v->element);
    if (!e || !e->d.buf) return 0;
    if (index_type != 0x1403 && index_type != 0x1405) { once("index type %#x", index_type); return 0; }
    vk.CmdBindIndexBuffer(V.cmd, e->d.buf, 0, index_type == 0x1403 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    e->busy = V.serial; e->drawn = 1; e->n_idx++;
    if (g_late && DR.have) ck_use(e, v->element, DR.index_off, DR.index_off + (size_t)DR.count * (index_type == 0x1403 ? 2 : 4));
  }
  V.draws++;
  return 1;
}
static void gl_DrawArraysInstanced(uint32_t mode, int first, int count, int instances) {
  if (count <= 0 || instances <= 0) return;
  DR.indexed = 0; DR.first = first; DR.count = count; DR.instances = instances; DR.base = 0; DR.type = 0; DR.index_off = 0; DR.have = 1;
  if (draw_ready(mode, 0, 0)) vk.CmdDraw(V.cmd, (uint32_t)count, (uint32_t)instances, (uint32_t)first, 0);
  DR.have = 0;
}
static void gl_DrawArrays(uint32_t mode, int first, int count) { gl_DrawArraysInstanced(mode, first, count, 1); }
static void gl_DrawElementsInstancedBaseVertex(uint32_t mode, int count, uint32_t type, const void *indices, int instances, int base) {
  if (count <= 0 || instances <= 0) return;
  DR.indexed = 1; DR.first = 0; DR.count = count; DR.instances = instances; DR.base = base; DR.type = type; DR.index_off = (size_t)(uintptr_t)indices; DR.have = 1;
  if (draw_ready(mode, 1, type)) vk.CmdDrawIndexed(V.cmd, (uint32_t)count, (uint32_t)instances, (uint32_t)((uintptr_t)indices / (type == 0x1403 ? 2 : 4)), base, 0);
  DR.have = 0;
}
static void gl_DrawElementsBaseVertex(uint32_t mode, int count, uint32_t type, const void *indices, int base) { gl_DrawElementsInstancedBaseVertex(mode, count, type, indices, 1, base); }
static void gl_DrawElements(uint32_t mode, int count, uint32_t type, const void *indices) { gl_DrawElementsInstancedBaseVertex(mode, count, type, indices, 1, 0); }
static void gl_DrawElementsInstanced(uint32_t mode, int count, uint32_t type, const void *indices, int instances) { gl_DrawElementsInstancedBaseVertex(mode, count, type, indices, instances, 0); }
static void gl_DrawRangeElements(uint32_t mode, uint32_t a, uint32_t b, int count, uint32_t type, const void *indices) { (void)a; (void)b; gl_DrawElementsInstancedBaseVertex(mode, count, type, indices, 1, 0); }
static void gl_DrawRangeElementsBaseVertex(uint32_t mode, uint32_t a, uint32_t b, int count, uint32_t type, const void *indices, int base) { (void)a; (void)b; gl_DrawElementsInstancedBaseVertex(mode, count, type, indices, 1, base); }

/* ---- copies between framebuffers, reading back ---- */
static Img *read_img(int depth, int *level, int *face) {
  Fbo *f = fbo_of(S.read_fbo);
  Att win_c = {2, g_win_color, 0, 0}, win_d = {2, g_win_ds, 0, 0};
  const Att *a = f == &S.fbo0 ? (depth ? &win_d : &win_c) : depth ? &f->depth : (f->read >= 0x8CE0 && f->read < 0x8CE8 ? &f->color[f->read - 0x8CE0] : 0);
  if (!a) return 0;
  *level = a->level; *face = a->face;
  return att_img(a);
}
static int fmt_same_bits(VkFormat a, VkFormat b) {
  if (a == b) return 1;
  return (a == VK_FORMAT_R8G8B8A8_UNORM && b == VK_FORMAT_R8G8B8A8_SRGB) || (a == VK_FORMAT_R8G8B8A8_SRGB && b == VK_FORMAT_R8G8B8A8_UNORM);
}
static void gl_BlitFramebuffer(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1, uint32_t mask, uint32_t filter) {
  pass_end();
  target_resolve(); S.fbo_dirty = 1;
  pass_end();
  for (int depth = 0; depth < 2; depth++) {
    if (!(mask & (depth ? 0x500u : 0x4000u))) continue;
    int sl = 0, sf = 0;
    Img *src = read_img(depth, &sl, &sf);
    Fbo *df = fbo_of(S.draw_fbo);
    Att win_c = {2, g_win_color, 0, 0}, win_d = {2, g_win_ds, 0, 0};
    const Att *da = df == &S.fbo0 ? (depth ? &win_d : &win_c) : depth ? &df->depth : (df->draw[0] >= 0x8CE0 && df->draw[0] < 0x8CE8 ? &df->color[df->draw[0] - 0x8CE0] : 0);
    Img *dst = da ? att_img(da) : 0;
    pass_end();
    if (!src || !dst || src == dst) { if (src && src == dst) once("copy of a framebuffer onto itself"); continue; }
    if (!depth && df != &S.fbo0 && df->ndraw > 1) once("glBlitFramebuffer into %d colour buffers: only the first is written", df->ndraw);
    img_layout(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); img_layout(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageAspectFlags as = depth ? (src->aspect & dst->aspect) : VK_IMAGE_ASPECT_COLOR_BIT;
    if (depth && !(mask & 0x400)) as &= ~(VkImageAspectFlags)VK_IMAGE_ASPECT_STENCIL_BIT;
    if (depth && !(mask & 0x100)) as &= ~(VkImageAspectFlags)VK_IMAGE_ASPECT_DEPTH_BIT;
    if (!as) continue;
    int same_size = sx1 - sx0 == dx1 - dx0 && sy1 - sy0 == dy1 - dy0 && sx1 > sx0 && sy1 > sy0;
    int sw = src->w >> sl ? src->w >> sl : 1, sh = src->h >> sl ? src->h >> sl : 1, dw = dst->w >> da->level ? dst->w >> da->level : 1, dh = dst->h >> da->level ? dst->h >> da->level : 1;
    int inside = sx0 >= 0 && sy0 >= 0 && sx1 <= sw && sy1 <= sh && dx0 >= 0 && dy0 >= 0 && dx1 <= dw && dy1 <= dh;
    if (same_size && inside && (src->fmt == dst->fmt || (!S.fb_srgb && fmt_same_bits(src->fmt, dst->fmt)))) {   /* the values as they are */
      VkImageCopy c = {{as, (uint32_t)sl, (uint32_t)sf, 1}, {sx0, sy0, 0}, {as, (uint32_t)da->level, (uint32_t)da->face, 1}, {dx0, dy0, 0}, {(uint32_t)(sx1 - sx0), (uint32_t)(sy1 - sy0), 1}};
      vk.CmdCopyImage(V.cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    } else {
      if (depth && src->fmt != dst->fmt) { once("depth copy between different formats"); continue; }
      int raw = !depth && !S.fb_srgb && src->fmt != dst->fmt && fmt_same_bits(src->fmt, dst->fmt);   /* sRGB and plain with the conversion off: the numbers as they are */
      if (!inside) {                                       /* Vulkan wants both rectangles inside their images: cut to the images, keeping the scale */
        #define CUT(s0, s1, d0, d1, smax, dmax) do { double sc_ = (double)(d1 - d0) / (double)(s1 - s0); \
          if (s0 < 0) { d0 -= (int)lround(s0 * sc_); s0 = 0; } if (s1 < 0) { d1 -= (int)lround(s1 * sc_); s1 = 0; } \
          if (s0 > smax) { d0 -= (int)lround((s0 - smax) * sc_); s0 = smax; } if (s1 > smax) { d1 -= (int)lround((s1 - smax) * sc_); s1 = smax; } \
          if (d0 < 0) { s0 -= (int)lround(d0 / sc_); d0 = 0; } if (d1 < 0) { s1 -= (int)lround(d1 / sc_); d1 = 0; } \
          if (d0 > dmax) { s0 -= (int)lround((d0 - dmax) / sc_); d0 = dmax; } if (d1 > dmax) { s1 -= (int)lround((d1 - dmax) / sc_); d1 = dmax; } } while (0)
        if (sx1 != sx0 && dx1 != dx0) CUT(sx0, sx1, dx0, dx1, sw, dw);
        if (sy1 != sy0 && dy1 != dy0) CUT(sy0, sy1, dy0, dy1, sh, dh);
        #undef CUT
      }
      if (sx0 == sx1 || sy0 == sy1 || dx0 == dx1 || dy0 == dy1) continue;
      if (raw) {                                           /* Vulkan converts between the two formats when it scales: scaled into an image of the source's format, then copied as it is */
        Img tmp;
        if (!img_new(&tmp, src->fmt, dw, dh, 1, 0, 0)) continue;
        img_layout(&tmp, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit b = {{as, (uint32_t)sl, (uint32_t)sf, 1}, {{sx0, sy0, 0}, {sx1, sy1, 1}}, {as, 0, 0, 1}, {{dx0, dy0, 0}, {dx1, dy1, 1}}};
        vk.CmdBlitImage(V.cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tmp.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, filter == 0x2601 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
        img_layout(&tmp, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        int x0 = dx0 < dx1 ? dx0 : dx1, x1 = dx0 < dx1 ? dx1 : dx0, y0 = dy0 < dy1 ? dy0 : dy1, y1 = dy0 < dy1 ? dy1 : dy0;
        VkImageCopy c = {{as, 0, 0, 1}, {x0, y0, 0}, {as, (uint32_t)da->level, (uint32_t)da->face, 1}, {x0, y0, 0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0), 1}};
        vk.CmdCopyImage(V.cmd, tmp.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        img_free(&tmp);
        V.blits++;
        continue;
      }
      VkImageBlit b = {{as, (uint32_t)sl, (uint32_t)sf, 1}, {{sx0, sy0, 0}, {sx1, sy1, 1}}, {as, (uint32_t)da->level, (uint32_t)da->face, 1}, {{dx0, dy0, 0}, {dx1, dy1, 1}}};
      vk.CmdBlitImage(V.cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, (filter == 0x2601 && !depth) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    V.blits++;
  }
}
static void gl_ReadPixels(int x, int y, int w, int h, uint32_t format, uint32_t type, void *pixels) {
  int level = 0, face = 0;
  pass_end(); target_resolve(); S.fbo_dirty = 1; pass_end();
  Img *src = read_img(0, &level, &face);
  if (!src || w <= 0 || h <= 0) return;
  if ((src->fmt != VK_FORMAT_R8G8B8A8_UNORM && src->fmt != VK_FORMAT_R8G8B8A8_SRGB) || (format != 0x1908 && format != 0x80E1) || (type != 0x1401 && type != 0x8367)) { once("glReadPixels format %#x type %#x from an image of format %d", format, type, (int)src->fmt); return; }
  int iw = src->w >> level ? src->w >> level : 1, ih = src->h >> level ? src->h >> level : 1;
  if (x < 0 || y < 0 || x + w > iw || y + h > ih) { once("glReadPixels outside the image"); return; }
  VkBuffer sb; VkDeviceSize so;
  uint8_t *p = stage_get((size_t)w * (size_t)h * 4, &sb, &so);
  if (!p) return;
  img_layout(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)level, (uint32_t)face, 1}, {x, y, 0}, {(uint32_t)w, (uint32_t)h, 1}};
  vk.CmdCopyImageToBuffer(V.cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &c);
  flush(1);
  uint8_t *out = pixels;
  if (S.pack_buffer) { Buf *b = g_buf_get(S.pack_buffer); if (!b || !b->d.map || (uintptr_t)pixels + (size_t)w * (size_t)h * 4 > b->d.size) return; out = b->d.map + (uintptr_t)pixels; }
  int row = (S.pack_row ? S.pack_row : w) * 4;
  for (int r = 0; r < h; r++) {
    uint8_t *d = out + (size_t)r * (size_t)row; const uint8_t *s = p + (size_t)r * (size_t)w * 4;
    if (format == 0x1908) memcpy(d, s, (size_t)w * 4);
    else for (int i = 0; i < w; i++) { d[i * 4] = s[i * 4 + 2]; d[i * 4 + 1] = s[i * 4 + 1]; d[i * 4 + 2] = s[i * 4]; d[i * 4 + 3] = s[i * 4 + 3]; }
  }
}
static void gl_Flush(void) { flush(0); }
static void gl_Finish(void) { flush(1); }
static void *gl_FenceSync(uint32_t cond, uint32_t flags) { (void)cond; (void)flags; BS.fences++; Sync *s = malloc(sizeof *s); if (s) s->serial = flush(0); return s; }
static void gl_DeleteSync(void *s) { free(s); }
static uint8_t gl_IsSync(void *s) { return s != 0; }
static uint32_t gl_ClientWaitSync(void *sp, uint32_t flags, uint64_t timeout) {
  Sync *s = sp; (void)flags;
  if (!s) return 0x911D;
  BS.sync_asked++;
  if (V.done >= s->serial) return 0x911A;
  flights_poll(0);
  if (V.done >= s->serial) return 0x911A;
  BS.sync_notyet++;
  return serial_wait(s->serial, timeout) ? 0x911C : 0x911B;
}
static void gl_GetSynciv(void *sp, uint32_t pname, int size, int *len, int *out) {
  Sync *s = sp;
  if (!s || size < 1 || !out) return;
  if (pname == 0x9114) {                                   /* SYNC_STATUS: SIGNALED / UNSIGNALED */
    BS.sync_asked++;
    if (V.done < s->serial) flights_poll(0);
    if (V.done < s->serial) BS.sync_notyet++;
    out[0] = V.done >= s->serial ? 0x9119 : 0x9118;
  } else out[0] = pname == 0x9112 ? 0x9116 : pname == 0x9113 ? 0x9117 : 0;   /* OBJECT_TYPE: SYNC_FENCE; SYNC_CONDITION: SYNC_GPU_COMMANDS_COMPLETE; SYNC_FLAGS: 0 */
  if (len) *len = 1;
}
static void gl_WaitSync(void *sp, uint32_t flags, uint64_t timeout) { gl_ClientWaitSync(sp, flags, timeout); }

/* ---- what the program asks about the renderer ---- */
static const char *g_ext[] = {
  "GL_ARB_buffer_storage", "GL_ARB_vertex_attrib_binding", "GL_ARB_multi_bind", "GL_ARB_sampler_objects", "GL_ARB_sync", "GL_ARB_copy_buffer",
  "GL_ARB_invalidate_subdata", "GL_ARB_polygon_offset_clamp", "GL_EXT_polygon_offset_clamp", "GL_ARB_framebuffer_object", "GL_ARB_framebuffer_sRGB", "GL_EXT_framebuffer_sRGB",
  "GL_EXT_texture_sRGB", "GL_ARB_draw_elements_base_vertex", "GL_ARB_draw_instanced", "GL_ARB_map_buffer_range", "GL_ARB_vertex_array_object", "GL_ARB_texture_float",
  "GL_ARB_half_float_pixel", "GL_ARB_half_float_vertex", "GL_ARB_texture_rg", "GL_ARB_depth_buffer_float", "GL_EXT_packed_depth_stencil", "GL_ARB_texture_non_power_of_two",
  "GL_ARB_draw_buffers", "GL_ARB_seamless_cube_map", "GL_EXT_texture_filter_anisotropic", "GL_ARB_texture_filter_anisotropic", "GL_ARB_depth_clamp", "GL_EXT_texture_compression_s3tc",
  "GL_EXT_texture_compression_dxt1", "GL_ARB_texture_compression_rgtc", "GL_EXT_texture_compression_rgtc", "GL_ARB_texture_compression_bptc", "GL_ARB_shader_objects", "GL_ARB_vertex_shader",
  "GL_ARB_fragment_shader", "GL_ARB_vertex_buffer_object", "GL_ARB_pixel_buffer_object", "GL_ARB_explicit_attrib_location", "GL_EXT_blend_equation_separate", "GL_ARB_vertex_array_bgra",
  "GL_EXT_vertex_array_bgra", "GL_ARB_ES2_compatibility", "GL_ARB_texture_storage", "GL_ARB_get_program_binary", "GL_ARB_debug_output", "GL_KHR_debug"};
enum { NEXT = sizeof g_ext / sizeof g_ext[0] };
static char g_renderer[320];
static const uint8_t *gl_GetString(uint32_t name) {
  static char *all;
  switch (name) {
    case 0x1F00: return (const uint8_t *)"recomp";
    case 0x1F01: return (const uint8_t *)g_renderer;
    case 0x1F02: return (const uint8_t *)"3.3.0 recomp renderer on Vulkan";   /* the version the game asks for; what it uses beyond it, it finds by extension name */
    case 0x8B8C: return (const uint8_t *)"3.30 recomp";
    case 0x1F03:
      if (!all) { all = calloc(1, NEXT * 48); for (unsigned i = 0; all && i < NEXT; i++) { strcat(all, g_ext[i]); strcat(all, " "); } }
      return (const uint8_t *)all;
  }
  return 0;
}
static const uint8_t *gl_GetStringi(uint32_t name, uint32_t i) { return name == 0x1F03 && i < NEXT ? (const uint8_t *)g_ext[i] : 0; }
/* how many values were written; 0 when the question is not known */
static int get_values(uint32_t pname, double *v) {
  int max2d = (int)V.props.limits.maxImageDimension2D; if (max2d > 16384) max2d = 16384;
  switch (pname) {
    case 0x821B: v[0] = 3; return 1; case 0x821C: v[0] = 3; return 1; case 0x821D: v[0] = NEXT; return 1;
    case 0x821E: v[0] = 0; return 1; case 0x9126: v[0] = 1; return 1;
    case 0x0D33: case 0x84E8: v[0] = max2d; return 1; case 0x851C: v[0] = max2d; return 1; case 0x8073: v[0] = 2048; return 1; case 0x88FF: v[0] = 2048; return 1;
    case 0x0D3A: v[0] = v[1] = max2d; return 2;
    case 0x8B4D: v[0] = UNITS; return 1; case 0x8872: v[0] = UNITS; return 1; case 0x8B4C: v[0] = 16; return 1; case 0x84E2: v[0] = 16; return 1;
    case 0x8869: v[0] = 16; return 1; case 0x82DA: v[0] = 16; return 1; case 0x82D9: v[0] = 2047; return 1; case 0x82E5: v[0] = 2048; return 1;
    case 0x8824: case 0x8CDF: v[0] = 8; return 1; case 0x8D57: case 0x9110: case 0x910E: case 0x910F: v[0] = 1; return 1;
    case 0x80A8: v[0] = 0; return 1; case 0x80A9: v[0] = 1; return 1;       /* SAMPLE_BUFFERS, SAMPLES */
    case 0x84FF: v[0] = V.feats.samplerAnisotropy ? V.props.limits.maxSamplerAnisotropy : 1; return 1;
    case 0x8B4A: case 0x8B49: v[0] = 16384; return 1; case 0x8DFB: case 0x8DFD: v[0] = 4096; return 1;
    case 0x8B4B: v[0] = 124; return 1; case 0x9122: case 0x9125: v[0] = 128; return 1; case 0x8DFC: v[0] = 31; return 1;
    case 0x8A2F: v[0] = 84; return 1; case 0x8A30: v[0] = 65536; return 1; case 0x8A2B: case 0x8A2D: v[0] = 14; return 1; case 0x8A2E: v[0] = 28; return 1; case 0x8A34: v[0] = 16; return 1;
    case 0x80E8: case 0x80E9: v[0] = 1 << 20; return 1; case 0x84FD: v[0] = 16; return 1; case 0x8C2B: v[0] = 65536; return 1;
    case 0x86A2: v[0] = 0; return 1; case 0x87FE: v[0] = 0; return 1; case 0x8DF9: v[0] = 0; return 1; case 0x82E9: v[0] = 0; return 1;
    case 0x0BA2: for (int i = 0; i < 4; i++) v[i] = S.vp[i]; return 4;
    case 0x0C10: for (int i = 0; i < 4; i++) v[i] = S.sc[i]; return 4;
    case 0x8CA6: v[0] = S.draw_fbo; return 1; case 0x8CAA: v[0] = S.read_fbo; return 1; case 0x8CA7: v[0] = S.rb; return 1;
    case 0x8B8D: v[0] = S.program; return 1; case 0x85B5: v[0] = S.vao; return 1; case 0x84E0: v[0] = 0x84C0 + S.unit; return 1;
    case 0x8069: v[0] = S.tex2d[S.unit]; return 1; case 0x8514: v[0] = S.texcube[S.unit]; return 1;
    case 0x8894: v[0] = S.array_buffer; return 1; case 0x8895: v[0] = cur_vao()->element; return 1;
    case 0x0D50: case 0x0D52: case 0x0D53: case 0x0D54: case 0x0D55: case 0x0D57: v[0] = 8; return 1;   /* subpixel bits; red, green, blue, alpha, stencil bits */
    case 0x0D56: v[0] = 24; return 1;
    case 0x0C02: case 0x0C01: v[0] = 0x0405; return 1; case 0x0C32: v[0] = 1; return 1; case 0x0C33: v[0] = 0; return 1;
    case 0x846E: case 0x846D: case 0x0B12: case 0x0B22: v[0] = 1; v[1] = 1; return 2;
    case 0x8E4F: v[0] = 0x8E4D; return 1; case 0x8E50: v[0] = 0; return 1;
    case 0x9143: case 0x9144: case 0x826C: v[0] = 0; return 1; case 0x8DB9: v[0] = S.fb_srgb; return 1;
    case 0x9047: case 0x9048: case 0x9049: case 0x904A: case 0x904B: v[0] = (double)(2u << 20); return 1;   /* video memory, in kilobytes (NVX): 2 GiB */
    case 0x87FB: case 0x87FC: case 0x87FD: v[0] = v[1] = v[2] = v[3] = (double)(2u << 20); return 4;         /* the same, ATI */
    case 0x0CF5: v[0] = S.unpack_align; return 1; case 0x0D05: v[0] = S.pack_align; return 1;
    case 0x0B72: v[0] = S.dmask; return 1; case 0x0B74: v[0] = S.dfunc; return 1; case 0x0B45: v[0] = S.cull_mode; return 1; case 0x0B46: v[0] = S.front; return 1;
  }
  return 0;
}
static void gl_GetIntegerv(uint32_t pname, int *out) { double v[4]; int n = get_values(pname, v); if (!n) { once("glGetIntegerv %#x", pname); *out = 0; S.err = 0x0500; } for (int i = 0; i < n; i++) out[i] = (int)v[i]; }
static void gl_GetInteger64v(uint32_t pname, int64_t *out) { double v[4]; int n = get_values(pname, v); if (!n) { once("glGetInteger64v %#x", pname); *out = 0; S.err = 0x0500; } for (int i = 0; i < n; i++) out[i] = (int64_t)v[i]; }
static void gl_GetFloatv(uint32_t pname, float *out) { double v[4]; int n = get_values(pname, v); if (!n) { once("glGetFloatv %#x", pname); *out = 0; S.err = 0x0500; } for (int i = 0; i < n; i++) out[i] = (float)v[i]; }
static void gl_GetBooleanv(uint32_t pname, uint8_t *out) { double v[4]; int n = get_values(pname, v); if (!n) { once("glGetBooleanv %#x", pname); *out = 0; } for (int i = 0; i < n; i++) out[i] = v[i] != 0; }
static void gl_GetIntegeri_v(uint32_t pname, uint32_t i, int *out) { (void)i; gl_GetIntegerv(pname, out); }
static void gl_GetInternalformativ(uint32_t target, uint32_t ifmt, uint32_t pname, int n, int *out) { (void)target; (void)ifmt; if (n > 0) out[0] = pname == 0x9380 ? 1 : pname == 0x80A9 ? 1 : 0; }
static void gl_GetFramebufferAttachmentParameteriv(uint32_t target, uint32_t att, uint32_t pname, int *out) {
  (void)target; (void)att;
  *out = pname == 0x8210 ? 0x8C40 /* sRGB? no: LINEAR below */ : 0;
  if (pname == 0x8210) *out = 0x2601; else if (pname == 0x8212 || pname == 0x8213 || pname == 0x8214 || pname == 0x8215 || pname == 0x8217) *out = 8; else if (pname == 0x8216) *out = 24; else if (pname == 0x8CD0) *out = 0x8218;
}
static void gl_GetBufferParameteriv(uint32_t target, uint32_t pname, int *out) { Buf *b = buf_at(target); *out = 0; if (b && pname == 0x8764) *out = (int)b->d.size; else if (b && pname == 0x88BC) *out = b->mapped; }
static void gl_GetTexLevelParameteriv(uint32_t target, int level, uint32_t pname, int *out) {
  Tex *t = tex_at(target); *out = 0;
  if (!t || level < 0 || level >= 16) return;
  LevelDef *d = &t->def[face_of(target)][level];
  if (pname == 0x1000) *out = d->w; else if (pname == 0x1001) *out = d->h; else if (pname == 0x1003) *out = (int)d->ifmt;
}
static uint8_t gl_IsTexture(uint32_t n) { return g_tex_get(n) != 0; }
static uint8_t gl_IsBuffer(uint32_t n) { return g_buf_get(n) != 0; }
static uint8_t gl_IsProgram(uint32_t n) { return g_prog_get(n) != 0; }
static uint8_t gl_IsShader(uint32_t n) { return g_shader_get(n) != 0; }
static void gl_nothing(void) {}
static void gl_GetActiveUniform(uint32_t id, uint32_t i, int cap, int *len, int *size, uint32_t *type, char *name) {
  Prog *p = g_prog_get(id);
  if (!p || (int)i >= p->nloc) { if (len) *len = 0; return; }
  ULoc *l = &p->loc[i];
  int n = snprintf(name, (size_t)cap, "%s", l->name);
  if (len) *len = n < cap ? n : cap - 1;
  *size = l->count;
  const SpvUni *u = l->vs >= 0 ? &p->m[0].uni[l->vs] : l->fs >= 0 ? &p->m[1].uni[l->fs] : 0;
  *type = l->is_sampler ? 0x8B5E : !u ? 0x1406 : u->comps == 16 ? 0x8B5C : u->comps == 9 ? 0x8B5B : u->is_int ? (u->comps == 1 ? 0x1404u : 0x8B52u + (uint32_t)u->comps) : u->comps == 1 ? 0x1406u : 0x8B4Eu + (uint32_t)u->comps;
}
static void gl_GetActiveAttrib(uint32_t id, uint32_t i, int cap, int *len, int *size, uint32_t *type, char *name) {
  Prog *p = g_prog_get(id);
  if (!p || (int)i >= p->m[0].nin) { if (len) *len = 0; return; }
  int n = snprintf(name, (size_t)cap, "%s", p->m[0].in[i].name);
  if (len) *len = n < cap ? n : cap - 1;
  *size = 1; *type = p->m[0].in[i].comps == 1 ? 0x1406u : 0x8B4Eu + (uint32_t)p->m[0].in[i].comps;
}

/* ---- functions asked for by name that this renderer does not have: they exist, say so once when called, and do nothing ---- */
enum { NSTUB = 192 };
static char g_stub_name[NSTUB][56]; static int g_nstub; static unsigned long g_stub_calls[NSTUB];
static uintptr_t stub_called(int i) { if (!g_stub_calls[i]++) fprintf(stderr, "[vkr] NOT DONE: %s was called; the renderer has no such function\n", g_stub_name[i]); g_unsupported++; return 0; }
#define S1(n) static uintptr_t stub_##n(void) { return stub_called(n); }
#define S8(n) S1(n##0) S1(n##1) S1(n##2) S1(n##3) S1(n##4) S1(n##5) S1(n##6) S1(n##7)
#define S64(n) S8(n##0) S8(n##1) S8(n##2) S8(n##3) S8(n##4) S8(n##5) S8(n##6) S8(n##7)
S64(0) S64(1) S64(2)
#define P1(n) (void *)stub_##n,
#define P8(n) P1(n##0) P1(n##1) P1(n##2) P1(n##3) P1(n##4) P1(n##5) P1(n##6) P1(n##7)
#define P64(n) P8(n##0) P8(n##1) P8(n##2) P8(n##3) P8(n##4) P8(n##5) P8(n##6) P8(n##7)
static void *const g_stub_fn[NSTUB] = {P64(0) P64(1) P64(2)};

#define VKR_GL(X) \
  X(GenBuffers) X(DeleteBuffers) X(BindBuffer) X(BufferStorage) X(BufferData) X(BufferSubData) X(MapBufferRange) X(MapBuffer) X(UnmapBuffer) X(FlushMappedBufferRange) X(InvalidateBufferData) X(InvalidateBufferSubData) X(CopyBufferSubData) \
  X(GenTextures) X(DeleteTextures) X(ActiveTexture) X(BindTexture) X(TexImage2D) X(CompressedTexImage2D) X(TexSubImage2D) X(CompressedTexSubImage2D) X(GenerateMipmap) X(TexParameteri) X(TexParameterf) \
  X(GenSamplers) X(DeleteSamplers) X(BindSampler) X(SamplerParameteri) X(SamplerParameterf) X(SamplerParameterfv) \
  X(CreateShader) X(DeleteShader) X(ShaderSource) X(CompileShader) X(GetShaderiv) X(GetShaderInfoLog) X(CreateProgram) X(DeleteProgram) X(AttachShader) X(DetachShader) X(BindFragDataLocation) X(BindAttribLocation) \
  X(LinkProgram) X(GetProgramiv) X(GetProgramInfoLog) X(GetAttribLocation) X(GetUniformLocation) X(UseProgram) X(GetActiveUniform) X(GetActiveAttrib) \
  X(Uniform1fv) X(Uniform2fv) X(Uniform3fv) X(Uniform4fv) X(Uniform1iv) X(Uniform2iv) X(Uniform3iv) X(Uniform4iv) X(Uniform1i) X(Uniform1f) X(Uniform2f) X(Uniform3f) X(Uniform4f) X(UniformMatrix4fv) X(UniformMatrix3fv) \
  X(GenRenderbuffers) X(DeleteRenderbuffers) X(BindRenderbuffer) X(RenderbufferStorage) X(RenderbufferStorageMultisample) X(GenFramebuffers) X(DeleteFramebuffers) X(BindFramebuffer) \
  X(FramebufferTexture2D) X(FramebufferRenderbuffer) X(CheckFramebufferStatus) X(DrawBuffers) X(DrawBuffer) X(ReadBuffer) \
  X(Enable) X(Disable) X(IsEnabled) X(BlendFunc) X(BlendFuncSeparate) X(BlendEquation) X(BlendEquationSeparate) X(BlendColor) X(ColorMask) X(DepthMask) X(DepthFunc) X(DepthRange) X(DepthRangef) \
  X(CullFace) X(FrontFace) X(PolygonOffsetClamp) X(PolygonOffset) X(Viewport) X(Scissor) X(ClearColor) X(ClearDepth) X(ClearDepthf) X(ClearStencil) \
  X(StencilFuncSeparate) X(StencilFunc) X(StencilOpSeparate) X(StencilOp) X(StencilMaskSeparate) X(StencilMask) X(PixelStorei) X(PolygonMode) X(Hint) X(LineWidth) X(PointSize) X(GetError) \
  X(GenVertexArrays) X(DeleteVertexArrays) X(BindVertexArray) X(EnableVertexAttribArray) X(DisableVertexAttribArray) X(VertexAttribFormat) X(VertexAttribIFormat) X(VertexAttribBinding) \
  X(VertexBindingDivisor) X(BindVertexBuffer) X(BindVertexBuffers) X(VertexAttribPointer) X(VertexAttribDivisor) \
  X(Clear) X(DrawArrays) X(DrawArraysInstanced) X(DrawElements) X(DrawElementsInstanced) X(DrawElementsBaseVertex) X(DrawElementsInstancedBaseVertex) X(DrawRangeElements) X(DrawRangeElementsBaseVertex) \
  X(BlitFramebuffer) X(ReadPixels) X(Flush) X(Finish) X(FenceSync) X(DeleteSync) X(IsSync) X(ClientWaitSync) X(WaitSync) X(GetSynciv) \
  X(GetString) X(GetStringi) X(GetIntegerv) X(GetInteger64v) X(GetFloatv) X(GetBooleanv) X(GetIntegeri_v) X(GetInternalformativ) X(GetFramebufferAttachmentParameteriv) X(GetBufferParameteriv) \
  X(GetTexLevelParameteriv) X(IsTexture) X(IsBuffer) X(IsProgram) X(IsShader)
void *vkr_sym(const char *name) {
  static const struct { const char *name; void *fn; } t[] = {
#define X(n) {"gl" #n, (void *)gl_##n},
    VKR_GL(X)
#undef X
    {"glPolygonOffsetClampEXT", (void *)gl_PolygonOffsetClamp}, {"glDebugMessageCallback", (void *)gl_nothing}, {"glDebugMessageControl", (void *)gl_nothing}, {"glDebugMessageCallbackARB", (void *)gl_nothing},
    {"glDebugMessageControlARB", (void *)gl_nothing}, {"glObjectLabel", (void *)gl_nothing}, {"glPushDebugGroup", (void *)gl_nothing}, {"glPopDebugGroup", (void *)gl_nothing}, {"glClampColor", (void *)gl_nothing},
    {"glProvokingVertex", (void *)gl_nothing}, {"glSampleCoverage", (void *)gl_nothing}, {"glMinSampleShading", (void *)gl_nothing}, {"glValidateProgram", (void *)gl_nothing},
  };
  if (!V.ok || !name) return 0;
  for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (!strcmp(t[i].name, name)) return t[i].fn;
  if (strncmp(name, "gl", 2)) return 0;
  for (int i = 0; i < g_nstub; i++) if (!strcmp(g_stub_name[i], name)) return g_stub_fn[i];
  if (g_nstub == NSTUB) return 0;
  snprintf(g_stub_name[g_nstub], sizeof g_stub_name[0], "%s", name);
  return g_stub_fn[g_nstub++];
}

/* ---- start ---- */
static int g_frame_counted;                 /* this frame was counted already (by vkr_present) */
/* The finished picture of the window, rows from the top down. 1 when written. */
int vkr_present(uint8_t *out) {
  Rb *r = g_rb_get(g_win_color);
  if (!V.ok || !r || !r->im.img) return 0;
  pass_end();
  VkBuffer sb; VkDeviceSize so;
  size_t row = (size_t)V.w * 4;
  uint8_t *p = stage_get(row * (size_t)V.h, &sb, &so);
  if (!p) return 0;
  img_layout(&r->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {(uint32_t)V.w, (uint32_t)V.h, 1}};
  vk.CmdCopyImageToBuffer(V.cmd, r->im.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &c);
  flush(1);
  for (int y = 0; y < V.h; y++) memcpy(out + (size_t)y * row, p + (size_t)(V.h - 1 - y) * row, row);
  V.frames++; g_frame_counted = 1;
  return 1;
}

/* ---- the screen ----
 * The finished picture goes from the window's image to the screen without leaving the graphics processor: the screen hands out
 * pictures of its own (a swapchain), the game's picture is drawn into one of them as a textured triangle that covers it, the app's
 * controls go over it the same way, and the picture goes back to the screen. Nothing is read back to the main processor. */
#define SCREEN_TURNS 8
static struct {
  void *native; int w, h;
  VkSurfaceKHR surf; VkSwapchainKHR sc; VkFormat fmt; int srgb, bgr, can_read; VkExtent2D ext;
  uint32_t n; VkImage img[16]; VkImageView view[16];
  VkSemaphore acq[SCREEN_TURNS], done[SCREEN_TURNS]; uint64_t serial[SCREEN_TURNS]; uint32_t turn;
  VkShaderModule vs, fs; VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkDescriptorPool dpool; VkSampler samp;
  VkPipeline pipe[2]; VkFormat pipe_fmt;
  VkDescriptorSet set_game, set_over; int sets_srgb;
  Img over; int over_ok;
  unsigned long shown, remade;
  int said;
} W;
static const char *vk_err(VkResult r) {
  switch (r) {
    case VK_ERROR_OUT_OF_DATE_KHR: return "the screen changed (out of date)";
    case VK_ERROR_SURFACE_LOST_KHR: return "the window is gone (surface lost)";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "the window is already in use by another way of drawing";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "the device is out of memory";
    case VK_ERROR_DEVICE_LOST: return "the device stopped (device lost)";
    case VK_TIMEOUT: return "no picture came free in time";
    case VK_NOT_READY: return "no picture is free";
    default: return "error";
  }
}
/* gives up the screen's pictures (and the window, with surface = 1). Everything handed to the device is waited for first. */
static void screen_drop(int surface) {
  if (W.sc || (surface && W.surf)) vk.DeviceWaitIdle(V.dev);
  if (W.sc) {
    for (uint32_t i = 0; i < W.n; i++) if (W.view[i]) { vk.DestroyImageView(V.dev, W.view[i], 0); W.view[i] = VK_NULL_HANDLE; }
    for (int i = 0; i < SCREEN_TURNS; i++) { vk.DestroySemaphore(V.dev, W.acq[i], 0); vk.DestroySemaphore(V.dev, W.done[i], 0); W.acq[i] = W.done[i] = VK_NULL_HANDLE; W.serial[i] = 0; }
    vk.DestroySwapchainKHR(V.dev, W.sc, 0);
    W.sc = VK_NULL_HANDLE; W.n = 0;
  }
  if (surface && W.surf) { vk.DestroySurfaceKHR(V.inst, W.surf, 0); W.surf = VK_NULL_HANDLE; W.native = 0; }
}
/* the two small pipelines that put a picture on the screen: [0] as it is, [1] laid over what is there (colours already multiplied by alpha) */
static int screen_pipes(void) {
  if (!W.dsl) {
    VkShaderModuleCreateInfo m0 = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof g_show_vert, g_show_vert}, m1 = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof g_show_frag, g_show_frag};
    if (vk.CreateShaderModule(V.dev, &m0, 0, &W.vs) != VK_SUCCESS || vk.CreateShaderModule(V.dev, &m1, 0, &W.fs) != VK_SUCCESS) return 0;
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0};
    VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &b};
    if (vk.CreateDescriptorSetLayout(V.dev, &li, 0, &W.dsl) != VK_SUCCESS) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4};
    VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &W.dsl, 1, &pr};
    if (vk.CreatePipelineLayout(V.dev, &pi, 0, &W.pl) != VK_SUCCESS) return 0;
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    VkDescriptorPoolCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 4, 1, &ps};
    if (vk.CreateDescriptorPool(V.dev, &di, 0, &W.dpool) != VK_SUCCESS) return 0;
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, 0, 0, VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0, VK_FALSE, 1, VK_FALSE, VK_COMPARE_OP_ALWAYS, 0, 0,
                              VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE};
    if (vk.CreateSampler(V.dev, &si, 0, &W.samp) != VK_SUCCESS) return 0;
  }
  if (W.pipe[0] && W.pipe_fmt == W.fmt) return 1;
  for (int i = 0; i < 2; i++) if (W.pipe[i]) { vk.DestroyPipeline(V.dev, W.pipe[i], 0); W.pipe[i] = VK_NULL_HANDLE; }   /* (nothing is on its way: screen_drop waited) */
  for (int i = 0; i < 2; i++) {
    VkPipelineShaderStageCreateInfo st[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, W.vs, "main", 0},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, W.fs, "main", 0}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, 0, 0, 0, 0};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, 0, 0, VK_FALSE, VK_FALSE, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT, VK_FALSE, 0, 0, VK_FALSE, VK_FALSE};
    /* the screen's picture keeps the alpha it was cleared to (1): only the colours are written */
    VkPipelineColorBlendAttachmentState ba = {i ? VK_TRUE : VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD,
                                              VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, VK_FALSE, VK_LOGIC_OP_COPY, 1, &ba, {0, 0, 0, 0}};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 2, dyn};
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, 0, 0, 1, &W.fmt, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, st, &vi, &ia, 0, &vp, &rs, &ms, 0, &cb, &dy, W.pl, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, 0};
    VkResult r = vk.CreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &ci, 0, &W.pipe[i]);
    if (r != VK_SUCCESS) { vlog("the screen: Vulkan refused the pipeline that shows a picture (error %d)", (int)r); W.pipe[i] = VK_NULL_HANDLE; return 0; }
  }
  W.pipe_fmt = W.fmt;
  return 1;
}
/* the pictures of the screen, for the window held in W.surf */
static int screen_make(void) {
  VkSurfaceCapabilitiesKHR caps;
  VkResult r = vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(V.pd, W.surf, &caps);
  if (r != VK_SUCCESS) { vlog("the screen: the window's abilities could not be read (%s, %d)", vk_err(r), (int)r); return 0; }
  static VkSurfaceFormatKHR sf[128]; uint32_t nsf = 128;
  r = vk.GetPhysicalDeviceSurfaceFormatsKHR(V.pd, W.surf, &nsf, sf);
  if (r < 0 || !nsf) { vlog("the screen: the window offers no picture format (%d)", (int)r); return 0; }
  /* The window's image holds the finished picture as the screen wants it (sRGB numbers): it goes over number by number. A screen
     that only offers formats with the sRGB conversion gets the picture read through a view that undoes it, which comes to the same. */
  static const VkFormat pref[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB};
  int pick = -1; VkColorSpaceKHR cs = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  for (int k = 0; k < 4 && pick < 0; k++)
    for (uint32_t i = 0; i < nsf && pick < 0; i++) if (sf[i].format == pref[k] && sf[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) pick = k;
  if (pick < 0) { vlog("the screen: none of the window's %u picture formats is RGBA with 8 bits (the first is %d)", nsf, (int)sf[0].format); return 0; }
  W.fmt = pref[pick]; W.srgb = pick >= 2; W.bgr = pick & 1;
  uint32_t want = caps.minImageCount + 1 < 3 ? 3 : caps.minImageCount + 1;
  if (caps.maxImageCount && want > caps.maxImageCount) want = caps.maxImageCount;
  /* the size asked for, as far as the window allows it (Android stretches pictures of any size over the window; windows of other
     systems allow their own size only) */
  VkExtent2D ext = {(uint32_t)W.w, (uint32_t)W.h};
  if (ext.width < caps.minImageExtent.width) ext.width = caps.minImageExtent.width;
  if (ext.height < caps.minImageExtent.height) ext.height = caps.minImageExtent.height;
  if (caps.maxImageExtent.width && ext.width > caps.maxImageExtent.width) ext.width = caps.maxImageExtent.width;
  if (caps.maxImageExtent.height && ext.height > caps.maxImageExtent.height) ext.height = caps.maxImageExtent.height;
  VkSurfaceTransformFlagBitsKHR tr = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
  VkCompositeAlphaFlagBitsKHR ca = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR :
                                   (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR : VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
  W.can_read = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
  VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, 0, 0, W.surf, want, W.fmt, cs, ext, 1,
                                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (W.can_read ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0), VK_SHARING_MODE_EXCLUSIVE, 0, 0, tr, ca, VK_PRESENT_MODE_FIFO_KHR, VK_TRUE, VK_NULL_HANDLE};
  r = vk.CreateSwapchainKHR(V.dev, &ci, 0, &W.sc);
  if (r != VK_SUCCESS) { vlog("the screen: no pictures for the window (%s, %d)", vk_err(r), (int)r); W.sc = VK_NULL_HANDLE; return 0; }
  W.n = 16;
  r = vk.GetSwapchainImagesKHR(V.dev, W.sc, &W.n, W.img);
  if (r < 0 || !W.n) { vlog("the screen: the window's pictures could not be listed (%d)", (int)r); W.n = 0; vk.DestroySwapchainKHR(V.dev, W.sc, 0); W.sc = VK_NULL_HANDLE; return 0; }
  int ok = 1;
  for (uint32_t i = 0; i < W.n; i++) {
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, W.img[i], VK_IMAGE_VIEW_TYPE_2D, W.fmt,
                                {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vk.CreateImageView(V.dev, &vi, 0, &W.view[i]) != VK_SUCCESS) { W.view[i] = VK_NULL_HANDLE; ok = 0; }
  }
  VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, 0, 0};
  for (int i = 0; i < SCREEN_TURNS; i++) {
    if (vk.CreateSemaphore(V.dev, &si, 0, &W.acq[i]) != VK_SUCCESS) ok = 0;
    if (vk.CreateSemaphore(V.dev, &si, 0, &W.done[i]) != VK_SUCCESS) ok = 0;
    W.serial[i] = 0;
  }
  W.ext = ext;
  if (ok) ok = screen_pipes();
  /* the game's finished picture and the controls, as the two things the small pipelines read */
  Rb *wr = g_rb_get(g_win_color);
  if (ok && wr && (!W.set_game || W.sets_srgb != W.srgb)) {
    if (!W.over.img || W.sets_srgb != W.srgb) {
      if (W.over.img) img_free(&W.over);
      W.over_ok = 0;
      if (!img_new(&W.over, W.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, V.w, V.h, 1, 0, 0)) ok = 0;
    }
    if (ok && !W.set_game) {
      VkDescriptorSetLayout two[2] = {W.dsl, W.dsl}; VkDescriptorSet sets[2];
      VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, W.dpool, 2, two};
      if (vk.AllocateDescriptorSets(V.dev, &ai, sets) != VK_SUCCESS) ok = 0; else { W.set_game = sets[0]; W.set_over = sets[1]; }
    }
    if (ok) {
      VkDescriptorImageInfo ii[2] = {{W.samp, W.srgb ? wr->im.view : img_sub(&wr->im, 0, 0, 1), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {W.samp, W.over.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
      VkWriteDescriptorSet wd[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, W.set_game, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[0], 0, 0},
                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, W.set_over, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[1], 0, 0}};
      vk.UpdateDescriptorSets(V.dev, 2, wd, 0, 0);
      W.sets_srgb = W.srgb;
    }
  }
  if (!ok) { vlog("the screen: its pictures could not be prepared"); screen_drop(0); return 0; }
  if (!(W.said & 1) || W.remade) vlog("the screen: pictures go to it straight from the graphics processor: %u pictures of %ux%u, format %d (%s), the game's picture is %dx%d%s",
       W.n, ext.width, ext.height, (int)W.fmt, W.srgb ? "with the sRGB conversion, undone when reading" : "number by number", V.w, V.h, W.can_read ? "" : ", cannot be read back");
  W.said |= 1;
  return 1;
}
int vkr_direct(void) { return V.ok && W.sc != VK_NULL_HANDLE; }
int vkr_window(void *native, int w, int h) {
  if (!V.ok) return 0;
  pthread_mutex_lock(&g_qlock);
  int ok = 0;
  if (!native) screen_drop(1);
  else if (!V.has_swapchain) {
    if (!(W.said & 2)) vlog("the screen: this Vulkan has no way to show pictures on a window (%s): the finished picture is copied by the main processor", V.has_surface ? "the device lacks VK_KHR_swapchain" : "no window extension");
    W.said |= 2;
  } else if (W.native == native && W.sc && W.w == w && W.h == h) ok = 1;
  else {
    flush(0);                                              /* (on the drawing thread: nothing of ours is half recorded) */
    screen_drop(1);
    W.w = w; W.h = h;
#ifdef __ANDROID__
    VkAndroidSurfaceCreateInfoKHR ci = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, 0, 0, (struct ANativeWindow *)native};
    VkResult r = vk.CreateAndroidSurfaceKHR(V.inst, &ci, 0, &W.surf);
#else
    VkHeadlessSurfaceCreateInfoEXT ci = {VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT, 0, 0};
    VkResult r = vk.CreateHeadlessSurfaceEXT(V.inst, &ci, 0, &W.surf);
#endif
    VkBool32 can = VK_FALSE;
    if (r != VK_SUCCESS) { vlog("the screen: Vulkan did not take the window (%s, %d)", vk_err(r), (int)r); W.surf = VK_NULL_HANDLE; }
    else if (vk.GetPhysicalDeviceSurfaceSupportKHR(V.pd, V.qfam, W.surf, &can) != VK_SUCCESS || !can) { vlog("the screen: this device's queue cannot show pictures on the window"); screen_drop(1); }
    else { W.native = native; ok = screen_make(); if (!ok) screen_drop(1); }
  }
  pthread_mutex_unlock(&g_qlock);
  return ok;
}
/* 1 shown; 0 this way does not work (any more): the caller gives the window up and copies the picture itself; -1 not this time */
int vkr_show(const uint8_t *overlay, int changed, uint8_t *readback) {
  if (!V.ok || !W.sc) return 0;
  Rb *wr = g_rb_get(g_win_color);
  if (!wr || !wr->im.img) return 0;
  pthread_mutex_lock(&g_qlock);
  int res = 0;
  if (!W.sc) goto out;
  pass_end();
  if (overlay && (changed || !W.over_ok)) { img_upload(&W.over, 0, 0, 0, 0, V.w, V.h, overlay, (size_t)V.w * (size_t)V.h * 4); W.over_ok = 1; }
  uint32_t turn = W.turn++ % SCREEN_TURNS, idx = 0;
  if (W.serial[turn]) serial_wait(W.serial[turn], UINT64_MAX);            /* this turn's two semaphores are free again */
  VkResult r = VK_SUCCESS;
  for (int attempt = 0; attempt < 2; attempt++) {
    r = vk.AcquireNextImageKHR(V.dev, W.sc, 2000000000ull, W.acq[turn], VK_NULL_HANDLE, &idx);
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) break;
    if (r == VK_TIMEOUT || r == VK_NOT_READY) { if (!(W.said & 4)) vlog("the screen: %s (2 seconds): this picture is not shown", vk_err(r)); W.said |= 4; res = -1; goto out; }
    vlog("the screen: asking for a picture: %s (%d)%s", vk_err(r), (int)r, attempt ? "" : "; making the screen's pictures again");
    if (attempt || (r != VK_ERROR_OUT_OF_DATE_KHR && r != VK_ERROR_SURFACE_LOST_KHR)) goto out;
    flush(0); screen_drop(0); W.remade++;
    if (!screen_make()) goto out;
    turn = W.turn++ % SCREEN_TURNS;
  }
  if (r == VK_SUBOPTIMAL_KHR && !(W.said & 8)) { vlog("the screen: the window says the pictures fit it less than well (turned or of another size): the system adapts them"); W.said |= 8; }
  img_layout(&wr->im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  if (overlay && W.over_ok) img_layout(&W.over, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  VkImageSubresourceRange whole = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkImageMemoryBarrier b0 = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, W.img[idx], whole};
  vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, 0, 0, 0, 1, &b0);
  VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, 0, W.view[idx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_RESOLVE_MODE_NONE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, {.color = {.float32 = {0, 0, 0, 1}}}};
  VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, 0, 0, {{0, 0}, W.ext}, 1, 0, 1, &att, 0, 0};
  vk.CmdBeginRendering(V.cmd, &ri);
  VkViewport vp = {0, 0, (float)W.ext.width, (float)W.ext.height, 0, 1}; VkRect2D sc = {{0, 0}, W.ext};
  vk.CmdSetViewport(V.cmd, 0, 1, &vp); vk.CmdSetScissor(V.cmd, 0, 1, &sc);
  float flip = 1;                                          /* the window's image has its first row at the bottom, as OpenGL has it */
  vk.CmdBindPipeline(V.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, W.pipe[0]);
  vk.CmdBindDescriptorSets(V.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, W.pl, 0, 1, &W.set_game, 0, 0);
  vk.CmdPushConstants(V.cmd, W.pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &flip);
  vk.CmdDraw(V.cmd, 3, 1, 0, 0);
  if (overlay && W.over_ok) {
    flip = 0;
    vk.CmdBindPipeline(V.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, W.pipe[1]);
    vk.CmdBindDescriptorSets(V.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, W.pl, 0, 1, &W.set_over, 0, 0);
    vk.CmdPushConstants(V.cmd, W.pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &flip);
    vk.CmdDraw(V.cmd, 3, 1, 0, 0);
  }
  vk.CmdEndRendering(V.cmd);
  uint8_t *rp = 0; size_t rrow = (size_t)W.ext.width * 4;
  VkImageMemoryBarrier b1 = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                             VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, W.img[idx], whole};
  if (readback && W.can_read && W.ext.width == (uint32_t)W.w && W.ext.height == (uint32_t)W.h) {                        /* tests: the picture as it goes to the screen */
    VkBuffer sb; VkDeviceSize so;
    rp = stage_get(rrow * W.ext.height, &sb, &so);
    if (rp) {
      VkImageMemoryBarrier br = b1; br.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT; br.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &br);
      VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {W.ext.width, W.ext.height, 1}};
      vk.CmdCopyImageToBuffer(V.cmd, W.img[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &c);
      b1.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b1.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &b1);
    }
  }
  if (!rp) vk.CmdPipelineBarrier(V.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &b1);
  V.sem_wait = W.acq[turn]; V.sem_signal = W.done[turn];
  W.serial[turn] = flush(rp ? 1 : 0);
  if (rp) {
    memcpy(readback, rp, rrow * W.ext.height);
    if (W.bgr) for (size_t i = 0; i < (size_t)W.ext.width * W.ext.height; i++) { uint8_t t = readback[i * 4]; readback[i * 4] = readback[i * 4 + 2]; readback[i * 4 + 2] = t; }
  }
  VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &W.done[turn], 1, &W.sc, &idx, 0};
  r = vk.QueuePresentKHR(V.queue, &pi);
  if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) { res = 1; W.shown++; }
  else if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR) {      /* the next picture gets new ones */
    vlog("the screen: handing a picture over: %s (%d); making the screen's pictures again", vk_err(r), (int)r);
    screen_drop(0); W.remade++;
    res = screen_make() ? -1 : 0;
  } else vlog("the screen: handing a picture over: %s (%d)", vk_err(r), (int)r);
out:
  if (!g_frame_counted) V.frames++;
  g_frame_counted = 0;
  pthread_mutex_unlock(&g_qlock);
  return res;
}
int vkr_device_type(unsigned *loader, unsigned *device) {
  if (!V.ok) return -1;
  if (loader) *loader = V.loader_api;
  if (device) *device = V.api;
  return (int)V.props.deviceType;
}
long vkr_stat(int which) {
  switch (which) {
    case 0: return V.mem_blocks; case 1: return V.mem_blocks_most; case 2: return V.mem_pieces; case 3: return (long)g_validation_msgs;
    case 4: return (long)W.shown; case 5: return (long)W.remade; case 6: return g_validation_control;
    case 7: return (long)BS.ck_changed; case 8: return (long)BS.ck_ranges; case 9: return g_late; case 10: return (long)V.buf_orphans;
    case 11: return (long)BS.copy_n; case 12: return (long)BS.copy_kept; case 13: return (long)BS.ck_copy_changed; case 14: return g_copy_plain; case 15: return g_sync_validation;
    default: return 0;
  }
}
int vkr_device(char *name, int cap, unsigned *vendor) {
  if (!V.ok) return -1;
  snprintf(name, (size_t)cap, "%s", V.props.deviceName);
  if (vendor) *vendor = V.props.vendorID;
  return 0;
}
/* For the app's INFO panel: the device and how the game has used the renderer so far, as text (plain ASCII, Portuguese). */
int vkr_info(char *out, int cap) {
  if (cap <= 0) return 0;
  out[0] = 0;
  if (!V.ok) return 0;
  int n = snprintf(out, (size_t)cap,
    "GPU: %s  fabricante 0x%04X  driver 0x%X  Vulkan %u.%u.%u  texturas BC pela GPU: %s (descompactadas pelo app: %lu)\n"
    "Formatos que faltam:%s\n"
    "Quadros %lu  desenhos %lu  passes %lu  pipelines %lu  shaders %lu (faltando %lu)  blocos de memoria %ld  tela refeita %lu\n"
    "Buffers: mapeados p/ escrita %lu (sem sincronia %lu)  dados novos em buffer em uso %lu  copias entre buffers %lu (%lu bytes, %lu guardadas na chamada)  cercas %lu (perguntadas %lu, ainda nao %lu)\n"
    "Comandos em voo %d  esperas por buffer %lu  nao feito: %lu vezes, %d tipos:\n",
    V.props.deviceName, V.props.vendorID, V.props.driverVersion, VK_API_VERSION_MAJOR(V.api), VK_API_VERSION_MINOR(V.api), VK_API_VERSION_PATCH(V.api), g_has_bc ? "sim" : "nao", g_bc_unpacked,
    g_lack[0] ? g_lack : " nenhum",
    V.frames, V.draws, V.passes, V.pipelines, V.shaders, V.shader_misses, V.mem_blocks, W.remade,
    BS.map_w, BS.map_unsync, V.buf_orphans, BS.copy_n, BS.copy_bytes, BS.copy_kept, BS.fences, BS.sync_asked, BS.sync_notyet,
    V.nflight, V.buf_stalls, (unsigned long)g_unsupported, g_once_n);
  if (n < 0) n = 0;
  if (n > cap - 1) n = cap - 1;
  for (int i = 0; i < g_once_n && i < 14 && n < cap - 110; i++) n += snprintf(out + n, (size_t)(cap - n), " - %.95s\n", g_once_seen[i]);
  return n;
}
void vkr_report(const char *when) {
  if (!V.ok) return;
  vlog("REPORT %s: frames %lu, draws %lu, passes %lu, pipelines %lu, programs linked %lu, shaders %lu (missing %lu), command buffers %lu (waited for %lu), uploads %lu (%lu bytes), clears %lu, copies between framebuffers %lu, "
       "descriptor sets %lu, buffers given new memory %lu, waits for a buffer %lu, BC texture levels unpacked on the processor %lu, things asked for and not done %lu, "
       "memory blocks taken from the device %ld (most at once %ld) holding %ld textures and buffers, pictures put on the screen by the graphics processor %lu (screen made again %lu times)%s",
       when, V.frames, V.draws, V.passes, V.pipelines, V.programs, V.shaders, V.shader_misses, V.flushes, V.waits, V.uploads, V.upload_bytes, V.clears, V.blits, V.desc_sets, V.buf_orphans, V.buf_stalls, g_bc_unpacked, g_unsupported,
       V.mem_blocks, V.mem_blocks_most, V.mem_pieces, W.shown, W.remade, V.validate ? ", checked by Khronos' validation layer" : "");
  vlog("BUFFERS %s: storage made %lu times (to stay mapped %lu), BufferData %lu of the same size and %lu of another, BufferSubData %lu (%lu into a buffer in use), "
       "mapped for writing %lu (unsynchronized %lu, to stay mapped %lu, whole content given up %lu, a range given up %lu; %lu into a buffer in use with no guard of the renderer's), "
       "InvalidateBufferData %lu (%lu while mapped), InvalidateBufferSubData %lu, fences %lu, asked about %lu times (%lu not finished yet), "
       "vertex data copied at the draw %lu times (%lu bytes), command buffers in flight now %d, largest storage made to stay mapped %lu bytes; "
       "with the device taken as behind: %lu ranges (%lu bytes) read by draws were compared when their command buffer counted as finished, %lu had been CHANGED by the program before that%s",
       when, BS.storage, BS.storage_persist, BS.data_same, BS.data_new, BS.sub, BS.sub_busy, BS.map_w, BS.map_unsync, BS.map_persist, BS.map_inv_buf, BS.map_inv_range, BS.map_busy_noguard,
       BS.inval, BS.inval_mapped, BS.inval_sub, BS.fences, BS.sync_asked, BS.sync_notyet, BS.copied, BS.copied_bytes, V.nflight, BS.persist_most, BS.ck_ranges, BS.ck_bytes, BS.ck_changed, g_late ? "; RECOMP_VKR_LATE: the device is taken to be frames behind" : "");
  vlog("COPIES %s: glCopyBufferSubData %lu times (%lu bytes; %lu with the source's bytes kept at the call%s), texture uploads out of a buffer %lu; "
       "with the device taken as behind: %lu ranges that were the source of a copy were compared, %lu had been CHANGED by the program before the copy counted as finished",
       when, BS.copy_n, BS.copy_bytes, BS.copy_kept, g_copy_plain ? "; RECOMP_VKR_COPY_PLAIN: no barriers, nothing kept" : "; a barrier before and after each", BS.pbo_reads, BS.ck_copy_ranges, BS.ck_copy_changed);
  {                                                        /* what each buffer the program writes is used for (the 14 most written or copied) */
    char line[1800]; size_t at = 0; uint32_t chosen[14]; int nch = 0;
    line[0] = 0;
    while (nch < 14 && at < sizeof line - 260) {
      uint32_t best = 0; unsigned long bw = 0;
      for (uint32_t i = 1; i < g_buf_n; i++) {
        Buf *b = &g_buf[i]; unsigned long wgt = b->n_map + b->n_csrc + b->n_cdst + b->n_pbo; int had = 0;
        for (int q = 0; q < nch; q++) had |= chosen[q] == i;
        if (b->used && !had && wgt > bw) { best = i; bw = wgt; }
      }
      if (!best) break;
      Buf *b = &g_buf[best];
      at += (size_t)snprintf(line + at, sizeof line - at, " [buffer %u, %zu bytes, flags %#x: mapped for writing %lu, read by draws as vertices %lu and as indices %lu, source of a copy %lu, target of a copy %lu, source of a texture upload %lu]",
                             best, b->d.size, b->flags, b->n_map, b->n_vtx, b->n_idx, b->n_csrc, b->n_cdst, b->n_pbo);
      chosen[nch++] = best;
    }
    vlog("BUFUSE %s:%s", when, line[0] ? line : " no buffer was mapped for writing or copied");
  }
  vlog("INIT %s: %lu new images that can be drawn into started as zeros%s; base/max level narrowed %lu times, %lu views of some levels made", when, g_init_imgs, g_noinit ? " (RECOMP_VKR_NO_INIT: none)" : "", g_lv_set, g_lv_views);
  if (g_dirty) vlog("DIRTY %s: %lu new images started magenta, %lu new buffers as 0xA5", when, g_dirty_imgs, g_dirty_bufs);
  if (V.validate) vlog("VALIDATION REPORT %s: messages of the validation layer so far: %lu (the control at the start was %s)", when, g_validation_msgs, g_validation_control == 1 ? "reported" : "NOT reported");
}
static int fmt_ok(VkFormat f, VkFormatFeatureFlags need) { VkFormatProperties fp; vk.GetPhysicalDeviceFormatProperties(V.pd, f, &fp); return (fp.optimalTilingFeatures & need) == need; }
int vkr_init(void *lib, int width, int height) {
  if (V.ok) return 1;
  if (!lib) { vlog("no Vulkan library"); return 0; }
  vk.GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
  if (!vk.GetInstanceProcAddr) { vlog("the Vulkan library has no vkGetInstanceProcAddr"); return 0; }
  vk.CreateInstance = (PFN_vkCreateInstance)vk.GetInstanceProcAddr(0, "vkCreateInstance");
  PFN_vkEnumerateInstanceVersion ver = (PFN_vkEnumerateInstanceVersion)vk.GetInstanceProcAddr(0, "vkEnumerateInstanceVersion");
  uint32_t iv = VK_API_VERSION_1_0;
  if (ver) ver(&iv);
  V.loader_api = iv;
  { pthread_mutexattr_t ma; pthread_mutexattr_init(&ma); pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&g_qlock, &ma); pthread_mutexattr_destroy(&ma); }
  if (!vk.CreateInstance || iv < VK_API_VERSION_1_3) { vlog("the Vulkan library is version %u.%u; 1.3 is needed", VK_API_VERSION_MAJOR(iv), VK_API_VERSION_MINOR(iv)); return 0; }
  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "recomp", 1, "recomp vkr", 1, VK_API_VERSION_1_3};
  /* what the library offers beyond the core: a window to show on, and (asked for with RECOMP_VKR_VALIDATE=1) Khronos' checking layer */
#ifdef __ANDROID__
  const char *platform_surface = "VK_KHR_android_surface";
#else
  const char *platform_surface = "VK_EXT_headless_surface";
#endif
  PFN_vkEnumerateInstanceExtensionProperties iext = (PFN_vkEnumerateInstanceExtensionProperties)vk.GetInstanceProcAddr(0, "vkEnumerateInstanceExtensionProperties");
  PFN_vkEnumerateInstanceLayerProperties ilay = (PFN_vkEnumerateInstanceLayerProperties)vk.GetInstanceProcAddr(0, "vkEnumerateInstanceLayerProperties");
  static VkExtensionProperties ep[256]; uint32_t nep = 256;
  if (!iext || iext(0, &nep, ep) < 0) nep = 0;
  int has_surf = 0, has_plat = 0, has_dbg = 0, has_layer = 0;
  for (uint32_t i = 0; i < nep; i++) {
    if (!strcmp(ep[i].extensionName, "VK_KHR_surface")) has_surf = 1;
    if (!strcmp(ep[i].extensionName, platform_surface)) has_plat = 1;
    if (!strcmp(ep[i].extensionName, "VK_EXT_debug_utils")) has_dbg = 1;
  }
  const char *e_val = getenv("RECOMP_VKR_VALIDATE");
  const char *layer = "VK_LAYER_KHRONOS_validation";
  if (e_val && atoi(e_val) > 0 && ilay) {
    static VkLayerProperties lp[64]; uint32_t nlp = 64;
    if (ilay(&nlp, lp) < 0) nlp = 0;
    for (uint32_t i = 0; i < nlp; i++) if (!strcmp(lp[i].layerName, layer)) has_layer = 1;
    if (has_layer) {                                       /* the layer brings VK_EXT_debug_utils with it */
      uint32_t n2 = 0; if (iext && iext(layer, &n2, 0) >= 0 && n2) has_dbg = 1;
      if (atoi(e_val) >= 2 && iext) {                      /* and VK_EXT_validation_features, through which the synchronization checks are asked for */
        static VkExtensionProperties le[64]; uint32_t nle = 64;
        if (iext(layer, &nle, le) < 0) nle = 0;
        for (uint32_t i = 0; i < nle; i++) if (!strcmp(le[i].extensionName, "VK_EXT_validation_features")) g_sync_validation = 1;
        if (!g_sync_validation) vlog("RECOMP_VKR_VALIDATE=2: this machine's layer has no VK_EXT_validation_features: no synchronization checks");
      }
    } else vlog("RECOMP_VKR_VALIDATE: this machine has no %s", layer);
  }
  const char *iexts[6]; uint32_t niext = 0;
  V.has_surface = has_surf && has_plat;
  if (V.has_surface) { iexts[niext++] = "VK_KHR_surface"; iexts[niext++] = platform_surface; }
  V.validate = has_layer && has_dbg;
  if (V.validate) iexts[niext++] = "VK_EXT_debug_utils";
  if (!V.validate) g_sync_validation = 0;
  if (g_sync_validation) iexts[niext++] = "VK_EXT_validation_features";
  static const VkValidationFeatureEnableEXT sync_on[1] = {VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT};
  VkValidationFeaturesEXT vfe = {VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT, 0, 1, sync_on, 0, 0};
  VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, g_sync_validation ? &vfe : 0, 0, &app, V.validate ? 1u : 0u, &layer, niext, iexts};
  VkResult r = vk.CreateInstance(&ici, 0, &V.inst);
  if (r != VK_SUCCESS && niext) {                          /* without the extras rather than not at all */
    vlog("vkCreateInstance with %u extensions: error %d; trying without", niext, (int)r);
    V.has_surface = V.validate = 0; g_sync_validation = 0;
    VkInstanceCreateInfo plain = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &app, 0, 0, 0, 0};
    r = vk.CreateInstance(&plain, 0, &V.inst);
  }
  if (r != VK_SUCCESS) { vlog("vkCreateInstance: error %d", (int)r); return 0; }
#define X(n) vk.n = (PFN_vk##n)vk.GetInstanceProcAddr(V.inst, "vk" #n); if (!vk.n) { vlog("Vulkan function vk" #n " is missing"); return 0; }
  VKR_INSTANCE_FUNCS(X)
#undef X
  vk.GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)vk.GetInstanceProcAddr(V.inst, "vkGetDeviceProcAddr");
#define X(n) vk.n = (PFN_vk##n)vk.GetInstanceProcAddr(V.inst, "vk" #n);
  VKR_OPT_INSTANCE_FUNCS(X)
#undef X
#ifdef __ANDROID__
  vk.CreateAndroidSurfaceKHR = (PFN_vkCreateAndroidSurfaceKHR)vk.GetInstanceProcAddr(V.inst, "vkCreateAndroidSurfaceKHR");
  if (!vk.CreateAndroidSurfaceKHR) V.has_surface = 0;
#else
  vk.CreateHeadlessSurfaceEXT = (PFN_vkCreateHeadlessSurfaceEXT)vk.GetInstanceProcAddr(V.inst, "vkCreateHeadlessSurfaceEXT");
  if (!vk.CreateHeadlessSurfaceEXT) V.has_surface = 0;
#endif
  if (V.validate && vk.CreateDebugUtilsMessengerEXT) {
    VkDebugUtilsMessengerCreateInfoEXT mi = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, 0, 0,
      VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
      VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, validation_said, 0};
    if (vk.CreateDebugUtilsMessengerEXT(V.inst, &mi, 0, &V.debug_messenger) != VK_SUCCESS) V.validate = 0;
  } else V.validate = 0;
  /* The device: a graphics processor before anything that draws on the main processor. RECOMP_VKR_DEVICE=<part of a name> picks by name. */
  VkPhysicalDevice pds[8]; uint32_t npd = 8;
  vk.EnumeratePhysicalDevices(V.inst, &npd, pds);
  VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13};
  const char *e_dev = getenv("RECOMP_VKR_DEVICE");
  int best = -1;
  for (uint32_t i = 0; i < npd; i++) {
    VkPhysicalDeviceProperties pr;
    vk.GetPhysicalDeviceProperties(pds[i], &pr);
    static const char *const kinds[] = {"other", "graphics processor (integrated)", "graphics processor (separate)", "virtual", "main processor (software)"};
    const char *kind = pr.deviceType <= 4 ? kinds[pr.deviceType] : "?";
    if (pr.apiVersion < VK_API_VERSION_1_3) { vlog("device %s (%s) offers Vulkan %u.%u: not used", pr.deviceName, kind, VK_API_VERSION_MAJOR(pr.apiVersion), VK_API_VERSION_MINOR(pr.apiVersion)); continue; }
    f13.dynamicRendering = 0;
    vk.GetPhysicalDeviceFeatures2(pds[i], &f2);
    if (!f13.dynamicRendering) { vlog("device %s (%s) has no dynamic rendering: not used", pr.deviceName, kind); continue; }
    int score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 4 : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 3 : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ? 2 :
                pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
    if (e_dev && e_dev[0] && strstr(pr.deviceName, e_dev)) score += 10;
    if (npd > 1) vlog("device %u of %u: %s (%s), Vulkan %u.%u.%u", i + 1, npd, pr.deviceName, kind, VK_API_VERSION_MAJOR(pr.apiVersion), VK_API_VERSION_MINOR(pr.apiVersion), VK_API_VERSION_PATCH(pr.apiVersion));
    if (score > best) { best = score; V.pd = pds[i]; V.props = pr; V.feats = f2.features; }
  }
  if (!V.pd) { vlog("no device with Vulkan 1.3"); return 0; }
  V.api = V.props.apiVersion;
  /* The user reproduced corruption only in this native renderer on Xclipse. Mesa and the
   * system OpenGL ES path are clean on the same device. Prefer Mesa only for an automatic
   * choice; an explicit GFX selection of Vulkan native remains available. */
  const char *auto_gfx = getenv("RECOMP_VKR_AUTO");
  if (vkr_xclipse_default_fallback(V.props.vendorID, V.props.deviceName,
                                   auto_gfx && atoi(auto_gfx) > 0)) {
    vlog("Xclipse detected (vendor %#06x, device %s): automatic graphics choice uses Mesa; select Vulkan nativo in GFX to try the native renderer", V.props.vendorID, V.props.deviceName);
    if (V.debug_messenger && vk.DestroyDebugUtilsMessengerEXT)
      vk.DestroyDebugUtilsMessengerEXT(V.inst, V.debug_messenger, 0);
    V.debug_messenger = 0;
    vk.DestroyInstance(V.inst, 0);
    V.inst = 0;
    return 0;
  }
  vk.GetPhysicalDeviceMemoryProperties(V.pd, &V.mem);
  VkQueueFamilyProperties qf[16]; uint32_t nq = 16;
  vk.GetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, qf);
  V.qfam = UINT32_MAX;
  for (uint32_t i = 0; i < nq; i++) if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && V.qfam == UINT32_MAX) V.qfam = i;
  if (V.qfam == UINT32_MAX) { vlog("no graphics queue"); return 0; }
  float prio = 1;
  VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, V.qfam, 1, &prio};
  /* every optional ability the device has is turned on (the game's shaders may use any of them), except the one that only slows it down */
  VkPhysicalDeviceFeatures want = V.feats;
  want.robustBufferAccess = VK_FALSE;
  VkPhysicalDeviceVulkan13Features w13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES}; w13.dynamicRendering = VK_TRUE;
  static VkExtensionProperties dep[512]; uint32_t ndep = 512;
  if (vk.EnumerateDeviceExtensionProperties(V.pd, 0, &ndep, dep) < 0) ndep = 0;
  V.has_swapchain = 0;
  for (uint32_t i = 0; i < ndep; i++) if (!strcmp(dep[i].extensionName, "VK_KHR_swapchain")) V.has_swapchain = V.has_surface;
  const char *dext = "VK_KHR_swapchain";
  VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &w13, 0, 1, &qci, 0, 0, V.has_swapchain ? 1u : 0u, &dext, &want};
  r = vk.CreateDevice(V.pd, &dci, 0, &V.dev);
  if (r != VK_SUCCESS) { vlog("vkCreateDevice: error %d", (int)r); return 0; }
#define X(n) vk.n = (PFN_vk##n)vk.GetDeviceProcAddr(V.dev, "vk" #n); if (!vk.n) { vlog("Vulkan function vk" #n " is missing"); return 0; }
  VKR_DEVICE_FUNCS(X)
#undef X
#define X(n) vk.n = (PFN_vk##n)vk.GetDeviceProcAddr(V.dev, "vk" #n);
  VKR_OPT_DEVICE_FUNCS(X)
#undef X
  if (!vk.CreateSwapchainKHR || !vk.AcquireNextImageKHR || !vk.QueuePresentKHR || !vk.GetSwapchainImagesKHR || !vk.DestroySwapchainKHR || !vk.DestroySurfaceKHR ||
      !vk.GetPhysicalDeviceSurfaceSupportKHR || !vk.GetPhysicalDeviceSurfaceCapabilitiesKHR || !vk.GetPhysicalDeviceSurfaceFormatsKHR) V.has_swapchain = 0;
  if (V.validate) {
    /* The control: is the layer really checking? One call that breaks a rule on purpose (a buffer of size 0); a layer that checks
       reports it. Without this, a session with no messages could also mean a layer that sits there and says nothing. */
    unsigned long before = g_validation_msgs;
    VkBufferCreateInfo bad = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, 0, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0};
    VkBuffer nb = VK_NULL_HANDLE;
    g_validation_quiet = 1;
    if (vk.CreateBuffer(V.dev, &bad, 0, &nb) == VK_SUCCESS && nb) vk.DestroyBuffer(V.dev, nb, 0);
    g_validation_quiet = 0;
    g_validation_control = g_validation_msgs > before;
    g_validation_msgs = before;
    if (g_sync_validation) vlog("validation layer: synchronization checks are on (RECOMP_VKR_VALIDATE=2)");
    vlog("validation layer: in use; the control (one call that breaks a rule on purpose) was %s", g_validation_control ? "reported: the layer is checking" : "NOT REPORTED: the layer is not checking, its silence means nothing");
  }
  vk.GetDeviceQueue(V.dev, V.qfam, 0, &V.queue);
  VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, V.qfam};
  CHECK(vk.CreateCommandPool(V.dev, &pci, 0, &V.pool));
  V.w = width; V.h = height;
  g_has_bc = V.feats.textureCompressionBC != 0 && !getenv("RECOMP_VKR_NO_BC");   /* RECOMP_VKR_NO_BC: for tests, as on a device without BC textures */
  { const char *e_cp = getenv("RECOMP_VKR_COPY_PLAIN"); g_copy_plain = e_cp && atoi(e_cp) > 0; if (g_copy_plain) vlog("RECOMP_VKR_COPY_PLAIN: copies between buffers as before (no barriers, the source read when the device gets to it)"); }
  { const char *e_n = getenv("RECOMP_VKR_NO_INIT"); g_noinit = e_n && atoi(e_n) > 0; if (g_noinit) vlog("RECOMP_VKR_NO_INIT: new images are left as the memory was"); }
  { const char *e_d = getenv("RECOMP_VKR_DIRTY"); g_dirty = e_d && atoi(e_d) > 0; if (g_dirty) vlog("RECOMP_VKR_DIRTY: every new image starts magenta and every new buffer as bytes 0xA5 (what never-written memory shows on a graphics processor, made visible here)"); }
  { const char *e_late = getenv("RECOMP_VKR_LATE"); g_late = e_late ? atoi(e_late) : 0; if (g_late < 0) g_late = 0; if (g_late > 8) g_late = 8;
    if (g_late) vlog("RECOMP_VKR_LATE=%d: a command buffer counts as finished %d frames after it was handed over (as on a graphics processor that is behind)", g_late, g_late); }
  if (!fmt_ok(VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) g_d24s8 = VK_FORMAT_D32_SFLOAT_S8_UINT;
  if (!fmt_ok(VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) g_d24 = VK_FORMAT_D32_SFLOAT;
  {                                                        /* what the game is known to use (session 41, render-args.txt) and this device does not take: said once, at the start */
    static const struct { VkFormat f; const char *n; } vf[] = {
      {VK_FORMAT_R32G32_SFLOAT, "2 floats"}, {VK_FORMAT_R32G32B32_SFLOAT, "3 floats"}, {VK_FORMAT_R32G32B32A32_SFLOAT, "4 floats"}, {VK_FORMAT_R8G8B8A8_UNORM, "4 bytes normalized"},
      {VK_FORMAT_R16G16_SNORM, "2 shorts normalized"}, {VK_FORMAT_R16G16B16A16_SNORM, "4 shorts normalized"}, {VK_FORMAT_A2B10G10R10_SNORM_PACK32, "10-10-10-2 signed normalized"},
      {VK_FORMAT_R16G16B16A16_SFLOAT, "4 half floats"}, {VK_FORMAT_R8G8B8A8_UINT, "4 bytes as integers"}, {VK_FORMAT_R16G16B16A16_UINT, "4 shorts as integers"}, {VK_FORMAT_R32_UINT, "1 integer"}};
    static const struct { VkFormat f; const char *n; VkFormatFeatureFlags need; } tf[] = {
      {VK_FORMAT_R8G8B8A8_SRGB, "RGBA8 sRGB", VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT},
      {VK_FORMAT_R8_UNORM, "R8", VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT},
      {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "R11G11B10 float", VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT},
      {VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16 float", VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT},
      {VK_FORMAT_R32G32B32A32_SFLOAT, "RGBA32 float", VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT},
      {VK_FORMAT_D24_UNORM_S8_UINT, "depth 24 + stencil 8 (D32F + S8 stands in)", VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT}};
    char *lack = g_lack; size_t at = 0; lack[0] = 0;
#define sizeof_lack sizeof g_lack
    for (unsigned i = 0; i < sizeof vf / sizeof vf[0]; i++) {
      VkFormatProperties fp; vk.GetPhysicalDeviceFormatProperties(V.pd, vf[i].f, &fp);
      if (!(fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) && at < sizeof_lack - 80) at += (size_t)snprintf(lack + at, sizeof_lack - at, " [vertex data: %s]", vf[i].n);
    }
    for (unsigned i = 0; i < sizeof tf / sizeof tf[0]; i++)
      if (!fmt_ok(tf[i].f, tf[i].need) && at < sizeof_lack - 80) at += (size_t)snprintf(lack + at, sizeof_lack - at, " [picture: %s]", tf[i].n);
    vlog("formats the game uses that this device does not take as they are:%s", lack[0] ? lack : " none");
#undef sizeof_lack
  }
  cmd_begin();
  V.ok = 1;
  /* OpenGL's starting state */
  memset(&S, 0, sizeof S);
  S.cmask[0] = S.cmask[1] = S.cmask[2] = S.cmask[3] = 1; S.dmask = 1; S.dfunc = 0x0201; S.front = 0x0901; S.cull_mode = 0x0405;
  S.src_rgb = S.src_a = 1; S.dst_rgb = S.dst_a = 0; S.eq_rgb = S.eq_a = 0x8006;
  for (int i = 0; i < 2; i++) { S.st[i].func = 0x0207; S.st[i].mask = S.st[i].wmask = 0xFFFFFFFFu; S.st[i].sfail = S.st[i].zfail = S.st[i].zpass = 0x1E00; }
  S.dfar = 1; S.clear_depth = 1; S.unpack_align = S.pack_align = 4;
  S.vp[2] = S.sc[2] = width; S.vp[3] = S.sc[3] = height;
  S.fbo0.draw[0] = 0x0405; S.fbo0.ndraw = 1; S.fbo0.read = 0x0405;
  for (int k = 0; k < 16; k++) { S.vao0.attr[k].binding = (uint32_t)k; S.vao0.attr[k].size = 4; S.vao0.attr[k].type = 0x1406; }
  S.fbo_dirty = S.texset_dirty = 1;
  /* the window: a colour image and a depth and stencil image of the window's size */
  /* The window takes the sRGB conversion when the program turns GL_FRAMEBUFFER_SRGB on, as the windows of desktop OpenGL drivers do
     (and Mesa's): the game turns it on once and copies its finished sRGB picture into the window. */
  g_win_color = g_rb_new(); rb_storage(&g_rb[g_win_color], 0x8C43, width, height);
  g_win_ds = g_rb_new(); rb_storage(&g_rb[g_win_ds], 0x88F0, width, height);
  if (!g_rb[g_win_color].im.img || !g_rb[g_win_ds].im.img) { vlog("the window's images could not be made"); V.ok = 0; return 0; }
  /* stand-ins: a white texture, a white cube, a depth texture holding 1; and the values of a missing vertex array */
  uint32_t white = 0xFFFFFFFFu; float one = 1.0f; uint16_t one16 = 0xFFFF;
  g_white2d = g_tex_new(); g_tex[g_white2d].target = 0x0DE1; tex_define(&g_tex[g_white2d], 0, 0, 0x8058, 1, 1, (const uint8_t *)&white, 4);
  g_whitecube = g_tex_new(); g_tex[g_whitecube].target = 0x8513; for (int f = 0; f < 6; f++) tex_define(&g_tex[g_whitecube], f, 0, 0x8058, 1, 1, (const uint8_t *)&white, 4);
  g_depth1 = g_tex_new(); g_tex[g_depth1].target = 0x0DE1;
  if (fmt_ok(VK_FORMAT_D16_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) tex_define(&g_tex[g_depth1], 0, 0, 0x81A5, 1, 1, (const uint8_t *)&one16, 2);
  else tex_define(&g_tex[g_depth1], 0, 0, 0x8CAC, 1, 1, (const uint8_t *)&one, 4);
  tex_realize(&g_tex[g_white2d]); tex_realize(&g_tex[g_whitecube]); tex_realize(&g_tex[g_depth1]);
  g_samp_plain = g_samp_new(); samp_defaults(&g_samp[g_samp_plain]);
  devbuf_new(&g_zero, 64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  if (g_zero.map) { float z[4] = {0, 0, 0, 1}; memcpy(g_zero.map, z, 16); }
  /* the window starts black */
  if (pass_begin()) { S.clear[3] = 1; gl_Clear(0x4000 | 0x100 | 0x400); S.clear[3] = 0; }
  snprintf(g_renderer, sizeof g_renderer, "recomp Vulkan renderer (%s)", V.props.deviceName);
  static const char *const kinds[] = {"other", "a graphics processor (integrated)", "a graphics processor (separate)", "a virtual graphics processor", "the main processor: software, no graphics processor"};
  vlog("renderer written on Vulkan: device \"%s\" (%s; vendor 0x%04X, driver version 0x%X), Vulkan %u.%u.%u, window %dx%d, BC textures %s, depth+stencil format %d, at most %u memory blocks, no OpenGL library in use",
       V.props.deviceName, V.props.deviceType <= 4 ? kinds[V.props.deviceType] : "?", V.props.vendorID, V.props.driverVersion, VK_API_VERSION_MAJOR(V.api), VK_API_VERSION_MINOR(V.api), VK_API_VERSION_PATCH(V.api), width, height, g_has_bc ? "yes" : "NO", (int)g_d24s8, V.props.limits.maxMemoryAllocationCount);
  return 1;
}
#endif

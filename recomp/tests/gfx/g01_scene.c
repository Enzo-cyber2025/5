/* Graphics test program for the static recompiler: an ordinary Windows x86-64 program that
 * opens a window, renders an animated scene with Vulkan (vulkan-1.dll), reads every frame
 * back, prints its hash and saves three frames as .bmp. It is NOT game code; it exists so
 * that the original and the recompiled program can be compared frame by frame.
 *
 * Every coordinate is an integer number of pixels and every edge avoids pixel centres, so
 * the rasterised image is fully determined by the program. Presentation to the window is
 * best effort and silent: without a window the program renders off screen only. */
#include "../src/mini.h"
#include <vulkan/vulkan_core.h>
#include "shaders.h"

typedef struct VkWin32SurfaceCreateInfoKHR { VkStructureType sType; const void *pNext; VkFlags flags; void *hinstance; void *hwnd; } VkWin32SurfaceCreateInfoKHR;
VkResult vkCreateWin32SurfaceKHR(VkInstance, const VkWin32SurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *);
IMPORT void *GetModuleHandleA(const char *name);
IMPORT void *CreateFileA(const char *name, uint32_t access, uint32_t share, void *sa, uint32_t disposition, uint32_t flags, void *tmpl);
IMPORT uint16_t RegisterClassExA(const void *wc);
IMPORT void *CreateWindowExA(uint32_t ex, const char *cls, const char *title, uint32_t style, int x, int y, int w, int h, void *parent, void *menu, void *inst, void *param);
IMPORT int ShowWindow(void *hwnd, int cmd);
IMPORT int PeekMessageA(void *msg, void *hwnd, uint32_t lo, uint32_t hi, uint32_t remove);
IMPORT int TranslateMessage(const void *msg);
IMPORT intptr_t DispatchMessageA(const void *msg);
IMPORT intptr_t DefWindowProcA(void *hwnd, uint32_t msg, uintptr_t wp, intptr_t lp);
IMPORT int DestroyWindow(void *hwnd);
IMPORT const char *GetCommandLineA(void);
IMPORT void Sleep(uint32_t ms);
typedef struct WndClassEx { uint32_t cbSize, style; intptr_t (*proc)(void *, uint32_t, uintptr_t, intptr_t); int32_t clsExtra, wndExtra;
                            void *hInstance, *hIcon, *hCursor, *hbrBackground; const char *menuName, *className; void *hIconSm; } WndClassEx;

#define W 640
#define H 360
#define FRAMES 90
#define SHOW_FRAME (FRAMES / 2)
#define SHOW_MS 4000
/* "show" on the command line keeps frame SHOW_FRAME on the screen for SHOW_MS, so that a
 * screenshot of the window can be taken. Nothing the program prints or saves changes. */
static int g_show;
static NOINLINE void read_command_line(void) {
  const char *c = GetCommandLineA();
  if (!c) return;
  for (; *c; c++)
    if (c[0] == ' ' && c[1] == 's' && c[2] == 'h' && c[3] == 'o' && c[4] == 'w' && (c[5] == 0 || c[5] == ' ')) g_show = 1;
}
#define MAX_VERTS 60000
typedef struct Vertex { float x, y; uint8_t r, g, b, a; } Vertex;
static Vertex g_verts[MAX_VERTS];
static uint32_t g_nverts;

/* ------------------------------------------------------------------ scene (CPU side) */
static NOINLINE void vert(int x, int y, uint32_t rgb) {
  if (g_nverts >= MAX_VERTS) return;
  Vertex *v = &g_verts[g_nverts++];
  v->x = (float)x * (2.0f / (float)W) - 1.0f;
  v->y = (float)y * (2.0f / (float)H) - 1.0f;
  v->r = (uint8_t)(rgb >> 16); v->g = (uint8_t)(rgb >> 8); v->b = (uint8_t)rgb; v->a = 255;
}
static void tri(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t rgb) { vert(x0, y0, rgb); vert(x1, y1, rgb); vert(x2, y2, rgb); }
static void rect(int x0, int y0, int x1, int y1, uint32_t rgb) {
  if (x1 <= x0 || y1 <= y0) return;
  tri(x0, y0, x1, y0, x1, y1, rgb);
  tri(x0, y0, x1, y1, x0, y1, rgb);
}
static NOINLINE int isqrt(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }
static void disc(int cx, int cy, int r, uint32_t rgb) {
  for (int dy = -r; dy < r; dy += 2) {
    int m = dy + 1, half = isqrt(r * r - m * m);
    rect(cx - half, cy + dy, cx + half, cy + dy + 2, rgb);
  }
}
static NOINLINE uint32_t mix(uint32_t a, uint32_t b, int t, int n) {
  uint32_t out = 0;
  for (int s = 16; s >= 0; s -= 8) {
    int ca = (int)((a >> s) & 255), cb = (int)((b >> s) & 255);
    out |= (uint32_t)(ca + (cb - ca) * t / n) << s;
  }
  return out;
}
static const uint8_t font[][8] = {
    {'A', 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, {'C', 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, {'E', 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
    {'F', 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, {'M', 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, {'N', 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},
    {'O', 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {'P', 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, {'R', 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
    {'S', 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, {'T', 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, {'0', 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
    {'1', 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, {'2', 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {'3', 0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
    {'4', 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {'5', 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, {'6', 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
    {'7', 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, {'8', 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {'9', 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}};
static void text(int x, int y, int s, const char *str, uint32_t rgb) {
  for (; *str; str++, x += 6 * s)
    for (unsigned g = 0; g < sizeof font / sizeof font[0]; g++)
      if (font[g][0] == (uint8_t)*str)
        for (int row = 0; row < 7; row++)
          for (int col = 0; col < 5; col++)
            if (font[g][1 + row] & (0x10 >> col)) rect(x + col * s, y + row * s, x + col * s + s, y + row * s + s, rgb);
}
static void wheel(int cx, int cy, int spin) {
  disc(cx, cy, 16, 0x15151A);
  disc(cx, cy, 8, 0x9A9AA5);
  static const int8_t dx[8] = {5, 4, 0, -4, -5, -4, 0, 4}, dy[8] = {0, 4, 5, 4, 0, -4, -5, -4};
  rect(cx + dx[spin & 7] - 2, cy + dy[spin & 7] - 2, cx + dx[spin & 7] + 2, cy + dy[spin & 7] + 2, 0x30303A);
}
static NOINLINE void build_scene(int t) {
  g_nverts = 0;
  for (int i = 0; i < 9; i++) rect(0, i * 20, W, i * 20 + 20, mix(0x1B2A6B, 0xF59A4C, i, 8));          /* sky */
  disc(470, 150, 34, 0xFFE08A);
  disc(470, 150, 26, 0xFFF3C4);
  for (int i = -1; i < 6; i++) {                                                                       /* far hills, slow */
    int x = i * 160 - (t / 2) % 160, h = 31 + 8 * ((i + t / 320 + 7) % 3);
    tri(x, 190, x + 80, 190 - h, x + 160, 190, 0x3B4A6E);
  }
  rect(0, 180, W, 190, 0x3B4A6E);
  for (int i = -1; i < 8; i++) {                                                                       /* near hills */
    int x = i * 96 - t % 96;
    tri(x, 214, x + 48, 214 - 23, x + 96, 214, 0x2F5D3A);
  }
  rect(0, 190, W, 236, 0x2F5D3A);
  rect(0, 236, W, 244, 0x8D8F96);                                                                      /* guard rail */
  rect(0, 244, W, H, 0x3A3B40);                                                                        /* road */
  rect(0, 248, W, 251, 0xE8E8E8);
  rect(0, 348, W, 351, 0xE8E8E8);
  for (int i = -1; i < 9; i++) { int x = i * 80 - (t * 8) % 80; rect(x, 296, x + 44, 302, 0xF2D34B); }   /* lane dashes */
  for (int i = -1; i < 5; i++) {                                                                       /* poles and signs */
    int x = i * 200 - (t * 4) % 200 + 60;
    rect(x, 150, x + 4, 244, 0x55565C);
    rect(x - 14, 150, x + 18, 170, ((i + t * 4 / 200) & 1) ? 0x2E6FD0 : 0xD03A2E);
    rect(x - 10, 154, x + 14, 166, 0xF4F4F4);
  }
  int bob = (t / 3) & 1, ty = 262 + bob, spin = t;
  rect(92, ty - 86, 372, ty + 14, 0xECECEF);                                                           /* trailer */
  rect(92, ty - 16, 372, ty - 8, 0xC8321E);
  rect(92, ty - 30, 372, ty - 26, 0x1F4FA8);
  text(118, ty - 72, 4, "RECOMP", 0x1F2430);
  rect(100, ty + 14, 364, ty + 22, 0x24252B);
  rect(376, ty - 70, 446, ty + 14, 0xC8321E);                                                          /* cab */
  tri(446, ty - 70, 446, ty - 21, 468, ty - 21, 0xC8321E);
  rect(446, ty - 21, 484, ty + 14, 0xC8321E);
  rect(404, ty - 62, 444, ty - 28, 0x9FD4EE);                                                          /* windows */
  tri(446, ty - 62, 446, ty - 27, 462, ty - 27, 0x9FD4EE);
  rect(376, ty - 80, 384, ty - 70, 0x8A8C93);
  rect(476, ty - 6, 486, ty + 2, 0xFFF0A0);                                                            /* headlight */
  tri(486, ty - 5, 548, ty - 16, 548, ty + 14, 0x6A6540);
  rect(372, ty + 14, 488, ty + 22, 0x24252B);
  wheel(140, ty + 30, spin); wheel(180, ty + 30, spin + 3); wheel(320, ty + 30, spin + 5);
  wheel(400, ty + 30, spin + 1); wheel(460, ty + 30, spin + 6);
  rect(0, 0, W, 26, 0x10131C);                                                                         /* caption */
  text(8, 6, 2, "RECOMP TEST SCENE", 0xE8E8E8);
  char num[10] = "FRAME 000";
  num[6] = (char)('0' + t / 100 % 10); num[7] = (char)('0' + t / 10 % 10); num[8] = (char)('0' + t % 10);
  text(250, 6, 2, num, 0xF2D34B);
  for (int b = 0; b < 8; b++) rect(600 - b * 10, 8, 608 - b * 10, 18, (t >> b) & 1 ? 0x58E06A : 0x2A3040);
}

/* ------------------------------------------------------------------ Vulkan */
static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfi;
static VkPhysicalDeviceMemoryProperties memp;
static VkSurfaceKHR surface;
static VkSwapchainKHR swapchain;
static VkImage sc_images[8];
static VkExtent2D sc_extent;
static VkSemaphore sem_acquire, sem_done;
static int presenting;

static void check(VkResult r, const char *what) {
  if (r != VK_SUCCESS) { pf("FAILED %s: %d\n", what, (int)r); out_flush(); ExitProcess(3); }
}
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
  for (uint32_t i = 0; i < memp.memoryTypeCount; i++)
    if ((bits >> i & 1) && (memp.memoryTypes[i].propertyFlags & want) == want) return i;
  check(VK_ERROR_FEATURE_NOT_PRESENT, "memory type");
  return 0;
}
static VkDeviceMemory buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer *buf) {
  VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
  check(vkCreateBuffer(dev, &bi, 0, buf), "vkCreateBuffer");
  VkMemoryRequirements mr;
  vkGetBufferMemoryRequirements(dev, *buf, &mr);
  VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                             .memoryTypeIndex = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
  VkDeviceMemory mem;
  check(vkAllocateMemory(dev, &ai, 0, &mem), "vkAllocateMemory");
  check(vkBindBufferMemory(dev, *buf, mem, 0), "vkBindBufferMemory");
  return mem;
}
static intptr_t wndproc(void *hwnd, uint32_t msg, uintptr_t wp, intptr_t lp) { return DefWindowProcA(hwnd, msg, wp, lp); }
static void barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags sa, VkAccessFlags da, VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
  VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = sa, .dstAccessMask = da, .oldLayout = from, .newLayout = to,
                            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, 0, 0, 0, 1, &b);
}

/* window + surface + swapchain; any failure just leaves presenting == 0 */
static NOINLINE void try_surface(void) {
  void *hinst = GetModuleHandleA(0);
  WndClassEx wc;
  memset(&wc, 0, sizeof wc);
  wc.cbSize = sizeof wc; wc.proc = wndproc; wc.hInstance = hinst; wc.className = "RecompScene";
  if (!RegisterClassExA(&wc)) return;
  void *hwnd = CreateWindowExA(0, "RecompScene", "recomp test scene", 0x90000000u /* WS_POPUP | WS_VISIBLE: client area is exactly W x H */, 40, 40, W, H, 0, 0, hinst, 0);
  if (!hwnd) return;
  ShowWindow(hwnd, 5);
  VkWin32SurfaceCreateInfoKHR si = {.sType = (VkStructureType)1000009000, .hinstance = hinst, .hwnd = hwnd};
  if (vkCreateWin32SurfaceKHR(inst, &si, 0, &surface) != VK_SUCCESS) surface = VK_NULL_HANDLE;
}
static NOINLINE void try_swapchain(void) {
  VkBool32 ok = 0;
  if (!surface || vkGetPhysicalDeviceSurfaceSupportKHR(pd, qfi, surface, &ok) != VK_SUCCESS || !ok) return;
  VkSurfaceCapabilitiesKHR caps;
  if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface, &caps) != VK_SUCCESS) return;
  if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return;
  VkSurfaceFormatKHR fmts[32];
  uint32_t nf = 32;
  VkResult r = vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &nf, fmts);
  if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !nf) return;
  VkSurfaceFormatKHR fmt = fmts[0];
  for (uint32_t i = 0; i < nf; i++)
    if (fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM || fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM) { fmt = fmts[i]; break; }
  sc_extent = caps.currentExtent;
  if (sc_extent.width == 0xFFFFFFFFu || !sc_extent.width || !sc_extent.height) { sc_extent.width = W; sc_extent.height = H; }
  uint32_t count = caps.minImageCount < 2 ? 2 : caps.minImageCount;
  if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  for (uint32_t b = 1; b <= 8; b <<= 1)
    if (caps.supportedCompositeAlpha & b) { alpha = (VkCompositeAlphaFlagBitsKHR)b; break; }
  /* let the compositor rotate: the program always draws an upright image */
  VkSurfaceTransformFlagBitsKHR pre = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
  VkSwapchainCreateInfoKHR sci = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface, .minImageCount = count, .imageFormat = fmt.format,
                                  .imageColorSpace = fmt.colorSpace, .imageExtent = sc_extent, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                  .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = pre, .compositeAlpha = alpha,
                                  .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
  if (vkCreateSwapchainKHR(dev, &sci, 0, &swapchain) != VK_SUCCESS) return;
  uint32_t ni = 8;
  r = vkGetSwapchainImagesKHR(dev, swapchain, &ni, sc_images);
  if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !ni) return;
  VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  if (vkCreateSemaphore(dev, &semi, 0, &sem_acquire) != VK_SUCCESS || vkCreateSemaphore(dev, &semi, 0, &sem_done) != VK_SUCCESS) return;
  presenting = 1;
}
static NOINLINE void present(VkCommandBuffer cmd, VkImage src) {
  uint32_t idx = 0;
  VkResult r = vkAcquireNextImageKHR(dev, swapchain, 2000000000ull, sem_acquire, VK_NULL_HANDLE, &idx);
  if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { presenting = 0; return; }
  /* largest 16:9 rectangle that fits, centred; the rest is cleared */
  int32_t ew = (int32_t)sc_extent.width, eh = (int32_t)sc_extent.height, dw = ew, dh = ew * H / W;
  if (dh > eh) { dh = eh; dw = eh * W / H; }
  int32_t ox = (ew - dw) / 2, oy = (eh - dh) / 2;
  VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  vkResetCommandBuffer(cmd, 0);
  vkBeginCommandBuffer(cmd, &bi);
  barrier(cmd, sc_images[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  VkClearColorValue black = {{0.03f, 0.03f, 0.05f, 1.0f}};
  VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdClearColorImage(cmd, sc_images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
  VkImageBlit blit = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {W, H, 1}},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{ox, oy, 0}, {ox + dw, oy + dh, 1}}};
  vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc_images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
  barrier(cmd, sc_images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  vkEndCommandBuffer(cmd);
  VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &sem_acquire, .pWaitDstStageMask = &stage,
                     .commandBufferCount = 1, .pCommandBuffers = &cmd, .signalSemaphoreCount = 1, .pSignalSemaphores = &sem_done};
  if (vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) { presenting = 0; return; }
  VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &sem_done, .swapchainCount = 1, .pSwapchains = &swapchain, .pImageIndices = &idx};
  r = vkQueuePresentKHR(queue, &pi);
  if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) presenting = 0;
  vkQueueWaitIdle(queue);
}

static NOINLINE void save_bmp(int frame, const uint8_t *rgba) {
  char name[] = "frame_000.bmp";
  name[6] = (char)('0' + frame / 100 % 10); name[7] = (char)('0' + frame / 10 % 10); name[8] = (char)('0' + frame % 10);
  void *f = CreateFileA(name, 0x40000000u, 0, 0, 2, 0x80, 0);
  if (f == (void *)(intptr_t)-1) return;
  static uint8_t out[54 + W * H * 3];
  memset(out, 0, 54);
  uint32_t size = sizeof out, off = 54, hdr = 40, w = W, h = H, planes_bpp = 1 | 24 << 16, img = W * H * 3;
  out[0] = 'B'; out[1] = 'M';
  memcpy(out + 2, &size, 4); memcpy(out + 10, &off, 4); memcpy(out + 14, &hdr, 4); memcpy(out + 18, &w, 4); memcpy(out + 22, &h, 4);
  memcpy(out + 26, &planes_bpp, 4); memcpy(out + 34, &img, 4);
  for (int y = 0; y < H; y++) {
    const uint8_t *s = rgba + (size_t)(H - 1 - y) * W * 4;
    uint8_t *d = out + 54 + (size_t)y * W * 3;
    for (int x = 0; x < W; x++) { d[x * 3] = s[x * 4 + 2]; d[x * 3 + 1] = s[x * 4 + 1]; d[x * 3 + 2] = s[x * 4]; }
  }
  uint32_t wr = 0;
  WriteFile(f, out, sizeof out, &wr, 0);
  CloseHandle(f);
}

int test_main(void) {
  static const char *const inst_ext[] = {"VK_KHR_surface", "VK_KHR_win32_surface"};
  VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "recomp-scene", .apiVersion = VK_API_VERSION_1_0};
  VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = inst_ext};
  if (vkCreateInstance(&ici, 0, &inst) != VK_SUCCESS) {
    ici.enabledExtensionCount = 0;
    check(vkCreateInstance(&ici, 0, &inst), "vkCreateInstance");
  } else {
    try_surface();
  }
  uint32_t n = 1;
  VkResult r = vkEnumeratePhysicalDevices(inst, &n, &pd);
  if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) check(VK_ERROR_INITIALIZATION_FAILED, "vkEnumeratePhysicalDevices");
  VkQueueFamilyProperties qf[16];
  n = 16;
  vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, qf);
  qfi = 0xFFFFFFFFu;
  for (uint32_t i = 0; i < n; i++)
    if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfi = i; break; }
  if (qfi == 0xFFFFFFFFu) check(VK_ERROR_INITIALIZATION_FAILED, "graphics queue");
  vkGetPhysicalDeviceMemoryProperties(pd, &memp);
  float prio = 1.0f;
  static const char *const dev_ext[] = {"VK_KHR_swapchain"};
  VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qfi, .queueCount = 1, .pQueuePriorities = &prio};
  VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
                            .enabledExtensionCount = surface ? 1u : 0u, .ppEnabledExtensionNames = dev_ext};
  if (vkCreateDevice(pd, &dci, 0, &dev) != VK_SUCCESS) {
    surface = VK_NULL_HANDLE;
    dci.enabledExtensionCount = 0;
    check(vkCreateDevice(pd, &dci, 0, &dev), "vkCreateDevice");
  }
  vkGetDeviceQueue(dev, qfi, 0, &queue);
  try_swapchain();

  /* off-screen colour target */
  VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W, H, 1},
                          .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
  VkImage image;
  check(vkCreateImage(dev, &ii, 0, &image), "vkCreateImage");
  VkMemoryRequirements mr;
  vkGetImageMemoryRequirements(dev, image, &mr);
  VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mem_type(mr.memoryTypeBits, 0)};
  VkDeviceMemory image_mem;
  check(vkAllocateMemory(dev, &mai, 0, &image_mem), "vkAllocateMemory(image)");
  check(vkBindImageMemory(dev, image, image_mem, 0), "vkBindImageMemory");
  VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                              .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  VkImageView view;
  check(vkCreateImageView(dev, &vi, 0, &view), "vkCreateImageView");
  VkAttachmentDescription att = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                 .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
  VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref};
  VkRenderPassCreateInfo rpi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub};
  VkRenderPass rp;
  check(vkCreateRenderPass(dev, &rpi, 0, &rp), "vkCreateRenderPass");
  VkFramebufferCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &view, .width = W, .height = H, .layers = 1};
  VkFramebuffer fb;
  check(vkCreateFramebuffer(dev, &fi, 0, &fb), "vkCreateFramebuffer");

  /* pipeline */
  VkShaderModuleCreateInfo smv = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof scene_vert, .pCode = scene_vert};
  VkShaderModuleCreateInfo smf = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof scene_frag, .pCode = scene_frag};
  VkShaderModule vs, fs;
  check(vkCreateShaderModule(dev, &smv, 0, &vs), "vkCreateShaderModule(vert)");
  check(vkCreateShaderModule(dev, &smf, 0, &fs), "vkCreateShaderModule(frag)");
  VkPipelineShaderStageCreateInfo stages[2] = {
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"}};
  VkVertexInputBindingDescription bind = {0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
  VkVertexInputAttributeDescription attrs[2] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 8}};
  VkPipelineVertexInputStateCreateInfo vin = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &bind,
                                              .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = attrs};
  VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
  VkViewport vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
  VkRect2D sc = {{0, 0}, {W, H}};
  VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc};
  VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                               .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1.0f};
  VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
  VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xF};
  VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba};
  VkPipelineLayoutCreateInfo pli = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  VkPipelineLayout layout;
  check(vkCreatePipelineLayout(dev, &pli, 0, &layout), "vkCreatePipelineLayout");
  VkGraphicsPipelineCreateInfo gpi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages, .pVertexInputState = &vin, .pInputAssemblyState = &ia,
                                      .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = rp};
  VkPipeline pipe;
  check(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, 0, &pipe), "vkCreateGraphicsPipelines");

  /* vertex and read-back buffers, persistently mapped */
  VkBuffer vbuf, rbuf;
  VkDeviceMemory vmem = buffer(sizeof g_verts, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf);
  VkDeviceMemory rmem = buffer((VkDeviceSize)W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbuf);
  void *vmap, *rmap;
  check(vkMapMemory(dev, vmem, 0, VK_WHOLE_SIZE, 0, &vmap), "vkMapMemory(vertex)");
  check(vkMapMemory(dev, rmem, 0, VK_WHOLE_SIZE, 0, &rmap), "vkMapMemory(readback)");
  VkCommandPoolCreateInfo cpi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = qfi};
  VkCommandPool pool;
  check(vkCreateCommandPool(dev, &cpi, 0, &pool), "vkCreateCommandPool");
  VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 2};
  VkCommandBuffer cmds[2];
  check(vkAllocateCommandBuffers(dev, &cai, cmds), "vkAllocateCommandBuffers");

  read_command_line();
  pf("scene %dx%d, %d frames\n", W, H, FRAMES);
  uint64_t all = 1469598103934665603ull;
  for (int t = 0; t < FRAMES; t++) {
    uint8_t msg[48];
    while (PeekMessageA(msg, 0, 0, 0, 1)) { TranslateMessage(msg); DispatchMessageA(msg); }
    build_scene(t);
    memcpy(vmap, g_verts, (size_t)g_nverts * sizeof(Vertex));
    VkCommandBuffer cmd = cmds[0];
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    check(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");
    check(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");
    VkClearValue clear = {.color = {{0.0f, 0.0f, 0.0f, 1.0f}}};
    VkRenderPassBeginInfo rbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &zero);
    vkCmdDraw(cmd, g_nverts, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbuf, 1, &region);
    check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    check(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
    check(vkQueueWaitIdle(queue), "vkQueueWaitIdle");
    const uint8_t *px = rmap;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < (size_t)W * H * 4; i++) h = (h ^ px[i]) * 1099511628211ull;
    all = (all ^ h) * 1099511628211ull;
    pf("frame %3d verts=%5u hash=%016llx\n", t, g_nverts, h);
    if (t == 0 || t == FRAMES / 2 || t == FRAMES - 1) save_bmp(t, px);
    if (presenting) present(cmds[1], image);
    if (g_show && t == SHOW_FRAME) Sleep(SHOW_MS);
  }
  pf("all frames %016llx\n", all);
  vkDeviceWaitIdle(dev);
  if (swapchain) vkDestroySwapchainKHR(dev, swapchain, 0);
  if (sem_acquire) vkDestroySemaphore(dev, sem_acquire, 0);
  if (sem_done) vkDestroySemaphore(dev, sem_done, 0);
  vkDestroyCommandPool(dev, pool, 0);
  vkUnmapMemory(dev, vmem); vkUnmapMemory(dev, rmem);
  vkDestroyBuffer(dev, vbuf, 0); vkDestroyBuffer(dev, rbuf, 0);
  vkFreeMemory(dev, vmem, 0); vkFreeMemory(dev, rmem, 0);
  vkDestroyPipeline(dev, pipe, 0); vkDestroyPipelineLayout(dev, layout, 0);
  vkDestroyShaderModule(dev, vs, 0); vkDestroyShaderModule(dev, fs, 0);
  vkDestroyFramebuffer(dev, fb, 0); vkDestroyRenderPass(dev, rp, 0);
  vkDestroyImageView(dev, view, 0); vkDestroyImage(dev, image, 0); vkFreeMemory(dev, image_mem, 0);
  vkDestroyDevice(dev, 0);
  if (surface) vkDestroySurfaceKHR(inst, surface, 0);
  vkDestroyInstance(inst, 0);
  return 0;
}

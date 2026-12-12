/* A small Win32 layer, written once and used by both sides of every comparison:
 *   - the recompiled program (wrappers read arguments from the guest CPU state), and
 *   - the native reference runner on x86-64 (wrappers are real ms_abi functions that the
 *     ORIGINAL machine code calls directly).
 * X(dll, name, number_of_arguments) */
#ifndef RECOMP_WIN32_H
#define RECOMP_WIN32_H
#include <stddef.h>
#include <stdint.h>

#define W32_LIST(X) \
  X(KERNEL32, GetStdHandle, 1) \
  X(KERNEL32, WriteFile, 5) \
  X(KERNEL32, ExitProcess, 1) \
  X(KERNEL32, GetProcessHeap, 0) \
  X(KERNEL32, HeapAlloc, 3) \
  X(KERNEL32, HeapFree, 3) \
  X(KERNEL32, HeapReAlloc, 4) \
  X(KERNEL32, VirtualAlloc, 4) \
  X(KERNEL32, VirtualFree, 3) \
  X(KERNEL32, GetLastError, 0) \
  X(KERNEL32, SetLastError, 1) \
  X(KERNEL32, GetTickCount, 0) \
  X(KERNEL32, Sleep, 1) \
  X(KERNEL32, GetCurrentThreadId, 0) \
  X(KERNEL32, GetCurrentProcessId, 0) \
  X(KERNEL32, GetCommandLineA, 0) \
  X(KERNEL32, GetModuleHandleA, 1) \
  X(KERNEL32, CreateThread, 6) \
  X(KERNEL32, WaitForSingleObject, 2) \
  X(KERNEL32, CloseHandle, 1) \
  X(KERNEL32, InitializeCriticalSection, 1) \
  X(KERNEL32, EnterCriticalSection, 1) \
  X(KERNEL32, LeaveCriticalSection, 1) \
  X(KERNEL32, DeleteCriticalSection, 1) \
  X(KERNEL32, TlsAlloc, 0) \
  X(KERNEL32, TlsGetValue, 1) \
  X(KERNEL32, TlsSetValue, 2) \
  X(KERNEL32, TlsFree, 1) \
  X(KERNEL32, QueryPerformanceCounter, 1) \
  X(KERNEL32, QueryPerformanceFrequency, 1) \
  X(KERNEL32, IsDebuggerPresent, 0) \
  X(KERNEL32, IsProcessorFeaturePresent, 1) \
  X(KERNEL32, GetSystemTimeAsFileTime, 1) \
  X(KERNEL32, CreateFileA, 7) \
  X(USER32, RegisterClassExA, 1) \
  X(USER32, CreateWindowExA, 12) \
  X(USER32, ShowWindow, 2) \
  X(USER32, PeekMessageA, 5) \
  X(USER32, TranslateMessage, 1) \
  X(USER32, DispatchMessageA, 1) \
  X(USER32, DefWindowProcA, 4) \
  X(USER32, DestroyWindow, 1) \
  VK_LIST(X)

/* Vulkan: the guest imports vulkan-1.dll and the host's own Vulkan driver executes the
 * calls. Structures have the same layout on Win64 and on 64-bit Linux/Android, and guest
 * pointers are host pointers, so all but two entry points are forwarded unchanged. */
#define VK_LIST(X) \
  X(VULKAN_1, vkCreateInstance, 3) \
  X(VULKAN_1, vkDestroyInstance, 2) \
  X(VULKAN_1, vkEnumeratePhysicalDevices, 3) \
  X(VULKAN_1, vkGetPhysicalDeviceProperties, 2) \
  X(VULKAN_1, vkGetPhysicalDeviceQueueFamilyProperties, 3) \
  X(VULKAN_1, vkGetPhysicalDeviceMemoryProperties, 2) \
  X(VULKAN_1, vkCreateDevice, 4) \
  X(VULKAN_1, vkDestroyDevice, 2) \
  X(VULKAN_1, vkGetDeviceQueue, 4) \
  X(VULKAN_1, vkDeviceWaitIdle, 1) \
  X(VULKAN_1, vkQueueWaitIdle, 1) \
  X(VULKAN_1, vkQueueSubmit, 4) \
  X(VULKAN_1, vkAllocateMemory, 4) \
  X(VULKAN_1, vkFreeMemory, 3) \
  X(VULKAN_1, vkMapMemory, 6) \
  X(VULKAN_1, vkUnmapMemory, 2) \
  X(VULKAN_1, vkCreateImage, 4) \
  X(VULKAN_1, vkDestroyImage, 3) \
  X(VULKAN_1, vkGetImageMemoryRequirements, 3) \
  X(VULKAN_1, vkBindImageMemory, 4) \
  X(VULKAN_1, vkCreateImageView, 4) \
  X(VULKAN_1, vkDestroyImageView, 3) \
  X(VULKAN_1, vkCreateBuffer, 4) \
  X(VULKAN_1, vkDestroyBuffer, 3) \
  X(VULKAN_1, vkGetBufferMemoryRequirements, 3) \
  X(VULKAN_1, vkBindBufferMemory, 4) \
  X(VULKAN_1, vkCreateRenderPass, 4) \
  X(VULKAN_1, vkDestroyRenderPass, 3) \
  X(VULKAN_1, vkCreateFramebuffer, 4) \
  X(VULKAN_1, vkDestroyFramebuffer, 3) \
  X(VULKAN_1, vkCreateShaderModule, 4) \
  X(VULKAN_1, vkDestroyShaderModule, 3) \
  X(VULKAN_1, vkCreatePipelineLayout, 4) \
  X(VULKAN_1, vkDestroyPipelineLayout, 3) \
  X(VULKAN_1, vkCreateGraphicsPipelines, 6) \
  X(VULKAN_1, vkDestroyPipeline, 3) \
  X(VULKAN_1, vkCreateCommandPool, 4) \
  X(VULKAN_1, vkDestroyCommandPool, 3) \
  X(VULKAN_1, vkAllocateCommandBuffers, 3) \
  X(VULKAN_1, vkBeginCommandBuffer, 2) \
  X(VULKAN_1, vkEndCommandBuffer, 1) \
  X(VULKAN_1, vkResetCommandBuffer, 2) \
  X(VULKAN_1, vkCmdBeginRenderPass, 3) \
  X(VULKAN_1, vkCmdEndRenderPass, 1) \
  X(VULKAN_1, vkCmdBindPipeline, 3) \
  X(VULKAN_1, vkCmdBindVertexBuffers, 5) \
  X(VULKAN_1, vkCmdDraw, 5) \
  X(VULKAN_1, vkCmdPipelineBarrier, 10) \
  X(VULKAN_1, vkCmdCopyImageToBuffer, 6) \
  X(VULKAN_1, vkCmdBlitImage, 8) \
  X(VULKAN_1, vkCmdClearColorImage, 6) \
  X(VULKAN_1, vkCreateSemaphore, 4) \
  X(VULKAN_1, vkDestroySemaphore, 3) \
  X(VULKAN_1, vkCreateWin32SurfaceKHR, 4) \
  X(VULKAN_1, vkDestroySurfaceKHR, 3) \
  X(VULKAN_1, vkGetPhysicalDeviceSurfaceSupportKHR, 4) \
  X(VULKAN_1, vkGetPhysicalDeviceSurfaceCapabilitiesKHR, 3) \
  X(VULKAN_1, vkGetPhysicalDeviceSurfaceFormatsKHR, 4) \
  X(VULKAN_1, vkCreateSwapchainKHR, 4) \
  X(VULKAN_1, vkDestroySwapchainKHR, 3) \
  X(VULKAN_1, vkGetSwapchainImagesKHR, 4) \
  X(VULKAN_1, vkAcquireNextImageKHR, 6) \
  X(VULKAN_1, vkQueuePresentKHR, 2)

#define W32_PARAMS_0 void
#define W32_PARAMS_1 uint64_t a0
#define W32_PARAMS_2 uint64_t a0, uint64_t a1
#define W32_PARAMS_3 uint64_t a0, uint64_t a1, uint64_t a2
#define W32_PARAMS_4 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3
#define W32_PARAMS_5 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4
#define W32_PARAMS_6 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5
#define W32_PARAMS_7 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6
#define W32_PARAMS_8 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7
#define W32_PARAMS_9 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8
#define W32_PARAMS_10 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9
#define W32_PARAMS_11 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10
#define W32_PARAMS_12 uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11
#define W32_ARGS_0
#define W32_ARGS_1 a0
#define W32_ARGS_2 a0, a1
#define W32_ARGS_3 a0, a1, a2
#define W32_ARGS_4 a0, a1, a2, a3
#define W32_ARGS_5 a0, a1, a2, a3, a4
#define W32_ARGS_6 a0, a1, a2, a3, a4, a5
#define W32_ARGS_7 a0, a1, a2, a3, a4, a5, a6
#define W32_ARGS_8 a0, a1, a2, a3, a4, a5, a6, a7
#define W32_ARGS_9 a0, a1, a2, a3, a4, a5, a6, a7, a8
#define W32_ARGS_10 a0, a1, a2, a3, a4, a5, a6, a7, a8, a9
#define W32_ARGS_11 a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10
#define W32_ARGS_12 a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11

#define W32_DECL(dll, name, n) uint64_t w32_##name(W32_PARAMS_##n);
W32_LIST(W32_DECL)

/* services each harness provides */
uint64_t w32_host_call(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
void w32_host_exit(uint32_t code) __attribute__((noreturn));
void w32_host_output(const void *data, size_t n);
void w32_host_thread_begin(void);
void w32_host_thread_end(void);
const char *w32_host_cmdline(void);
uint64_t w32_host_image_base(void);
/* native window for presentation (ANativeWindow* on Android), or NULL when there is none */
void *w32_host_window(void);
/* directory where files the guest creates are written */
const char *w32_host_file_dir(void);
#endif

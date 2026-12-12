/* Small, hardware-independent policy helpers for choosing the native Vulkan renderer. */
#ifndef RECOMP_VKR_POLICY_H
#define RECOMP_VKR_POLICY_H

#include <stdint.h>
#include <string.h>

#define RECOMP_VK_VENDOR_ID_SAMSUNG 0x144Du

/* The native renderer is known to show graphics corruption on the reported Xclipse device.
 * Keep Vulkan native available as an explicit choice, but default this GPU to the Mesa path. */
static inline int vkr_xclipse_default_fallback(uint32_t vendor_id,
                                               const char *device_name,
                                               int automatic_choice) {
  if (!automatic_choice) return 0;
  return vendor_id == RECOMP_VK_VENDOR_ID_SAMSUNG ||
         (device_name && strstr(device_name, "Xclipse") != 0);
}

#endif

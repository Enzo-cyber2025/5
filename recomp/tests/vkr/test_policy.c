#include <stdio.h>
#include "../../runtime/vkr_policy.h"

static int check(const char *name, int got, int want) {
  if (got == want) return 0;
  fprintf(stderr, "FAIL %s: got %d, wanted %d\n", name, got, want);
  return 1;
}

int main(void) {
  int failures = 0;
  failures += check("Samsung/Xclipse automatic default falls back",
                    vkr_xclipse_default_fallback(RECOMP_VK_VENDOR_ID_SAMSUNG, "Samsung Xclipse 940", 1), 1);
  failures += check("Samsung Vulkan vendor ID also detects the GPU",
                    vkr_xclipse_default_fallback(RECOMP_VK_VENDOR_ID_SAMSUNG, "Samsung GPU", 1), 1);
  failures += check("Xclipse name also detects the GPU",
                    vkr_xclipse_default_fallback(0x1234u, "Xclipse 940", 1), 1);
  failures += check("unrelated GPU keeps the native default",
                    vkr_xclipse_default_fallback(0x1234u, "Adreno (TM) 750", 1), 0);
  failures += check("explicit native choice remains available",
                    vkr_xclipse_default_fallback(RECOMP_VK_VENDOR_ID_SAMSUNG, "Xclipse 940", 0), 0);
  if (failures) return 1;
  puts("RESULT Xclipse Vulkan policy: 5 checks, 0 wrong");
  return 0;
}

/* Command-line harness: runs the recompiled program embedded in this binary and forwards its
 * console output to stdout, byte for byte. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "rt_host.h"

extern const unsigned char pe_blob[], pe_blob_end[];

static void out(void *ctx, const void *data, size_t n) {
  (void)ctx;
  const char *p = data;
  while (n) {
    ssize_t w = write(1, p, n);
    if (w <= 0) return;
    p += w; n -= (size_t)w;
  }
}

int main(int argc, char **argv) {
  (void)argc;
  if (getenv("RECOMP_FILE_DIR")) rt_host_file_dir = getenv("RECOMP_FILE_DIR");
  int code = rt_run(pe_blob, (size_t)(pe_blob_end - pe_blob), out, 0, argv[0]);
  return code & 0xFF;
}

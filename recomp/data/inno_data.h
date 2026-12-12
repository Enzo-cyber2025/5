/* Takes the game's data files straight out of the official demo installer, on the device.
 *
 * The installer is a plain zip whose entries are stored uncompressed: three Inno Setup "slices".
 * Inside the slices every game file is its own LZMA2 stream. Because nothing in the zip is
 * compressed twice, each data file sits at a fixed place of the zip, so it can be decoded
 * while the zip is still arriving (from a file or from the network) without keeping the zip.
 * Every file is checked against the SHA-1 the installer itself carries for it.
 */
#ifndef RECOMP_INNO_DATA_H
#define RECOMP_INNO_DATA_H
#include <stddef.h>
#include <stdint.h>

typedef struct InnoFile {
  char name[48];             /* file name in the game folder */
  int slice;                 /* slice the stream starts in (0-based) */
  uint64_t offset;           /* where in that slice (the 4 bytes "zlb\x1a" are there) */
  uint64_t csize;            /* compressed bytes after those 4 */
  uint64_t size;             /* size once unpacked */
  unsigned char sha1[20];    /* of the unpacked file */
} InnoFile;

typedef struct InnoLayout {
  uint64_t zip_size;
  int nslices;
  uint64_t slice_at[8], slice_size[8];   /* where each slice's bytes start in the zip; slice length */
  int nfiles;
  InnoFile files[24];
} InnoLayout;

/* The official ETS2 demo 1.40.4.8 installer (euro_truck_simulator_2_1.40.4.8_scs_esd.zip). */
extern const char inno_demo_layout_text[];
int inno_layout_parse(const char *text, InnoLayout *out);      /* 0 = ok */

/* Where the zip's bytes come from. read_at fills buf with n bytes from offset off and returns
 * n, or less on failure. Calls come in rising order of off, almost always contiguous. */
typedef struct InnoSrc {
  int64_t (*read_at)(void *ctx, uint64_t off, void *buf, size_t n);
  void *ctx;
} InnoSrc;

/* Called a few times per second: bytes of the zip consumed so far and in total (only the wanted
 * files count). Return nonzero to stop. */
typedef int (*InnoProgress)(void *ctx, const char *file, uint64_t done, uint64_t total);

uint64_t inno_total_bytes(const InnoLayout *l);
uint64_t inno_unpacked_bytes(const InnoLayout *l);
/* Unpacks every file of the layout that is not already complete in dest. Returns 0 when all
 * files are there and verified; otherwise a negative number and a message in err. */
int inno_extract(const InnoSrc *src, const InnoLayout *l, const char *dest, InnoProgress progress, void *pctx, char *err, size_t errcap);
/* While a big file is being unpacked its state is saved next to it now and then (256 MiB), so a
 * later call goes on from there instead of starting the file again. */
extern uint64_t inno_checkpoint_every;      /* unpacked bytes between saved states (default 256 MiB) */
/* 1 when dest already holds every file of the layout, complete and verified earlier. */
int inno_complete(const InnoLayout *l, const char *dest);
#endif

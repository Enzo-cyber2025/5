/*
 * kcore_scan - inspect /proc/kcore (root only) on the API 25 emulator kernel.
 *
 * Modes:
 *   kcore_scan <needle> [-lo HEX] [-hi HEX]   scan PT_LOAD segments for a byte string
 *   kcore_scan -r <HEXADDR> <len>             hexdump <len> bytes at a virtual address
 *   kcore_scan -m                             print the PT_LOAD segment table
 *
 * Used only by the root reconnaissance step to learn the fixed symbol addresses
 * of the emulator kernel build (3.10.0+ #257); the exploit itself never uses root.
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fd = -1;
static Elf64_Ehdr eh;
static Elf64_Phdr *ph = NULL;

static int load_headers(const char *path)
{
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "open %s: %s\n", path, strerror(errno));
        return -1;
    }
    if (pread(fd, &eh, sizeof(eh), 0) != (ssize_t)sizeof(eh)) {
        fprintf(stderr, "read ehdr failed\n");
        return -1;
    }
    if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS64) {
        fprintf(stderr, "not an ELF64 file\n");
        return -1;
    }
    ph = calloc(eh.e_phnum, sizeof(*ph));
    if (!ph)
        return -1;
    if (pread(fd, ph, eh.e_phnum * sizeof(*ph), eh.e_phoff) !=
        (ssize_t)(eh.e_phnum * sizeof(*ph))) {
        fprintf(stderr, "read phdrs failed\n");
        return -1;
    }
    return 0;
}

static ssize_t kread(uint64_t vaddr, void *buf, size_t len)
{
    int i;
    for (i = 0; i < eh.e_phnum; i++) {
        uint64_t start, end;
        if (ph[i].p_type != PT_LOAD)
            continue;
        start = ph[i].p_vaddr;
        end = start + ph[i].p_memsz;
        if (vaddr < start || vaddr >= end)
            continue;
        if (vaddr + len > end)
            len = (size_t)(end - vaddr);
        if (len == 0)
            return 0;
        off_t off = (off_t)(ph[i].p_offset + (vaddr - start));
        return pread(fd, buf, len, off);
    }
    return -1;
}

static void dump_segments(void)
{
    int i;
    printf("phnum=%d\n", eh.e_phnum);
    for (i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD)
            continue;
        printf("%d: vaddr=%016llx memsz=%lld off=%lld\n", i,
               (unsigned long long)ph[i].p_vaddr,
               (long long)ph[i].p_memsz,
               (long long)ph[i].p_offset);
    }
}

static uint64_t parse_hex(const char *s)
{
    return strtoull(s, NULL, 16);
}

static void action_read(uint64_t addr, size_t len)
{
    unsigned char buf[4096];
    size_t done = 0;
    while (done < len) {
        size_t n = len - done;
        ssize_t r;
        if (n > sizeof(buf))
            n = sizeof(buf);
        r = kread(addr + done, buf, n);
        if (r <= 0) {
            printf("%016llx: <unreadable>\n", (unsigned long long)(addr + done));
            return;
        }
        printf("%016llx:", (unsigned long long)(addr + done));
        for (ssize_t j = 0; j < r; j++)
            printf(" %02x", buf[j]);
        printf("\n");
        done += (size_t)r;
    }
}

static int action_scan(const char *needle, uint64_t lo, uint64_t hi)
{
    size_t nlen = strlen(needle);
    int i;
    int found = 0;
    if (nlen == 0) {
        fprintf(stderr, "empty needle\n");
        return 1;
    }
    for (i = 0; i < eh.e_phnum; i++) {
        uint64_t start, end, pos;
        if (ph[i].p_type != PT_LOAD)
            continue;
        start = ph[i].p_vaddr;
        end = start + ph[i].p_memsz;
        if (end <= lo || start >= hi)
            continue;
        if (start < lo)
            start = lo;
        if (end > hi)
            end = hi;
        pos = start;
        while (pos + nlen <= end) {
            unsigned char *buf;
            size_t chunk = 1u << 20;
            ssize_t r;
            if (chunk > end - pos)
                chunk = (size_t)(end - pos);
            buf = malloc(chunk + nlen);
            if (!buf)
                return 1;
            r = kread(pos, buf, chunk);
            if (r <= 0) {
                free(buf);
                pos += 4096;
                continue;
            }
            for (ssize_t k = 0; k + (ssize_t)nlen <= r; k++) {
                if (memcmp(buf + k, needle, nlen) == 0) {
                    printf("hit %016llx\n", (unsigned long long)(pos + (uint64_t)k));
                    found++;
                }
            }
            free(buf);
            if ((size_t)r < chunk)
                pos += (uint64_t)r + 4096;
            else
                pos += chunk - (nlen - 1);
        }
    }
    printf("found=%d\n", found);
    return 0;
}

int main(int argc, char **argv)
{
    const char *path = "/proc/kcore";
    if (argc < 2) {
        fprintf(stderr, "usage: %s [-m | -r HEXADDR LEN | NEEDLE [-lo HEX] [-hi HEX]]\n", argv[0]);
        return 2;
    }
    if (load_headers(path) != 0)
        return 1;
    if (strcmp(argv[1], "-m") == 0) {
        dump_segments();
        return 0;
    }
    if (strcmp(argv[1], "-r") == 0) {
        if (argc < 4)
            return 2;
        action_read(parse_hex(argv[2]), (size_t)strtoull(argv[3], NULL, 0));
        return 0;
    }
    {
        const char *needle = argv[1];
        uint64_t lo = 0, hi = ~0ULL;
        int a;
        for (a = 2; a + 1 < argc; a += 2) {
            if (strcmp(argv[a], "-lo") == 0)
                lo = parse_hex(argv[a + 1]);
            else if (strcmp(argv[a], "-hi") == 0)
                hi = parse_hex(argv[a + 1]);
        }
        return action_scan(needle, lo, hi);
    }
}

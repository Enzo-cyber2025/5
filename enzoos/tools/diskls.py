#!/usr/bin/env python3
# diskls.py <img> [caminho] — lista o conteúdo de um disco ENZFS
import sys, struct

BLOCK = 4096
INODE_SZ = 64

f = open(sys.argv[1], "rb")
sb = f.read(BLOCK)
assert sb[:8] == b"ENZFS1.0", "nao é ENZFS"
nblocks = struct.unpack_from("<I", sb, 12)[0]
bm_block = struct.unpack_from("<I", sb, 16)[0]
itable = struct.unpack_from("<I", sb, 20)[0]
data_blk = struct.unpack_from("<I", sb, 24)[0]
n_inodes = struct.unpack_from("<I", sb, 28)[0]
print("img=%s blocos=%d (%.1f GB) data_blk=%d n_inodes=%d"
      % (sys.argv[1], nblocks, nblocks * BLOCK / 2**30, data_blk, n_inodes))
bm_bytes = (nblocks + 7) // 8
bm_bytes = (bm_bytes * 8 + BLOCK - 1) // BLOCK * BLOCK
f.seek(bm_block * BLOCK)
bm = f.read(bm_bytes)
used = sum(bin(x).count("1") for x in bm)
print("blocos usados=%d (%.1f MB) livres=%d" % (used, used * BLOCK / 2**20, nblocks - used))


def inode(n):
    f.seek(itable * BLOCK + n * INODE_SZ)
    return f.read(INODE_SZ)


def dirents(ino):
    raw = inode(ino)
    blocks = struct.unpack_from("<13I", raw, 8)
    out = []
    for b in blocks:
        if not b:
            continue
        f.seek(b * BLOCK)
        blk = f.read(BLOCK)
        for off in range(0, BLOCK, 32):
            nm = blk[off:off + 24].split(b"\0")[0].decode("latin1")
            cino = struct.unpack_from("<I", blk, off + 24)[0]
            if nm and cino:
                craw = inode(cino)
                cflags, csize = struct.unpack_from("<II", craw, 0)
                out.append((nm, cino, cflags, csize))
    return out


def walk(path, ino, depth):
    ents = dirents(ino)
    print("%s%s: %d entradas" % ("  " * depth, path or "/", len(ents)))
    for nm, cino, cflags, csize in ents:
        if cflags == 2:
            print("%s  DIR  %-28s %8d B" % ("  " * depth, nm, csize))
            if depth < 2:
                walk(path + "/" + nm, cino, depth + 1)
        else:
            print("%s  arq  %-28s %8d B" % ("  " * depth, nm, csize))


if len(sys.argv) > 2:
    # caminho específico
    ino = 0
    for part in [x for x in sys.argv[2].split("/") if x]:
        for nm, ci, cf, cs in dirents(ino):
            if nm.upper() == part.upper():
                ino = ci
                break
        else:
            print("não achou:", part)
            sys.exit(1)
    walk(sys.argv[2], ino, 0)
else:
    walk("", 0, 0)

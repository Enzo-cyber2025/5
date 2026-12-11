#!/usr/bin/env python3
# mkbigdisk.py — cria e popula discos ENZFS grandes (6 GB) p/ o EnzoOS.
#
# Formato ENZFS (kernel/enzfs.inc):
#   superbloco no bloco 0:  +0 "ENZFS1.0"  +12 nblocks  +16 bm_block
#                           +20 itable_block  +24 data_blk  +28 n_inodes
#                           +32 swap_lba(q, setores 512 B)  +40 swap_slots
#   inode (64 B): flags dd (1=arq, 2=dir), size dd, blocks[13] dd, ctime dd
#   dirent (32 B): name[24], ino dd, rsv dd
#   raiz = inode 0. Bitmap: 1 bit por bloco. Inode N no byte N*64 da tabela.
#
# Comandos:
#   init   <img> [nbytes]              cria volume vazio
#   copy   <img> <origem.img>          copia todo o conteúdo de outro ENZFS
#   addsrc <img> <REPO> <tarball> [limite_blocos]
#                                      extrai fontes p/ FONTES/REPO_NN (1200
#                                      arquivos por diretório + licença + índice)
#   addfile <img> <dir> <nome> <local> adiciona/substitui arquivo local
#   report <img>                       uso de blocos/inodes
import os, sys, struct, tarfile, time

BLOCK = 4096
INODE_SZ = 64
MAX_FILE = 13 * BLOCK                    # 53248
DIRENTS_PER_BLOCK = BLOCK // 32          # 128
MAX_DIRENTS = 13 * DIRENTS_PER_BLOCK     # 1664
NINODES = 1048576                        # tabela de 64 MB (cabe 1M arquivos)
SB_SZ = 512

__doc__ = __doc__


def normkey(p):
    p = "/" + "/".join(x for x in p.split("/") if x)
    return p


class Enz:
    def __init__(self, path, create=False, nblocks=None):
        self.path = path
        if create:
            self.f = open(path, "wb+r" if False else "w+b")
            self.nblocks = nblocks
            self._create()
        else:
            self.f = open(path, "r+b")
            sb = self.read_block(0)[:SB_SZ]
            assert sb[:8] == b"ENZFS1.0", "nao é ENZFS: " + path
            self.nblocks = struct.unpack_from("<I", sb, 12)[0]
            self.bm_block = struct.unpack_from("<I", sb, 16)[0]
            self.itable_block = struct.unpack_from("<I", sb, 20)[0]
            self.data_blk = struct.unpack_from("<I", sb, 24)[0]
            self.n_inodes = struct.unpack_from("<I", sb, 28)[0]
            self._load_state()

    # ---------------- criação ----------------
    def _create(self):
        # bitmap: 1 bit por bloco (igual ao mkfs original do disco 1 GB)
        bm_bytes = (self.nblocks + 7) // 8
        bm_blocks = (bm_bytes + BLOCK - 1) // BLOCK
        self.bm_block = 1
        self.itable_block = 1 + bm_blocks
        self.data_blk = self.itable_block + (NINODES * INODE_SZ + BLOCK - 1) // BLOCK
        self.n_inodes = NINODES
        # reserva p/ o kernel alocar em runtime: e_balloc/e_free_ino só enxergam
        # os primeiros 32768 blocos / 2048 inodes (cache RAM do mount)
        self.next_ino = 2048 if NINODES > 4096 else 1
        self.next_block = 32768 if self.nblocks > 40000 else self.data_blk
        # bitmap vazio
        self.f.seek(self.bm_block * BLOCK)
        self.f.write(b"\x00" * (bm_blocks * BLOCK))
        # tabela de inodes zerada + raiz (ino 0, dir sem blocos)
        itab_sz = (NINODES * INODE_SZ + BLOCK - 1) // BLOCK
        self.f.seek(self.itable_block * BLOCK)
        self.f.write(b"\x00" * (itab_sz * BLOCK))
        root = bytearray(INODE_SZ)
        struct.pack_into("<II", root, 0, 2, 0)         # dir, size 0
        self.f.seek(self.itable_block * BLOCK)
        self.f.write(bytes(root))
        # superbloco
        sb = bytearray(BLOCK)
        sb[0:8] = b"ENZFS1.0"
        struct.pack_into("<I", sb, 12, self.nblocks)
        struct.pack_into("<I", sb, 16, self.bm_block)
        struct.pack_into("<I", sb, 20, self.itable_block)
        struct.pack_into("<I", sb, 24, self.data_blk)
        struct.pack_into("<I", sb, 28, self.n_inodes)
        struct.pack_into("<Q", sb, 32, self.nblocks * 8)  # swap_lba (setor)
        struct.pack_into("<I", sb, 40, 2048)              # swap_slots
        self.f.seek(0)
        self.f.write(bytes(sb))
        self.f.flush()
        # caches
        self.inode_cache = {}
        self.inode_sec = {}
        self.inode_sec_dirty = set()
        self.dirs = {}
        self._bm_load()
        for b in range(self.data_blk):
            self._bm_set(b)

    def _load_state(self):
        # caches vazios; varre inodes p/ next_ino/next_block usados
        self.inode_cache = {}
        self.inode_sec = {}
        self.inode_sec_dirty = set()
        self.dirs = {}
        self._bm_load()
        self.next_ino = 1
        self.next_block = self.data_blk
        for n in range(self.n_inodes):
            raw = self.read_inode(n)
            flags, size = struct.unpack_from("<II", raw, 0)
            if flags == 0:
                continue
            if n >= self.next_ino:
                self.next_ino = n + 1
            blocks = struct.unpack_from("<13I", raw, 8)
            for b in blocks:
                if b:
                    if b + 1 > self.next_block:
                        self.next_block = b + 1
        # preserva a zona de runtime (blocos/inos baixos livres p/ o kernel)
        if self.nblocks > 40000 and self.next_block < 32768:
            self.next_block = 32768
        if self.n_inodes > 4096 and self.next_ino < 2048:
            self.next_ino = 2048

    # ---------------- blocos ----------------
    def read_block(self, b):
        self.f.seek(b * BLOCK)
        return bytearray(self.f.read(BLOCK))

    def write_block(self, b, data):
        self.f.seek(b * BLOCK)
        self.f.write(data)

    # ---------------- bitmap ----------------
    def _bm_load(self):
        nb = ((self.nblocks + 7) // 8 + BLOCK - 1) // BLOCK
        self.f.seek(self.bm_block * BLOCK)
        self.bm = bytearray(self.f.read(nb * BLOCK))

    def _bm_set(self, b):
        self.bm[b >> 3] |= (1 << (b & 7))

    def used_blocks(self):
        return sum(bin(x).count("1") for x in self.bm)

    # ---------------- inodes ----------------
    def read_inode(self, n):
        raw = self.inode_cache.get(n)
        if raw is not None:
            return raw
        sec = n * INODE_SZ // 512
        off = (n * INODE_SZ) % 512
        buf = self.inode_sec.get(sec)
        if buf is None:
            self.f.seek(self.itable_block * BLOCK + sec * 512)
            buf = bytearray(self.f.read(512))
            self.inode_sec[sec] = buf
        raw = bytearray(buf[off:off + INODE_SZ])
        self.inode_cache[n] = raw
        return raw

    def _write_inode_raw(self, n, raw):
        self.inode_cache[n] = bytearray(raw)
        sec = n * INODE_SZ // 512
        off = (n * INODE_SZ) % 512
        buf = self.inode_sec.get(sec)
        if buf is None:
            self.f.seek(self.itable_block * BLOCK + sec * 512)
            buf = bytearray(self.f.read(512))
            self.inode_sec[sec] = buf
        buf[off:off + INODE_SZ] = raw
        self.inode_sec_dirty.add(sec)

    def _mkino(self, flags, size, blocks):
        raw = bytearray(INODE_SZ)
        struct.pack_into("<II", raw, 0, flags, size)
        for i, b in enumerate(blocks):
            struct.pack_into("<I", raw, 8 + 4 * i, b)
        return bytes(raw)

    # ---------------- diretórios ----------------
    def _dir_blocks(self, dirkey):
        bufs = self.dirs.get(dirkey)
        if bufs is not None:
            return bufs
        ino = self.path_ino(dirkey)
        raw = self.read_inode(ino)
        blocks = struct.unpack_from("<13I", raw, 8)
        bufs = []
        for b in blocks:
            if b:
                bufs.append(self.read_block(b))
        self.dirs[dirkey] = bufs
        return bufs

    def _find_in_dir(self, dirino, dirkey, name):
        nb = name.encode()[:24]
        bufs = self._dir_blocks(dirkey)
        for buf in bufs:
            for off in range(0, BLOCK, 32):
                if buf[off:off + 24].split(b"\0")[0] == nb.split(b"\0")[0] and \
                   struct.unpack_from("<I", buf, off + 24)[0] != 0:
                    return struct.unpack_from("<I", buf, off + 24)[0]
        return None

    def _append_dirent(self, dirino, dirkey, name, ino):
        bufs = self._dir_blocks(dirkey)
        nb = name.encode()[:24]
        for buf in bufs:
            for off in range(0, BLOCK, 32):
                if struct.unpack_from("<I", buf, off + 24)[0] == 0:
                    buf[off:off + 24] = nb.ljust(24, b"\0")
                    struct.pack_into("<I", buf, off + 24, ino)
                    return
        if len(bufs) >= 13:
            raise RuntimeError("diretório cheio (13 blocos): " + dirkey)
        blk = self._alloc(1)[0]
        buf = bytearray(BLOCK)
        buf[0:24] = nb.ljust(24, b"\0")
        struct.pack_into("<I", buf, 24, ino)
        bufs.append(buf)
        raw = self.read_inode(dirino)
        struct.pack_into("<I", raw, 8 + 4 * (len(bufs) - 1), blk)
        self._write_inode_raw(dirino, bytes(raw))

    def mkdir(self, dirpath):
        dirpath = normkey(dirpath)
        if self.path_ino(dirpath) is not None:
            return self.path_ino(dirpath)
        parent, _, name = dirpath.rpartition("/")
        parent = normkey(parent)
        pino = self.path_ino(parent)
        if pino is None:
            self.mkdir(parent)
            pino = self.path_ino(parent)
        ino = self.next_ino
        self.next_ino += 1
        self._write_inode_raw(ino, self._mkino(2, 0, []))
        self._append_dirent(pino, parent, name, ino)
        return ino

    def path_ino(self, path):
        path = normkey(path)
        if path == "/":
            return 0
        ino = 0
        cur = ""
        for part in [x for x in path.split("/") if x]:
            cur = normkey(cur + "/" + part)
            nxt = self._find_in_dir(ino, normkey(cur.rpartition("/")[0]) or "/", part)
            if nxt is None:
                return None
            ino = nxt
        return ino

    # ---------------- alocação ----------------
    def _alloc(self, n):
        if self.next_block + n > self.nblocks:
            raise RuntimeError("disco cheio")
        b0 = self.next_block
        for b in range(b0, b0 + n):
            self._bm_set(b)
        self.next_block += n
        return list(range(b0, b0 + n))

    # ---------------- arquivos ----------------
    def add_file(self, dirpath, name, data, flags=1):
        assert len(data) <= MAX_FILE, "arquivo grande demais: use split"
        name = name[:23]
        dirkey = normkey(dirpath)
        dino = self.path_ino(dirkey)
        if dino is None:
            raise RuntimeError("diretório inexistente: " + dirkey)
        old = self._find_in_dir(dino, dirkey, name)
        n = (len(data) + BLOCK - 1) // BLOCK
        blocks = self._alloc(n) if n else []
        if old is not None:
            ino = old
        else:
            ino = self.next_ino
            self.next_ino += 1
            self._append_dirent(dino, dirkey, name, ino)
        self._write_inode_raw(ino, self._mkino(1, len(data), blocks))
        if n:
            pad = data + b"\0" * (n * BLOCK - len(data))
            self.f.seek(blocks[0] * BLOCK)
            self.f.write(pad)
        return ino

    def read_file(self, ino):
        raw = self.read_inode(ino)
        flags, size = struct.unpack_from("<II", raw, 0)
        if flags != 1:
            return None
        blocks = struct.unpack_from("<13I", raw, 8)
        out = bytearray()
        for b in blocks:
            if not b or len(out) >= size:
                break
            blk = self.read_block(b)
            out += blk[:min(BLOCK, size - len(out))]
        return bytes(out[:size])

    # ---------------- persistência ----------------
    def flush(self):
        for sec in self.inode_sec_dirty:
            self.f.seek(self.itable_block * BLOCK + sec * 512)
            self.f.write(bytes(self.inode_sec[sec]))
        self.inode_sec_dirty = set()
        for key, bufs in self.dirs.items():
            if not bufs:
                continue
            ino = self.path_ino(key)
            raw = self.read_inode(ino)
            blocks = struct.unpack_from("<13I", raw, 8)
            for i, buf in enumerate(bufs):
                self.write_block(blocks[i], bytes(buf))
        self.f.seek(self.bm_block * BLOCK)
        self.f.write(bytes(self.bm))
        self.f.flush()


# ---------------- cópia inteira ----------------
def do_copy(enz, src_path):
    src = Enz(src_path)
    n = 0
    def walk(dirkey, sino):
        nonlocal n
        raw = src.read_inode(sino)
        blocks = struct.unpack_from("<13I", raw, 8)
        for b in blocks:
            if not b:
                continue
            blk = src.read_block(b)
            for off in range(0, BLOCK, 32):
                nm = blk[off:off + 24].split(b"\0")[0].decode("latin1")
                cino = struct.unpack_from("<I", blk, off + 24)[0]
                if not nm or not cino:
                    continue
                craw = src.read_inode(cino)
                cflags, csize = struct.unpack_from("<II", craw, 0)
                if cflags == 2:
                    enz.mkdir(dirkey + "/" + nm)
                    walk(dirkey + "/" + nm, cino)
                elif cflags == 1:
                    data = src.read_file(cino)
                    enz.add_file(dirkey, nm, data)
                    n += 1
    walk("/", 0)
    enz.flush()
    print("copy: %d arquivos de %s" % (n, src_path))
    return n


# ---------------- fontes ----------------
def sanitize(s, n):
    out = []
    for ch in s:
        c = ch.upper() if ch.isalnum() else "_"
        out.append(c)
    r = "".join(out)[:n]
    return r or "_"


def do_addsrc(enz, repo, tar_path, max_shard=1200, limit_blocks=None):
    t0 = time.time()
    repo = repo.upper()[:10]
    nfiles = 0
    nbytes = 0
    idx = 0
    shard_n = 0
    in_shard = 0
    license_done = False
    index_lines = []
    shard_dir = "FONTES/%s_%02d" % (repo, shard_n)
    enz.mkdir(shard_dir)
    tf = tarfile.open(tar_path, "r:gz")
    limited = False
    for m in tf:
        if limit_blocks and enz.next_block > limit_blocks:
            limited = True
            break
        if not m.isfile() or m.size == 0:
            continue
        base = os.path.basename(m.name)
        # licença do projeto
        if not license_done and base.upper().startswith(("LICENSE", "COPYING", "LICENCE", "NOTICE")):
            data = tf.extractfile(m).read(MAX_FILE)
            enz.add_file(shard_dir, "00000_LICENCA", data)
            license_done = True
            continue
        if in_shard >= max_shard:
            _write_index(enz, shard_dir, index_lines)
            shard_n += 1
            in_shard = 0
            index_lines = []
            shard_dir = "FONTES/%s_%02d" % (repo, shard_n)
            enz.mkdir(shard_dir)
        idx += 1
        f = tf.extractfile(m)
        part = 0
        while True:
            data = f.read(MAX_FILE)
            if not data:
                break
            part += 1
            if m.size > MAX_FILE:
                suffix = ".P%d" % part
                nm = "%05d_%s%s" % (idx, sanitize(base, 23 - 6 - len(suffix)), suffix)
            else:
                nm = "%05d_%s" % (idx, sanitize(base, 17))
            enz.add_file(shard_dir, nm, data)
            nfiles += 1
            nbytes += len(data)
            in_shard += 1              # conta PARTES: arquivo grande = vários dirents
        index_lines.append("%05d|%s" % (idx, m.name))
    if index_lines:
        _write_index(enz, shard_dir, index_lines)
    enz.flush()
    print("addsrc %-10s: %6d arquivos %8.1f MB (%s) em %.1fs%s"
          % (repo, nfiles, nbytes / 2**20, os.path.basename(tar_path),
             time.time() - t0, " (LIMITE)" if limited else ""))
    return nfiles, nbytes, limited


def _write_index(enz, shard_dir, lines):
    data = ("\n".join(lines)).encode()
    if not data:
        return
    if len(data) <= MAX_FILE:
        enz.add_file(shard_dir, "00000_INDEX", data)
    else:
        part = 1
        for i in range(0, len(data), MAX_FILE):
            enz.add_file(shard_dir, "00000_INDEX.P%d" % part, data[i:i + MAX_FILE])
            part += 1


# ---------------- CLI ----------------
def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "init":
        out = sys.argv[2]
        nbytes = int(sys.argv[3]) if len(sys.argv) > 3 else 6 * 2**30
        enz = Enz(out, create=True, nblocks=nbytes // BLOCK)
        enz.flush()
        print("init: %s — %d blocos (%.2f GB), %d inodes"
              % (out, enz.nblocks, enz.nblocks * BLOCK / 2**30, enz.n_inodes))
    elif cmd == "copy":
        img, frm = sys.argv[2], sys.argv[3]
        enz = Enz(img)
        do_copy(enz, frm)
    elif cmd == "addsrc":
        img, repo, tar_path = sys.argv[2], sys.argv[3], sys.argv[4]
        limit = int(sys.argv[5]) if len(sys.argv) > 5 else None
        enz = Enz(img)
        do_addsrc(enz, repo, tar_path, limit_blocks=limit)
    elif cmd == "report":
        enz = Enz(sys.argv[2])
        ub = enz.used_blocks()
        print("report: %d/%d blocos usados (%.2f GB), next_ino=%d, next_block=%d"
              % (ub, enz.nblocks, ub * BLOCK / 2**30, enz.next_ino, enz.next_block))
    elif cmd == "addfile":
        img, dirpath, name, local = sys.argv[2:6]
        enz = Enz(img)
        data = open(local, "rb").read()
        assert len(data) <= MAX_FILE
        enz.add_file(dirpath, name, data)
        enz.flush()
        print("addfile: %s/%s (%d B)" % (dirpath, name, len(data)))
    else:
        print(__doc__)


if __name__ == "__main__":
    main()

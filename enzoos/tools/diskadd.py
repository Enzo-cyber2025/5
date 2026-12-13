#!/usr/bin/env python3
# =============================================================================
#  EnzoOS — tools/diskadd.py: adiciona arquivos a uma imagem ENZFS EXISTENTE
#
#  Não reconstrói o disco: aloca inodes/blocos livres via bitmap e acrescenta
#  dirents no diretório destino. Preserva todo o conteúdo atual.
#
#  Uso: python3 tools/diskadd.py disk.img DESTINO/ arquivo1 [arquivo2 ...]
#       DESTINO/ = caminho do diretório no disco (ex.: APPS)
# =============================================================================
import struct
import sys

BLOCK = 4096


class Disk:
    def __init__(self, path):
        self.f = open(path, "r+b")
        sb = self.read_block(0)
        assert sb[0:8] == b"ENZFS1.0", "não é ENZFS"
        self.bitmap_blk = struct.unpack_from("<I", sb, 16)[0]
        self.inode_blk = struct.unpack_from("<I", sb, 20)[0]
        self.data_blk = struct.unpack_from("<I", sb, 24)[0]
        self.n_inodes = struct.unpack_from("<I", sb, 28)[0]
        self.nblocks = struct.unpack_from("<I", sb, 12)[0]
        self.bitmap = bytearray(self.read_block(self.bitmap_blk))
        # bitmap pode ter vários blocos
        nb = (self.nblocks + 8 * BLOCK - 1) // (8 * BLOCK)
        self.bitmap = bytearray()
        for b in range(self.bitmap_blk, self.bitmap_blk + nb):
            self.bitmap += self.read_block(b)

    def read_block(self, b):
        self.f.seek(b * BLOCK)
        return self.f.read(BLOCK)

    def write_block(self, b, data):
        self.f.seek(b * BLOCK)
        self.f.write(data)

    # ---- bitmap ----
    def bit(self, b):
        return (self.bitmap[b >> 3] >> (b & 7)) & 1

    def set_bit(self, b):
        self.bitmap[b >> 3] |= 1 << (b & 7)

    def alloc_block(self):
        for b in range(self.data_blk, self.nblocks):
            if not self.bit(b):
                self.set_bit(b)
                return b
        raise RuntimeError("disco cheio")

    # ---- inodes ----
    def read_inode(self, i):
        tbl = self.inode_blk * BLOCK
        self.f.seek(tbl + i * 64)
        return bytearray(self.f.read(64))

    def write_inode(self, i, raw):
        tbl = self.inode_blk * BLOCK
        self.f.seek(tbl + i * 64)
        self.f.write(raw)

    def alloc_inode(self):
        for i in range(1, self.n_inodes):
            raw = self.read_inode(i)
            if raw[0:4] == b"\0\0\0\0":
                return i
        raise RuntimeError("sem inodes livres")

    # ---- diretórios ----
    def find_dir(self, path):
        """caminho 'APPS' -> ino (varre a raiz)"""
        ino = 0
        raw = self.read_inode(0)
        flags, size = struct.unpack_from("<II", raw, 0)
        blocks = struct.unpack_from("<13I", raw, 8)
        for part in path.strip("/").split("/"):
            found = None
            for b in blocks:
                if b == 0:
                    break
                data = self.read_block(b)
                for off in range(0, BLOCK, 32):
                    name = data[off:off + 24].split(b"\0")[0].decode(errors="replace")
                    eino = struct.unpack_from("<I", data, off + 24)[0]
                    if name == part and eino:
                        found = eino
                        break
                if found:
                    break
            assert found, "diretório %s não encontrado" % part
            ino = found
            raw = self.read_inode(ino)
            blocks = struct.unpack_from("<13I", raw, 8)
        return ino

    def add_dirent(self, dirino, name, ino):
        raw = self.read_inode(dirino)
        blocks = struct.unpack_from("<13I", raw, 8)
        for b in blocks:
            if b == 0:
                break
            data = bytearray(self.read_block(b))
            for off in range(0, BLOCK, 32):
                eino = struct.unpack_from("<I", data, off + 24)[0]
                ename = data[off:off + 24].split(b"\0")[0]
                if eino == 0 or (ename == name.encode()[:24]):
                    data[off:off + 24] = name.encode()[:24].ljust(24, b"\0")
                    struct.pack_into("<I", data, off + 24, ino)
                    struct.pack_into("<I", data, off + 28, 0)
                    self.write_block(b, data)
                    return
        # sem slot livre nos blocos existentes: aloca novo bloco p/ dir
        nb = self.alloc_block()
        for i in range(13):
            if blocks[i] == 0:
                struct.pack_into("<I", raw, 8 + 4 * i, nb)
                self.write_inode(dirino, raw)
                data = bytearray(BLOCK)
                data[0:24] = name.encode()[:24].ljust(24, b"\0")
                struct.pack_into("<I", data, 24, ino)
                self.write_block(nb, data)
                return
        raise RuntimeError("diretório cheio (13 blocos)")

    # ---- arquivos ----
    def find_in_dir(self, dirino, name):
        raw = self.read_inode(dirino)
        blocks = struct.unpack_from("<13I", raw, 8)
        for b in blocks:
            if b == 0:
                break
            data = self.read_block(b)
            for off in range(0, BLOCK, 32):
                ename = data[off:off + 24].split(b"\0")[0]
                eino = struct.unpack_from("<I", data, off + 24)[0]
                if eino and ename == name.encode()[:24]:
                    return eino
        return None

    def free_file_blocks(self, raw):
        blocks = struct.unpack_from("<13I", raw, 8)
        for b in blocks:
            if b:
                self.bitmap[b >> 3] &= ~(1 << (b & 7))

    def add_file(self, dirino, name, content):
        # já existe? atualiza o conteúdo do mesmo inode
        old = self.find_in_dir(dirino, name.upper())
        if old is not None:
            raw = self.read_inode(old)
            self.free_file_blocks(raw)
            struct.pack_into("<I", raw, 4, len(content))
            for i in range(13):
                struct.pack_into("<I", raw, 8 + 4 * i, 0)
            n = (len(content) + BLOCK - 1) // BLOCK
            assert n <= 13, "arquivo grande demais (13 blocos max)"
            for i in range(n):
                b = self.alloc_block()
                struct.pack_into("<I", raw, 8 + 4 * i, b)
                self.write_block(b, content[i * BLOCK:(i + 1) * BLOCK].ljust(BLOCK, b"\0"))
            self.write_inode(old, raw)
            return old
        ino = self.alloc_inode()
        raw = bytearray(64)
        struct.pack_into("<I", raw, 0, 1)                 # flags = arquivo
        struct.pack_into("<I", raw, 4, len(content))      # size
        n = (len(content) + BLOCK - 1) // BLOCK
        assert n <= 13, "arquivo grande demais (13 blocos max)"
        for i in range(n):
            b = self.alloc_block()
            struct.pack_into("<I", raw, 8 + 4 * i, b)
            self.write_block(b, content[i * BLOCK:(i + 1) * BLOCK].ljust(BLOCK, b"\0"))
        self.write_inode(ino, raw)
        self.add_dirent(dirino, name, ino)
        return ino

    def flush_bitmap(self):
        nb = len(self.bitmap) // BLOCK
        for i in range(nb):
            self.write_block(self.bitmap_blk + i,
                             self.bitmap[i * BLOCK:(i + 1) * BLOCK])


def main():
    img, dest, files = sys.argv[1], sys.argv[2], sys.argv[3:]
    d = Disk(img)
    dirino = d.find_dir(dest)
    for path in files:
        name = path.split("/")[-1].upper()
        content = open(path, "rb").read()
        ino = d.add_file(dirino, name, content)
        print("diskadd: /%s/%s <- %d B (ino %d)" % (dest, name, len(content), ino))
    d.flush_bitmap()
    d.f.close()
    print("ok")


if __name__ == "__main__":
    main()

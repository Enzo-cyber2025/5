"""Minimal PE32+ (x86-64) reader for the static recompiler."""
import struct


class Section:
    __slots__ = ("name", "va", "vsize", "raw_off", "raw_size", "flags")

    def __init__(self, name, va, vsize, raw_off, raw_size, flags):
        self.name, self.va, self.vsize = name, va, vsize
        self.raw_off, self.raw_size, self.flags = raw_off, raw_size, flags

    @property
    def executable(self):
        return bool(self.flags & 0x20000000)

    @property
    def writable(self):
        return bool(self.flags & 0x80000000)


class PE:
    def __init__(self, data):
        self.data = data
        if data[:2] != b"MZ":
            raise ValueError("not an MZ file")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("no PE signature")
        machine, nsec, self.timestamp, _, _, opt_size, self.characteristics = struct.unpack_from("<HHIIIHH", data, pe + 4)
        if machine != 0x8664:
            raise ValueError("only x86-64 PE images are supported (machine=%#x)" % machine)
        opt = pe + 24
        if struct.unpack_from("<H", data, opt)[0] != 0x20B:
            raise ValueError("not PE32+")
        self.entry_rva = struct.unpack_from("<I", data, opt + 16)[0]
        self.image_base = struct.unpack_from("<Q", data, opt + 24)[0]
        self.size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
        self.size_of_headers = struct.unpack_from("<I", data, opt + 60)[0]
        ndirs = struct.unpack_from("<I", data, opt + 108)[0]
        self.dirs = [struct.unpack_from("<II", data, opt + 112 + 8 * i) for i in range(min(ndirs, 16))]
        while len(self.dirs) < 16:
            self.dirs.append((0, 0))
        self.sections = []
        so = opt + opt_size
        for i in range(nsec):
            name = data[so:so + 8].rstrip(b"\0").decode("latin1")
            vsize, va, raw_size, raw_off = struct.unpack_from("<IIII", data, so + 8)
            flags = struct.unpack_from("<I", data, so + 36)[0]
            self.sections.append(Section(name, va, vsize, raw_off, raw_size, flags))
            so += 40
        self.entry = self.image_base + self.entry_rva if self.entry_rva else 0
        # flat image view (rva-indexed) for convenient reads
        img = bytearray(self.size_of_image)
        img[:self.size_of_headers] = data[:self.size_of_headers]
        for s in self.sections:
            n = min(s.raw_size, s.vsize) if s.vsize else s.raw_size
            img[s.va:s.va + n] = data[s.raw_off:s.raw_off + n]
        self.image = bytes(img)
        self._parse_imports()
        self._parse_pdata()
        self._parse_exports()
        self._parse_relocs()
        self._parse_tls()

    # -- helpers
    def rva_section(self, rva):
        for s in self.sections:
            if s.va <= rva < s.va + max(s.vsize, s.raw_size):
                return s
        return None

    def is_code(self, va):
        s = self.rva_section(va - self.image_base)
        return s is not None and s.executable

    def in_image(self, va):
        return self.image_base <= va < self.image_base + self.size_of_image

    def u32(self, rva):
        return struct.unpack_from("<I", self.image, rva)[0]

    def s32(self, rva):
        return struct.unpack_from("<i", self.image, rva)[0]

    def u64(self, rva):
        return struct.unpack_from("<Q", self.image, rva)[0]

    def cstr(self, rva):
        e = self.image.index(b"\0", rva)
        return self.image[rva:e].decode("latin1")

    # -- directories
    def _parse_imports(self):
        self.imports = []          # (dll, name, iat_va)
        self.iat = {}              # iat_va -> index into imports
        rva, size = self.dirs[1]
        if not rva:
            return
        while True:
            ilt, _, _, name_rva, iat = struct.unpack_from("<IIIII", self.image, rva)
            if not name_rva and not iat:
                break
            dll = self.cstr(name_rva)
            look = ilt or iat
            i = 0
            while True:
                ent = self.u64(look + 8 * i)
                if not ent:
                    break
                if ent >> 63:
                    name = "ord%d" % (ent & 0xFFFF)
                else:
                    name = self.cstr((ent & 0x7FFFFFFF) + 2)
                va = self.image_base + iat + 8 * i
                self.iat[va] = len(self.imports)
                self.imports.append((dll, name, va))
                i += 1
            rva += 20

    def _parse_pdata(self):
        self.pdata = []            # (begin_va, end_va, chained)
        rva, size = self.dirs[3]
        if not rva:
            return
        for off in range(rva, rva + size - 11, 12):
            b, e, u = struct.unpack_from("<III", self.image, off)
            if not b and not e:
                continue
            chained = False
            if 0 < u < self.size_of_image:
                flags = self.image[u] >> 3
                chained = bool(flags & 4)
            self.pdata.append((self.image_base + b, self.image_base + e, chained))
        self.pdata.sort()

    def _parse_exports(self):
        self.exports = {}          # name -> va
        rva, size = self.dirs[0]
        if not rva:
            return
        nfun, nname, afun, aname, aord = struct.unpack_from("<IIIII", self.image, rva + 20)
        for i in range(nname):
            name = self.cstr(self.u32(aname + 4 * i))
            ordi = struct.unpack_from("<H", self.image, aord + 2 * i)[0]
            f = self.u32(afun + 4 * ordi)
            if rva <= f < rva + size:
                continue           # forwarder
            self.exports[name] = self.image_base + f

    def _parse_relocs(self):
        self.reloc_targets = []    # VAs of 64-bit slots that hold absolute addresses
        rva, size = self.dirs[5]
        if not rva:
            return
        off, end = rva, rva + size
        while off + 8 <= end:
            page, bsz = struct.unpack_from("<II", self.image, off)
            if bsz < 8:
                break
            for i in range((bsz - 8) // 2):
                ent = struct.unpack_from("<H", self.image, off + 8 + 2 * i)[0]
                if ent >> 12 == 10:
                    self.reloc_targets.append(self.image_base + page + (ent & 0xFFF))
            off += bsz

    def _parse_tls(self):
        self.tls_callbacks = []
        rva, size = self.dirs[9]
        if not rva:
            return
        cb = self.u64(rva + 24)
        if cb and self.in_image(cb):
            o = cb - self.image_base
            while True:
                v = self.u64(o)
                if not v:
                    break
                self.tls_callbacks.append(v)
                o += 8

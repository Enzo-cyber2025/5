#!/usr/bin/env python3
"""isoextract.py — extrai todos os arquivos da imagem CEFS dentro da ISO.

Uso: python3 tools/isoextract.py enzos.iso pasta_destino
"""
import struct
import sys
import os

SECT = 2048
IMG_LBA = 21


def main():
    iso, outdir = sys.argv[1], sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    d = open(iso, "rb").read()
    img = d[IMG_LBA * SECT:]
    cefs = img[0x2000:]
    assert cefs[0:4] == b"CEFS", "sem CEFS no +0x2000 da imagem"
    n = struct.unpack_from("<H", cefs, 6)[0]
    data_start = struct.unpack_from("<I", cefs, 8)[0]
    for i in range(n):
        ent = cefs[16 + 32 * i: 16 + 32 * (i + 1)]
        name = ent[0:20].split(b"\0")[0].decode()
        off, size, _ = struct.unpack_from("<III", ent, 20)
        data = cefs[data_start + off: data_start + off + size]
        with open(os.path.join(outdir, name), "wb") as f:
            f.write(data)
        print("%-16s %7d B" % (name, size))
    print("== %d arquivos extraídos para %s" % (n, outdir))


if __name__ == "__main__":
    main()

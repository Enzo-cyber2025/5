#!/usr/bin/env python3
"""Verify the structure and ZIP alignment of an Onda Reversa APK.

This is a host-side structural check, not a substitute for apksigner or an
Android device test. It uses only Python's standard library.
"""

from __future__ import annotations

import hashlib
import struct
import sys
import zipfile
from pathlib import Path


REQUIRED = {
    "AndroidManifest.xml",
    "resources.arsc",
    "classes.dex",
    "assets/invert.comp.spv",
    "lib/arm64-v8a/libwave_processor.so",
    "lib/arm64-v8a/libc++_shared.so",
}
JNI_EXPORTS = (
    "Java_com_enzo_reversewave_WaveProcessor_nativeCreate",
    "Java_com_enzo_reversewave_WaveProcessor_nativeProcess",
    "Java_com_enzo_reversewave_WaveProcessor_nativeDestroy",
    "Java_com_enzo_reversewave_WaveProcessor_nativeBackend",
    "Java_com_enzo_reversewave_WaveProcessor_nativeDetail",
)


def local_data_offset(stream, info: zipfile.ZipInfo) -> int:
    stream.seek(info.header_offset)
    header = stream.read(30)
    if len(header) != 30 or header[:4] != b"PK\x03\x04":
        raise ValueError(f"invalid local header for {info.filename}")
    name_length, extra_length = struct.unpack_from("<HH", header, 26)
    return info.header_offset + 30 + name_length + extra_length


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} path/to/Onda-Reversa.apk", file=sys.stderr)
        return 2
    apk = Path(sys.argv[1])
    raw = apk.read_bytes()
    errors: list[str] = []
    print(f"APK: {apk}")
    print(f"size: {len(raw)} bytes")
    print(f"sha256: {hashlib.sha256(raw).hexdigest()}")

    with apk.open("rb") as stream, zipfile.ZipFile(apk) as archive:
        bad_entry = archive.testzip()
        if bad_entry is not None:
            errors.append(f"ZIP CRC failure: {bad_entry}")
        names = set(archive.namelist())
        missing = sorted(REQUIRED - names)
        if missing:
            errors.append(f"missing entries: {', '.join(missing)}")

        print(f"ZIP entries: {len(archive.infolist())}; CRC test: {'PASS' if bad_entry is None else 'FAIL'}")
        for info in archive.infolist():
            if info.is_dir():
                continue
            offset = local_data_offset(stream, info)
            if info.compress_type == zipfile.ZIP_STORED:
                print(
                    f"STORED {info.filename}: data_offset={offset}, "
                    f"mod4={offset % 4}, mod16384={offset % 16384}"
                )
                if offset % 4:
                    errors.append(f"stored entry is not 4-byte aligned: {info.filename}")
            if info.filename.endswith(".so"):
                if info.compress_type != zipfile.ZIP_STORED:
                    errors.append(f"native library is compressed: {info.filename}")
                if offset % 16384:
                    errors.append(f"native library is not 16-KiB aligned: {info.filename}")

        dex = archive.read("classes.dex") if "classes.dex" in names else b""
        if dex and not dex.startswith(b"dex\n"):
            errors.append("classes.dex has no DEX magic")
        shader = archive.read("assets/invert.comp.spv") if "assets/invert.comp.spv" in names else b""
        if shader and shader[:4] != b"\x03\x02\x23\x07":
            errors.append("SPIR-V asset has an invalid magic")

        elf_count = 0
        for name in sorted(n for n in REQUIRED if n.endswith(".so") and n in names):
            data = archive.read(name)
            if data[:4] != b"\x7fELF" or len(data) < 20 or data[4] != 2:
                errors.append(f"not an ELF64 library: {name}")
            elif struct.unpack_from("<H", data, 18)[0] != 183:
                errors.append(f"not an AArch64 library: {name}")
            else:
                elf_count += 1
        processor = archive.read("lib/arm64-v8a/libwave_processor.so") if "lib/arm64-v8a/libwave_processor.so" in names else b""
        present_exports = 0
        for symbol in JNI_EXPORTS:
            if symbol.encode() in processor:
                present_exports += 1
            else:
                errors.append(f"JNI symbol name missing: {symbol}")
        print(f"DEX magic: {dex[:8]!r}; SPIR-V bytes: {len(shader)}")
        print(f"AArch64 ELF libraries: {elf_count}; JNI export names present: {present_exports}")

    if errors:
        print("APK structural verification: FAIL", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        return 1
    print("APK structural verification: PASS")
    print("Note: cryptographic signature verification requires apksigner; device testing requires Android.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Verify full SCS archives extracted from the cached official installer.

The repository manifest lists SHA-256 and length for each release asset. base.scs is
represented as six 1-GiB pieces there; this verifier checks those same byte ranges directly
in the extracted full base.scs, without making extra 6-GiB copies on disk.

Usage: verify_full_data.py <data_list.txt> <directory containing the six full .scs files>
"""
from __future__ import annotations

import hashlib
import re
import sys
from pathlib import Path

CHUNK = 8 << 20
EXPECTED_FILES = {
    "base.scs",
    "base_cfg.scs",
    "core.scs",
    "def.scs",
    "effect.scs",
    "locale.scs",
}
EXPECTED_BASE_SIZE = 6_143_823_061
EXPECTED_BASE_SHA256 = "f0e0f89490acc6699500755875b38062c2d1da6c24faf600485142470810f774"


def fail(message: str) -> "NoReturn":
    raise SystemExit(message)


def parse_manifest(path: Path) -> dict[str, list[tuple[int, str, int, str]]]:
    groups: dict[str, list[tuple[int, str, int, str]]] = {}
    assets: set[str] = set()
    for line_no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        fields = line.split()
        if len(fields) != 4:
            fail(f"manifest line {line_no}: expected SHA256, size, asset, logical name")
        sha, size_text, asset, logical = fields
        if not re.fullmatch(r"[0-9a-fA-F]{64}", sha):
            fail(f"manifest line {line_no}: invalid SHA-256")
        try:
            size = int(size_text)
        except ValueError:
            fail(f"manifest line {line_no}: invalid size")
        if size < 0 or Path(asset).name != asset or Path(logical).name != logical:
            fail(f"manifest line {line_no}: invalid size or unsafe file name")
        if asset in assets:
            fail(f"manifest line {line_no}: duplicate asset {asset}")
        assets.add(asset)

        if logical == "base.scs":
            match = re.fullmatch(r"base\.scs\.piece(\d{3})", asset)
            if not match:
                fail(f"manifest line {line_no}: malformed base.scs piece name {asset}")
            index = int(match.group(1))
        else:
            if asset != logical or logical == "base.scs":
                fail(f"manifest line {line_no}: unexpected mapping {asset} -> {logical}")
            index = 0
        groups.setdefault(logical, []).append((index, sha.lower(), size, asset))

    if set(groups) != EXPECTED_FILES:
        fail(f"manifest logical files differ: found {sorted(groups)}")
    base = sorted(groups["base.scs"])
    if [item[0] for item in base] != list(range(len(base))) or not base:
        fail(f"base.scs pieces have gaps or duplicates: {[item[0] for item in base]}")
    for name in EXPECTED_FILES - {"base.scs"}:
        if len(groups[name]) != 1:
            fail(f"expected exactly one manifest entry for {name}")
    return groups


def update_range(stream, length: int, *hashers: "hashlib._Hash") -> None:
    left = length
    while left:
        block = stream.read(min(CHUNK, left))
        if not block:
            fail(f"truncated base.scs while reading a manifest piece ({left} bytes missing)")
        for hasher in hashers:
            hasher.update(block)
        left -= len(block)


def digest_file(path: Path) -> tuple[int, str]:
    size = 0
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while block := stream.read(CHUNK):
            size += len(block)
            digest.update(block)
    return size, digest.hexdigest()


def verify(manifest: Path, data_dir: Path) -> int:
    groups = parse_manifest(manifest)
    actual = {item.name for item in data_dir.iterdir() if item.is_file()}
    if actual != EXPECTED_FILES:
        fail(f"data directory must contain exactly the six SCS archives; found {sorted(actual)}")

    total_bytes = 0
    base_path = data_dir / "base.scs"
    expected_base_size = sum(size for _, _, size, _ in groups["base.scs"])
    actual_base_size = base_path.stat().st_size
    if actual_base_size != expected_base_size:
        fail(f"base.scs size is {actual_base_size}; expected {expected_base_size}")

    whole = hashlib.sha256()
    with base_path.open("rb") as stream:
        for index, expected_sha, expected_size, asset in sorted(groups["base.scs"]):
            piece = hashlib.sha256()
            update_range(stream, expected_size, piece, whole)
            got = piece.hexdigest()
            if got != expected_sha:
                fail(f"{asset}: SHA-256 {got}; expected {expected_sha}")
            print(f"verified {asset}: {expected_size} bytes, sha256 {got}", flush=True)
            total_bytes += expected_size
        if stream.read(1):
            fail("base.scs contains unmanifested trailing bytes")
    whole_sha = whole.hexdigest()
    if expected_base_size == EXPECTED_BASE_SIZE and whole_sha != EXPECTED_BASE_SHA256:
        fail(f"base.scs whole-file SHA-256 {whole_sha}; expected {EXPECTED_BASE_SHA256}")
    print(f"verified base.scs whole file: {expected_base_size} bytes, sha256 {whole_sha}", flush=True)

    for name in sorted(EXPECTED_FILES - {"base.scs"}):
        _, expected_sha, expected_size, _ = groups[name][0]
        path = data_dir / name
        size, got = digest_file(path)
        if size != expected_size or got != expected_sha:
            fail(f"{name}: found {size} bytes, sha256 {got}; expected {expected_size} bytes, {expected_sha}")
        print(f"verified {name}: {size} bytes, sha256 {got}", flush=True)
        total_bytes += size

    print(f"RESULT verified data set: {len(EXPECTED_FILES)} logical files, {total_bytes} bytes")
    return 0


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    return verify(Path(sys.argv[1]), Path(sys.argv[2]))


if __name__ == "__main__":
    raise SystemExit(main())

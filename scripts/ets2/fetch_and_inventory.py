#!/usr/bin/env python3
"""Download the game archive from the private Hugging Face dataset and inventory it.

Runs only inside GitHub Actions. The archive and everything extracted from it stay
in WORK (outside the checkout); only bounded metadata is written to REPORT.
Nothing from the game itself is ever written to the repository.
"""
import hashlib
import json
import os
import re
import subprocess
import sys
import time
import zipfile
from collections import Counter, defaultdict
from pathlib import Path

HF_REPO = os.environ.get("HF_REPO", "enzo123456789/sla1")
HF_REPO_TYPE = os.environ.get("HF_REPO_TYPE", "dataset")
HF_FILE = os.environ.get("HF_FILE", "Euro Truck Simulator 2 Opti.zip")
WORK = Path(os.environ.get("WORK", "/mnt/ets2"))
REPORT = Path(os.environ.get("REPORT", "ci-results/ets2-port")) / "inspect"

MAX_LISTING_LINES = 4000
PE_EXT = {".exe", ".dll"}
TEXT_EXT = {".txt", ".cfg", ".ini", ".json", ".sii", ".xml", ".log", ".nfo", ".bat", ".cmd", ".vdf", ".acf"}
TEXT_MAX = 256 * 1024


def human(n):
    for unit in ("B", "KiB", "MiB", "GiB"):
        if n < 1024 or unit == "GiB":
            return f"{n:.1f} {unit}" if unit != "B" else f"{n} B"
        n /= 1024


def sha256_file(path, limit=None):
    h = hashlib.sha256()
    done = 0
    with open(path, "rb") as fh:
        while True:
            chunk = fh.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
            done += len(chunk)
            if limit and done >= limit:
                break
    return h.hexdigest()


def download():
    token = os.environ.get("HF_TOKEN")
    if not token:
        raise SystemExit("HF_TOKEN is not available to this workflow run")
    from huggingface_hub import hf_hub_download

    WORK.mkdir(parents=True, exist_ok=True)
    started = time.time()
    local = hf_hub_download(
        repo_id=HF_REPO,
        repo_type=HF_REPO_TYPE,
        filename=HF_FILE,
        token=token,
        local_dir=str(WORK / "dl"),
    )
    return Path(local), time.time() - started


def pe_quick(path):
    """Minimal PE header read used only to classify extracted binaries."""
    out = {"is_pe": False}
    try:
        with open(path, "rb") as fh:
            head = fh.read(4096)
        if head[:2] != b"MZ":
            return out
        off = int.from_bytes(head[0x3C:0x40], "little")
        if head[off:off + 4] != b"PE\0\0":
            return out
        machine = int.from_bytes(head[off + 4:off + 6], "little")
        nsect = int.from_bytes(head[off + 6:off + 8], "little")
        tds = int.from_bytes(head[off + 8:off + 12], "little")
        chars = int.from_bytes(head[off + 22:off + 24], "little")
        magic = int.from_bytes(head[off + 24:off + 26], "little")
        subsystem = int.from_bytes(head[off + 24 + 68:off + 24 + 70], "little")
        out.update(
            is_pe=True,
            machine={0x8664: "x86_64", 0x14C: "x86", 0xAA64: "arm64", 0x1C4: "armv7"}.get(machine, hex(machine)),
            bits=64 if magic == 0x20B else 32,
            sections=nsect,
            link_time_utc=time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(tds)) if tds else None,
            is_dll=bool(chars & 0x2000),
            subsystem={2: "gui", 3: "console"}.get(subsystem, subsystem),
        )
    except Exception as exc:  # classification only, never fatal
        out["error"] = f"{type(exc).__name__}: {exc}"
    return out


def version_strings(path, max_bytes=256 * 1024 * 1024):
    """Read VS_VERSIONINFO string values by scanning for their UTF-16LE keys."""
    wanted = ["ProductName", "ProductVersion", "FileVersion", "FileDescription", "CompanyName",
              "OriginalFilename", "InternalName", "LegalCopyright"]
    found = {}
    try:
        data = Path(path).read_bytes()[:max_bytes]
    except Exception:
        return found
    for key in wanted:
        needle = (key + "\0").encode("utf-16le")
        pos = data.find(needle)
        if pos < 0:
            continue
        start = pos + len(needle)
        while start % 4:
            start += 1
        end = data.find(b"\0\0\0", start)
        if end < 0 or end - start > 512:
            continue
        if (end - start) % 2:
            end += 1
        try:
            val = data[start:end].decode("utf-16le").strip("\0").strip()
        except Exception:
            continue
        if val and all(31 < ord(c) < 0xFFFF for c in val):
            found[key] = val[:160]
    return found


def main():
    REPORT.mkdir(parents=True, exist_ok=True)
    result = {"hf_repo": HF_REPO, "hf_repo_type": HF_REPO_TYPE, "hf_file": HF_FILE}

    archive, seconds = download()
    size = archive.stat().st_size
    result["archive"] = {
        "bytes": size,
        "human": human(size),
        "download_seconds": round(seconds, 1),
        "sha256": sha256_file(archive),
    }
    print(f"downloaded {human(size)} in {seconds:.0f}s", flush=True)

    entries = []
    methods = Counter()
    encrypted = 0
    with zipfile.ZipFile(archive) as zf:
        for info in zf.infolist():
            methods[info.compress_type] += 1
            if info.flag_bits & 0x1:
                encrypted += 1
            entries.append((info.filename, info.file_size, info.compress_size, info.is_dir(), info.date_time))

    files = [e for e in entries if not e[3]]
    total_unc = sum(e[1] for e in files)
    ext_count = Counter()
    ext_bytes = Counter()
    top = defaultdict(lambda: [0, 0])
    for name, fsize, _csize, _d, _dt in files:
        ext = Path(name).suffix.lower() or "(none)"
        ext_count[ext] += 1
        ext_bytes[ext] += fsize
        parts = name.split("/")
        key = "/".join(parts[:2]) if len(parts) > 2 else (parts[0] if len(parts) > 1 else "(root)")
        top[key][0] += 1
        top[key][1] += fsize

    newest = max((e[4] for e in files), default=None)
    oldest = min((e[4] for e in files), default=None)
    method_names = {0: "stored", 8: "deflate", 9: "deflate64", 12: "bzip2", 14: "lzma", 93: "zstd", 99: "aes"}
    result["zip"] = {
        "entries": len(entries),
        "files": len(files),
        "uncompressed_bytes": total_unc,
        "uncompressed_human": human(total_unc),
        "encrypted_entries": encrypted,
        "compression_methods": {method_names.get(k, str(k)): v for k, v in methods.items()},
        "newest_entry": "%04d-%02d-%02d" % newest[:3] if newest else None,
        "oldest_entry": "%04d-%02d-%02d" % oldest[:3] if oldest else None,
        "by_extension": [
            {"ext": ext, "files": ext_count[ext], "bytes": ext_bytes[ext], "human": human(ext_bytes[ext])}
            for ext, _ in ext_bytes.most_common(40)
        ],
        "by_top_dir": sorted(
            ({"dir": k, "files": v[0], "bytes": v[1], "human": human(v[1])} for k, v in top.items()),
            key=lambda r: -r["bytes"],
        )[:60],
    }

    listing = sorted(files, key=lambda e: e[0].lower())
    with open(REPORT / "zip-listing.txt", "w", encoding="utf-8") as fh:
        fh.write(f"# {len(files)} files, {human(total_unc)} uncompressed (names and sizes only)\n")
        for name, fsize, _c, _d, _dt in listing[:MAX_LISTING_LINES]:
            fh.write(f"{fsize:>14}  {name}\n")
        if len(listing) > MAX_LISTING_LINES:
            fh.write(f"# ... {len(listing) - MAX_LISTING_LINES} more entries omitted\n")

    # Extract only executables and small text files; data archives stay in the zip.
    xdir = WORK / "x"
    xdir.mkdir(parents=True, exist_ok=True)
    want = []
    for name, fsize, _c, _d, _dt in files:
        ext = Path(name).suffix.lower()
        if ext in PE_EXT or (ext in TEXT_EXT and fsize <= TEXT_MAX):
            want.append(name)
    extracted, failed = [], []
    with zipfile.ZipFile(archive) as zf:
        for name in want:
            try:
                zf.extract(name, xdir)
                extracted.append(name)
            except Exception as exc:
                failed.append({"name": name, "error": f"{type(exc).__name__}: {exc}"[:200]})
    if failed and len(failed) == len(want):
        # e.g. deflate64: fall back to 7z for the same selection
        lst = WORK / "want.lst"
        lst.write_text("\n".join(want) + "\n", encoding="utf-8")
        proc = subprocess.run(["7z", "x", "-y", f"-o{xdir}", str(archive), f"@{lst}"],
                              capture_output=True, text=True)
        result["extract_fallback_7z_exit"] = proc.returncode
        extracted = [n for n in want if (xdir / n).is_file()]
        failed = [f for f in failed if not (xdir / f["name"]).is_file()]
    result["extracted"] = {"selected": len(want), "ok": len(extracted), "failed": failed[:20]}

    binaries = []
    for name in extracted:
        if Path(name).suffix.lower() not in PE_EXT:
            continue
        path = xdir / name
        row = {"path": name, "bytes": path.stat().st_size, "sha256": sha256_file(path)}
        row.update(pe_quick(path))
        vs = version_strings(path)
        if vs:
            row["version_info"] = vs
        binaries.append(row)
    binaries.sort(key=lambda r: -r["bytes"])
    result["binaries"] = binaries

    lower = {n.lower(): n for n, *_ in files}
    def has(pattern):
        rx = re.compile(pattern)
        return sorted(orig for low, orig in lower.items() if rx.search(low))[:25]

    result["markers"] = {
        "windows_x64_game_exe": has(r"(^|/)bin/win_x64/eurotrucks2\.exe$"),
        "windows_x86_game_exe": has(r"(^|/)bin/win_x86/eurotrucks2\.exe$"),
        "linux_native_binary": has(r"(^|/)bin/linux_x(64|86)/"),
        "macos_native_binary": has(r"(^|/)bin/mac(os)?(_x64)?/|\.app/contents/macos/"),
        "scs_archives": has(r"\.scs$"),
        "steam_api": has(r"steam_api(64)?\.dll$"),
        "steam_emulator_or_loader_files": has(
            r"(steam_emu\.ini|steam_api(64)?\.(ini|cdx)|cream_api|goldberg|smartsteam|ali213|codex|"
            r"3dmgame|\.nfo$|steam_settings/|onlinefix|unsteam)"),
        "installer_or_redist": has(r"(vcredist|vc_redist|dxsetup|directx|dotnet|unins\d+\.exe|setup\.exe)"),
        "d3d_compilers": has(r"d3dcompiler_\d+\.dll$|d3dx\d+_\d+\.dll$"),
        "audio_libs": has(r"(fmod|openal|bass|xaudio)[^/]*\.dll$"),
    }

    # Main executables for REA, biggest first, written to a file for the next step.
    mains = [b for b in binaries if b.get("is_pe") and not b.get("is_dll")]
    targets = [str(xdir / b["path"]) for b in mains[:4]]
    dll_targets = [str(xdir / b["path"]) for b in binaries if b.get("is_dll")][:6]
    (WORK / "rea-targets.txt").write_text("\n".join(targets + dll_targets) + "\n", encoding="utf-8")
    result["rea_targets"] = [str(Path(t).relative_to(xdir)) for t in targets + dll_targets]

    (REPORT / "inventory.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n",
                                           encoding="utf-8")
    print(json.dumps({k: result[k] for k in ("archive", "extracted")}, indent=2))
    print("binaries:", len(binaries), "rea targets:", len(targets) + len(dll_targets))


if __name__ == "__main__":
    try:
        main()
    except SystemExit:
        raise
    except Exception as exc:
        REPORT.mkdir(parents=True, exist_ok=True)
        (REPORT / "inventory-error.txt").write_text(f"{type(exc).__name__}: {exc}\n", encoding="utf-8")
        raise

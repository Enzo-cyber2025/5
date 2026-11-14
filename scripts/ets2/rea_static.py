#!/usr/bin/env python3
"""Run REA's execution-free PE inspections on the extracted binaries and summarise them.

Full REA Evidence stays in WORK. REPORT only receives a bounded summary: headers,
imported DLL names with counts, API families, hardening flags and entropy figures.
"""
import json
import os
import subprocess
import sys
from collections import OrderedDict
from pathlib import Path

WORK = Path(os.environ.get("WORK", "/mnt/ets2"))
REPORT = Path(os.environ.get("REPORT", "ci-results/ets2-port")) / "inspect"
REA = os.environ.get("REA_BIN", "rea")
XDIR = WORK / "x"
EVID = WORK / "rea-evidence"

COMMANDS = [
    "inspect-artifact",
    "inspect-pe-imports",
    "inspect-pe-load-config",
    "inspect-pe-resources",
    "inspect-pe-certificates",
    "inspect-binary-hardening",
    "inspect-byte-entropy",
    "inspect-native-exports",
]

# DLL name -> what depending on it means for a port
API_FAMILIES = OrderedDict([
    ("d3d9.dll", "Direct3D 9"), ("d3d10.dll", "Direct3D 10"), ("d3d10_1.dll", "Direct3D 10.1"),
    ("d3d11.dll", "Direct3D 11"), ("d3d12.dll", "Direct3D 12"), ("dxgi.dll", "DXGI"),
    ("opengl32.dll", "OpenGL (WGL)"), ("glu32.dll", "OpenGL (GLU)"), ("vulkan-1.dll", "Vulkan"),
    ("d3dcompiler_47.dll", "HLSL compiler"), ("d3dcompiler_43.dll", "HLSL compiler"),
    ("dinput8.dll", "DirectInput 8"), ("xinput1_3.dll", "XInput"), ("xinput1_4.dll", "XInput"),
    ("xinput9_1_0.dll", "XInput"), ("hid.dll", "raw HID"), ("setupapi.dll", "device enumeration"),
    ("dsound.dll", "DirectSound"), ("xaudio2_7.dll", "XAudio2"), ("xaudio2_9.dll", "XAudio2"),
    ("openal32.dll", "OpenAL"), ("fmod.dll", "FMOD"), ("fmodstudio.dll", "FMOD Studio"),
    ("winmm.dll", "WinMM (timers/joystick/audio)"), ("mmdevapi.dll", "WASAPI"),
    ("steam_api64.dll", "Steamworks"), ("steam_api.dll", "Steamworks"),
    ("ws2_32.dll", "Winsock"), ("wsock32.dll", "Winsock"), ("wininet.dll", "WinINet"),
    ("winhttp.dll", "WinHTTP"), ("crypt32.dll", "CryptoAPI"), ("bcrypt.dll", "CNG"),
    ("user32.dll", "Win32 windowing"), ("gdi32.dll", "GDI"), ("shell32.dll", "Shell"),
    ("ole32.dll", "COM"), ("oleaut32.dll", "COM automation"), ("advapi32.dll", "registry/security"),
    ("kernel32.dll", "Win32 base"), ("ntdll.dll", "NT native"), ("dbghelp.dll", "crash dumps"),
    ("imm32.dll", "IME"), ("version.dll", "version info"), ("psapi.dll", "process info"),
    ("iphlpapi.dll", "IP helper"), ("shlwapi.dll", "shell utils"), ("comdlg32.dll", "common dialogs"),
    ("msvcp140.dll", "MSVC C++ runtime"), ("vcruntime140.dll", "MSVC runtime"),
    ("msvcr120.dll", "MSVC 2013 runtime"), ("msvcp120.dll", "MSVC 2013 runtime"),
    ("msvcr110.dll", "MSVC 2012 runtime"), ("msvcr100.dll", "MSVC 2010 runtime"),
    ("msvcr90.dll", "MSVC 2008 runtime"), ("msvcrt.dll", "system C runtime"),
])


def run(cmd, target, out_path):
    args = [REA, cmd, target, "--format", "json"]
    if cmd in ("inspect-pe-imports", "inspect-pe-load-config", "inspect-pe-resources",
               "inspect-pe-certificates", "inspect-native-exports"):
        # the default 64 MiB file allowance is too small for some game executables
        args += ["--max-file-bytes", str(512 * 1024 * 1024)]
    proc = subprocess.run(args, capture_output=True, text=True, timeout=900)
    if proc.returncode != 0 and "--max-file-bytes" in args:
        # option name differs or is unsupported for this command: retry with defaults
        retry = subprocess.run(args[:-2], capture_output=True, text=True, timeout=900)
        if retry.returncode == 0:
            proc = retry
    out_path.write_text(proc.stdout, encoding="utf-8")
    err = (proc.stderr or "").strip()
    return proc.returncode, err[-600:]


def load(path):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except Exception:
        return None


def norm(doc):
    if isinstance(doc, dict):
        return doc.get("normalized_result") or doc
    return {}


def error_of(doc):
    if isinstance(doc, dict) and "code" in doc and "message" in doc:
        return {"code": doc.get("code"), "message": str(doc.get("message"))[:300]}
    return None


def summarise(target, results):
    out = {}

    imp = norm(results.get("inspect-pe-imports"))
    if imp.get("imports") is not None:
        dlls = []
        families = OrderedDict()
        for item in imp.get("imports", []):
            name = str(item.get("name", ""))
            funcs = item.get("functions") or []
            dlls.append({"dll": name, "functions": len(funcs)})
            fam = API_FAMILIES.get(name.lower())
            if fam:
                families[fam] = families.get(fam, 0) + len(funcs)
        delay = [{"dll": str(i.get("name", "")), "functions": len(i.get("functions") or [])}
                 for i in imp.get("delay_imports", []) or []]
        for item in delay:
            fam = API_FAMILIES.get(item["dll"].lower())
            if fam:
                families[fam + " (delay-load)"] = item["functions"]
        out["imports"] = {
            "format": imp.get("format"),
            "architecture": imp.get("architecture"),
            "bits": imp.get("bits"),
            "dll_count": len(dlls),
            "function_count": sum(d["functions"] for d in dlls),
            "dlls": dlls[:120],
            "delay_load_dlls": delay[:60],
            "api_families": families,
            "imphash_md5": (imp.get("imphash") or {}).get("md5"),
        }
        # the graphics entry points actually imported, by name only
        gfx = {}
        for item in imp.get("imports", []):
            low = str(item.get("name", "")).lower()
            if low in ("d3d9.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll", "opengl32.dll", "vulkan-1.dll",
                       "dinput8.dll", "dsound.dll", "openal32.dll", "xinput1_3.dll", "xinput1_4.dll",
                       "xinput9_1_0.dll", "steam_api64.dll", "steam_api.dll"):
                names = [f.get("name") or f"ord{f.get('ordinal')}" for f in (item.get("functions") or [])]
                gfx[item.get("name")] = names[:80]
        out["imports"]["key_imports"] = gfx

    hard = norm(results.get("inspect-binary-hardening"))
    images = hard.get("images") or []
    if images:
        img = images[0]
        out["hardening"] = {
            "architecture": img.get("architecture"),
            "bits": img.get("bits"),
            "rows": {r.get("property"): r.get("state") for r in img.get("rows", [])},
        }

    ent = norm(results.get("inspect-byte-entropy"))
    if ent.get("file_entropy") is not None:
        blocks = ent.get("blocks") or []
        high = (ent.get("thresholds") or {}).get("high", 7.2)
        high_blocks = sum(1 for b in blocks if b.get("entropy", 0) >= high)
        out["entropy"] = {
            "file_entropy": ent.get("file_entropy"),
            "block_size": ent.get("block_size"),
            "blocks": len(blocks),
            "high_entropy_blocks": high_blocks,
            "high_entropy_fraction": round(high_blocks / len(blocks), 4) if blocks else None,
            "high_entropy_runs": [
                {"offset": r.get("offset"), "length": r.get("length")} for r in (ent.get("runs") or [])[:12]
            ],
        }

    cfg = norm(results.get("inspect-pe-load-config"))
    if cfg:
        tls = cfg.get("tls")
        out["load_config"] = {
            "has_tls_directory": tls is not None,
            "tls_callbacks": len((tls or {}).get("callbacks") or []) if isinstance(tls, dict) else 0,
            "has_load_config": cfg.get("load_config") is not None,
        }

    res = norm(results.get("inspect-pe-resources"))
    if res.get("resources") is not None:
        kinds = {}
        for r in res.get("resources", []):
            t = r.get("type") or {}
            key = str(t.get("id") if t.get("kind") == "id" else t.get("name"))
            kinds[key] = kinds.get(key, 0) + 1
        out["resources"] = {"count": len(res.get("resources", [])), "by_type": kinds}

    cert = norm(results.get("inspect-pe-certificates"))
    if cert:
        certs = cert.get("certificates") or cert.get("entries") or []
        subjects = []
        for c in certs[:6]:
            for key in ("subject", "signer", "signer_subject"):
                if c.get(key):
                    subjects.append(str(c.get(key))[:200])
        out["authenticode"] = {"entries": len(certs), "subjects": subjects[:6]}

    exp = norm(results.get("inspect-native-exports"))
    if exp:
        exports = exp.get("exports") or []
        out["exports"] = {"count": len(exports),
                          "sample": [str(e.get("name")) for e in exports[:25] if e.get("name")]}
    return out


def sections(path):
    """Section table read directly from the file; complements REA's reports."""
    rows = []
    try:
        with open(path, "rb") as fh:
            head = fh.read(8192)
        off = int.from_bytes(head[0x3C:0x40], "little")
        nsect = int.from_bytes(head[off + 6:off + 8], "little")
        opt = int.from_bytes(head[off + 20:off + 22], "little")
        table = off + 24 + opt
        for i in range(min(nsect, 40)):
            s = head[table + 40 * i: table + 40 * (i + 1)]
            if len(s) < 40:
                break
            name = s[:8].rstrip(b"\0").decode("latin-1")
            vsize = int.from_bytes(s[8:12], "little")
            rsize = int.from_bytes(s[16:20], "little")
            chars = int.from_bytes(s[36:40], "little")
            rows.append({
                "name": name, "virtual_size": vsize, "raw_size": rsize,
                "exec": bool(chars & 0x20000000), "write": bool(chars & 0x80000000),
                "code": bool(chars & 0x20),
            })
    except Exception as exc:
        return [{"error": f"{type(exc).__name__}: {exc}"}]
    return rows


def main():
    REPORT.mkdir(parents=True, exist_ok=True)
    EVID.mkdir(parents=True, exist_ok=True)
    targets_file = WORK / "rea-targets.txt"
    targets = [t for t in targets_file.read_text(encoding="utf-8").splitlines() if t.strip()]
    version = subprocess.run([REA, "--version"], capture_output=True, text=True).stdout.strip()

    report = {"rea_version": version, "targets": []}
    for idx, target in enumerate(targets):
        rel = str(Path(target).relative_to(XDIR))
        tdir = EVID / f"{idx:02d}"
        tdir.mkdir(parents=True, exist_ok=True)
        results, status = {}, {}
        for cmd in COMMANDS:
            out_path = tdir / f"{cmd}.json"
            try:
                code, err = run(cmd, target, out_path)
            except subprocess.TimeoutExpired:
                code, err = 124, "timeout"
            doc = load(out_path)
            results[cmd] = doc
            status[cmd] = {"exit": code}
            problem = error_of(doc)
            if problem:
                status[cmd]["error"] = problem
            elif code != 0 and err:
                status[cmd]["stderr_tail"] = err
        entry = {"path": rel, "bytes": Path(target).stat().st_size, "commands": status,
                 "sections": sections(target)}
        entry.update(summarise(target, results))
        code_bytes = sum(s.get("raw_size", 0) for s in entry["sections"] if s.get("exec"))
        entry["executable_section_bytes"] = code_bytes
        report["targets"].append(entry)
        print(f"{rel}: " + ", ".join(f"{c}={s['exit']}" for c, s in status.items()), flush=True)

    (REPORT / "rea-static.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n",
                                            encoding="utf-8")


if __name__ == "__main__":
    main()

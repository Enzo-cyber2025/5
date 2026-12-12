#!/usr/bin/env python3
"""Frame-by-frame comparison of the Vulkan test program: original vs recompiled.

    gfx_test.py originals --work DIR             (x86-64 host: native machine code + Wine)
    gfx_test.py screen    --work DIR --report R  (screenshots of the original's window under Wine)
    gfx_test.py recomp    --work DIR --tag TAG   (any host: recompile, build, run, compare)

Compared byte for byte: the console output (one hash per rendered frame) and the frames
the program saves as .bmp.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
RUNTIME = os.path.join(ROOT, "runtime")
LIFT = os.path.join(ROOT, "lifter", "lift.py")
FRAMES = ["frame_000.bmp", "frame_045.bmp", "frame_089.bmp"]
RT_SRC = ["rt.c", "win32.c", "vk_bridge.c"]


def sha(b):
    return hashlib.sha256(b).hexdigest()


def bmp_to_png(bmp, png):
    d = open(bmp, "rb").read()
    off, = struct.unpack_from("<I", d, 10)
    w, h = struct.unpack_from("<ii", d, 18)
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        src = (abs(h) - 1 - y) if h > 0 else y
        row = d[off + src * stride: off + src * stride + w * 3]
        rgb = bytearray(row)
        rgb[0::3], rgb[2::3] = row[2::3], row[0::3]
        rows.append(b"\x00" + bytes(rgb))

    def chunk(t, c):
        return struct.pack(">I", len(c)) + t + c + struct.pack(">I", zlib.crc32(t + c) & 0xFFFFFFFF)
    open(png, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, abs(h), 8, 2, 0, 0, 0)) +
                          chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))


def run(cmd, cwd, env=None, timeout=600):
    e = dict(os.environ)
    e.update(env or {})
    try:
        r = subprocess.run(cmd, cwd=cwd, env=e, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
        return r.returncode, r.stdout, r.stderr.decode("utf8", "replace")[-1500:]
    except subprocess.TimeoutExpired:
        return -999, b"", "timeout"


def describe(d, code, out, err):
    open(os.path.join(d, "stdout.txt"), "wb").write(out)
    info = {"exit": code, "stdout_bytes": len(out), "stdout_sha256": sha(out), "frames": {}}
    if code != 0:
        info["stderr"] = err
        info["stdout_tail"] = out[-300:].decode("latin1")
    for f in FRAMES:
        p = os.path.join(d, f)
        if os.path.exists(p):
            b = open(p, "rb").read()
            info["frames"][f] = {"bytes": len(b), "sha256": sha(b)}
    return info


def stage_originals(a):
    exe = os.path.join(a.work, "g01_scene.exe")
    res = {"exe_bytes": os.path.getsize(exe), "exe_sha256": sha(open(exe, "rb").read()), "references": {}}
    native = os.path.join(a.work, "native_runner")
    r = subprocess.run(["cc", "-O1", "-w", "-I" + RUNTIME, "-o", native, os.path.join(ROOT, "tests", "native_runner.c")] +
                       [os.path.join(RUNTIME, f) for f in RT_SRC] + ["-lpthread", "-lm", "-ldl"])
    if r.returncode:
        return 2
    d = os.path.join(a.work, "orig-native")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    code, out, err = run([native, exe], d, {"RECOMP_FILE_DIR": d})
    res["references"]["native"] = describe(d, code, out, err)
    wine = shutil.which("wine64") or shutil.which("wine")
    if wine:
        d = os.path.join(a.work, "orig-wine")
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        # the program's stdout goes to a file, so that nothing Wine's own helper processes
        # print when the virtual display shuts down is mistaken for program output
        script = '"%s" "%s" > "%s/wine-stdout.bin"; rc=$?; wineserver -k >/dev/null 2>&1; exit $rc' % (wine, exe, d)
        cmd = ["sh", "-c", script]
        if shutil.which("xvfb-run") and not os.environ.get("DISPLAY"):
            cmd = ["xvfb-run", "-a"] + cmd
        code, _, err = run(cmd, d, {"WINEDEBUG": "-all"})
        out = open(os.path.join(d, "wine-stdout.bin"), "rb").read() if os.path.exists(os.path.join(d, "wine-stdout.bin")) else b""
        res["references"]["wine"] = describe(d, code, out, err)
    json.dump(res, open(os.path.join(a.work, "originals.json"), "w"), indent=1)
    print(json.dumps(res, indent=1))
    ok = res["references"]["native"]["exit"] == 0 and len(res["references"]["native"]["frames"]) == len(FRAMES)
    return 0 if ok else 1


def stage_screen(a):
    """Screenshots of the screen while the ORIGINAL .exe runs under Wine (x86-64, Vulkan)."""
    exe = os.path.join(a.work, "g01_scene.exe")
    wine = shutil.which("wine64") or shutil.which("wine")
    outdir = a.report or a.work
    os.makedirs(outdir, exist_ok=True)
    if not (wine and shutil.which("xvfb-run") and shutil.which("import")):
        print("screen: needs wine, xvfb-run and ImageMagick's import")
        return 1
    d = os.path.join(a.work, "orig-wine-screen")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    script = """
"%s" "%s" show > wine-stdout.bin 2>/dev/null &
pid=$!
n=0
while kill -0 $pid 2>/dev/null && [ $n -lt 90 ]; do
  sleep 0.4; n=$((n+1))
  import -window root "$(printf 'shot-%%02d.png' $n)" 2>/dev/null
done
wait $pid; rc=$?
wineserver -k >/dev/null 2>&1
exit $rc
""" % (wine, exe)
    code, _, err = run(["xvfb-run", "-a", "-s", "-screen 0 800x480x24", "sh", "-c", script], d, {"WINEDEBUG": "-all"})
    out = open(os.path.join(d, "wine-stdout.bin"), "rb").read() if os.path.exists(os.path.join(d, "wine-stdout.bin")) else b""
    ref = os.path.join(a.work, "orig-native", "stdout.txt")
    shots = sorted(f for f in os.listdir(d) if f.startswith("shot-") and os.path.getsize(os.path.join(d, f)) > 0)
    # the first and the last few shots show the screen before the window opens / after it closes;
    # screens.py checks every kept shot against the saved frame, pixel by pixel
    keep = shots[-24:]
    for i, f in enumerate(keep):
        shutil.copy(os.path.join(d, f), os.path.join(outdir, "wine-shot-%02d.png" % (i + 1)))
    res = {"exit": code, "shots_taken": len(shots), "shots_kept": len(keep), "stdout_bytes": len(out),
           "stdout_identical_to_native_original": os.path.exists(ref) and open(ref, "rb").read() == out}
    if code != 0:
        res["stderr"] = err
    json.dump(res, open(os.path.join(outdir, "wine-screen.json"), "w"), indent=1)
    print(json.dumps(res, indent=1))
    return 0 if keep else 1


def stage_recomp(a):
    exe = os.path.join(a.work, "g01_scene.exe")
    lift = os.path.join(a.work, "lift")
    shutil.rmtree(lift, ignore_errors=True)
    r = subprocess.run([sys.executable, LIFT, exe, "--out", lift, "--quiet"])
    if r.returncode:
        return 2
    rep = json.load(open(os.path.join(lift, "report.json")))
    binp = os.path.join(a.work, "g01_scene.recomp." + a.tag)
    srcs = [os.path.join(lift, f) for f in sorted(os.listdir(lift)) if f.endswith(".c")]
    srcs += [os.path.join(RUNTIME, f) for f in RT_SRC + ["win32_recomp.c", "main_cli.c", "blob.S"]]
    r = subprocess.run(a.cc.split() + ["-O1", "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-w", "-I" + RUNTIME, "-I" + lift,
                                       '-DPE_PATH="%s"' % os.path.abspath(exe), "-o", binp] + srcs + ["-lpthread", "-lm", "-ldl"])
    if r.returncode:
        return 2
    d = os.path.join(a.work, "recomp-" + a.tag)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    code, out, err = run([binp], d, {"RECOMP_FILE_DIR": d})
    mine = describe(d, code, out, err)
    res = {"tag": a.tag, "machine": platform.machine(), "instructions": rep["instructions"], "unsupported": rep["instructions_unsupported"],
           "functions": rep["functions"], "import_dlls": rep["import_dlls"], "recompiled": mine, "compare": {}}
    ok = code == 0
    for ref in ("native", "wine"):
        rd = os.path.join(a.work, "orig-" + ref)
        if not os.path.exists(os.path.join(rd, "stdout.txt")):
            continue
        want = open(os.path.join(rd, "stdout.txt"), "rb").read()
        c = {"stdout_identical": want == out, "stdout_bytes": len(want), "frames": {}}
        for f in FRAMES:
            p, q = os.path.join(rd, f), os.path.join(d, f)
            if os.path.exists(p):
                c["frames"][f] = os.path.exists(q) and open(p, "rb").read() == open(q, "rb").read()
        c["identical"] = c["stdout_identical"] and len(c["frames"]) == len(FRAMES) and all(c["frames"].values())
        if not c["stdout_identical"]:
            n = min(len(want), len(out))
            first = next((i for i in range(n) if want[i] != out[i]), n)
            c["first_difference_at_byte"] = first
            c["original"] = want[max(0, first - 80):first + 80].decode("latin1")
            c["recompiled"] = out[max(0, first - 80):first + 80].decode("latin1")
        res["compare"][ref] = c
    # Wine is an independent implementation of Windows; it is reported, the native run is the gate
    ok = ok and "native" in res["compare"] and res["compare"]["native"]["identical"]
    res["ok"] = ok
    outdir = a.report or a.work
    os.makedirs(outdir, exist_ok=True)
    json.dump(res, open(os.path.join(outdir, "gfx-report-%s.json" % a.tag), "w"), indent=1)
    for f in FRAMES:
        for src, name in ((os.path.join(d, f), "recompiled-%s-%s.png" % (a.tag, f[:-4])),
                          (os.path.join(a.work, "orig-native", f), "original-%s.png" % f[:-4])):
            if os.path.exists(src):
                bmp_to_png(src, os.path.join(outdir, name))
    open(os.path.join(outdir, "stdout-recompiled-%s.txt" % a.tag), "wb").write(out)
    print(json.dumps(res, indent=1))
    print("\nRESULT [%s %s]: %s" % (a.tag, platform.machine(), "recompiled output and frames IDENTICAL to the original, byte for byte" if ok else "DIFFERENT"))
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("stage", choices=["originals", "screen", "recomp"])
    ap.add_argument("--work", required=True)
    ap.add_argument("--tag", default="host")
    ap.add_argument("--cc", default="cc")
    ap.add_argument("--report")
    a = ap.parse_args()
    a.work = os.path.abspath(a.work)
    sys.exit({"originals": stage_originals, "screen": stage_screen, "recomp": stage_recomp}[a.stage](a))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Differential test of the static recompiler.

Stage "build"  (x86-64 host): compile every test program to a Windows x86-64 .exe with each
                available compiler/optimisation level and record what the ORIGINAL prints:
                  - native: the x86 machine code executed directly on the CPU (native_runner)
                  - wine:   the .exe executed by Wine
Stage "recomp" (any host, e.g. ARM64): recompile each .exe to C, build it for this machine,
                run it, and compare its output byte for byte with every recorded reference.

    run_tests.py build  --work DIR
    run_tests.py recomp --work DIR --tag linux-arm64 [--report out.json]
"""
import argparse
import concurrent.futures as cf
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(HERE, "src")
RUNTIME = os.path.join(ROOT, "runtime")
LIFT = os.path.join(ROOT, "lifter", "lift.py")
TESTS = sorted(f[:-2] for f in os.listdir(SRC) if f.startswith("t") and f.endswith(".c"))
LINK = ["-nostdlib", "-ffreestanding", "-fno-stack-protector", "-fno-sanitize=undefined", "-fno-math-errno", "-Wl,-e,entry", "-Wl,--subsystem,console",
        "-Wl,--image-base=0x140000000"]
HOST_CFLAGS = ["-O1", "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-w"]


def sh(cmd, **kw):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, **kw)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def variants():
    out = []
    zig = None
    try:
        import ziglang  # noqa: F401
        zig = [sys.executable, "-m", "ziglang", "cc", "-target", "x86_64-windows-gnu"]
    except ImportError:
        if shutil.which("zig"):
            zig = ["zig", "cc", "-target", "x86_64-windows-gnu"]
    if zig:
        for o in ("-O0", "-O2", "-Os"):
            out.append(("clang" + o, zig + [o, "-funwind-tables"], ["-lkernel32"]))
    mingw = shutil.which("x86_64-w64-mingw32-gcc")
    if mingw:
        for o in ("-O0", "-O2", "-O3"):
            out.append(("gcc" + o, [mingw, o], ["-lkernel32", "-lgcc"]))
    return out


def needs_cpu(test):
    """Processor features a test program says it needs: a line `needs-cpu: avx2 fma` in its source."""
    m = re.search(r"needs-cpu:([a-z0-9_ ]+)", open(os.path.join(SRC, test + ".c")).read())
    return set(m.group(1).split()) if m else set()


def cpu_flags():
    if "RECOMP_TESTS_CPU_FLAGS" in os.environ:          # to try the path of a processor without the features
        return set(os.environ["RECOMP_TESTS_CPU_FLAGS"].split())
    try:
        for line in open("/proc/cpuinfo"):
            if line.startswith("flags"):
                return set(line.split(":", 1)[1].split())
    except OSError:
        pass
    return set()


def recorded_reference(test):
    """What the original printed on a processor that has the features (kept in the repository, one file per
    program: the output does not depend on the compiler or the optimisation level)."""
    p = os.path.join(HERE, "ref", test + ".txt")
    return open(p, "rb").read() if os.path.exists(p) else None


def build_one(work, vname, cc, libs, test):
    d = os.path.join(work, vname)
    os.makedirs(d, exist_ok=True)
    exe = os.path.join(d, test + ".exe")
    r = sh(cc + LINK + ["-o", exe, os.path.join(SRC, test + ".c"), os.path.join(SRC, "mini.c")] + libs)
    res = {"variant": vname, "test": test, "built": r.returncode == 0}
    if r.returncode:
        res["error"] = r.stderr.decode("utf8", "replace")[-600:]
        return res
    res["exe_bytes"] = os.path.getsize(exe)
    res["exe_sha256"] = sha(open(exe, "rb").read())
    refs = {}
    native = os.path.join(work, "native_runner")
    missing = sorted(needs_cpu(test) - cpu_flags())
    rec = recorded_reference(test)
    if missing:
        # this processor cannot run the original: the reference is the output recorded on one that can
        res["cpu_features_missing"] = missing
        if rec is not None:
            open(os.path.join(d, test + ".native.txt"), "wb").write(rec)
            refs["native"] = {"exit": 0, "bytes": len(rec), "sha256": sha(rec), "recorded": True}
    elif os.path.exists(native):
        try:
            r = sh([native, exe], timeout=120)
            open(os.path.join(d, test + ".native.txt"), "wb").write(r.stdout)
            refs["native"] = {"exit": r.returncode, "bytes": len(r.stdout), "sha256": sha(r.stdout)}
            if rec is not None:
                refs["native"]["same_as_recorded"] = rec == r.stdout
        except subprocess.TimeoutExpired:
            refs["native"] = {"error": "timeout"}
    wine = shutil.which("wine64") or shutil.which("wine")
    if wine and not missing:
        env = dict(os.environ, WINEDEBUG="-all")
        try:
            r = sh([wine, exe], timeout=300, env=env)
            open(os.path.join(d, test + ".wine.txt"), "wb").write(r.stdout)
            refs["wine"] = {"exit": r.returncode, "bytes": len(r.stdout), "sha256": sha(r.stdout)}
        except subprocess.TimeoutExpired:
            refs["wine"] = {"error": "timeout"}
    res["references"] = refs
    json.dump(res, open(os.path.join(d, test + ".build.json"), "w"), indent=1)
    return res


def stage_build(a):
    os.makedirs(a.work, exist_ok=True)
    if platform.machine() in ("x86_64", "AMD64"):
        r = sh(["cc", "-O1", "-w", "-I" + RUNTIME, "-o", os.path.join(a.work, "native_runner"),
                os.path.join(HERE, "native_runner.c"), os.path.join(RUNTIME, "rt.c"), os.path.join(RUNTIME, "win32.c"), os.path.join(RUNTIME, "vk_bridge.c"),
                "-lpthread", "-lm", "-ldl"])
        if r.returncode:
            print(r.stderr.decode(), file=sys.stderr)
            return 2
    vs = variants()
    if not vs:
        print("no Windows cross compiler available", file=sys.stderr)
        return 2
    results = []
    with cf.ThreadPoolExecutor(max_workers=a.jobs) as ex:
        futs = [ex.submit(build_one, a.work, vn, cc, libs, t) for vn, cc, libs in vs for t in TESTS]
        for f in futs:
            results.append(f.result())
    bad = [r for r in results if not r["built"]]
    agree = True
    for r in results:
        refs = r.get("references", {})
        if r.get("cpu_features_missing"):
            print("%s/%s: this processor lacks %s; reference = the recorded output (%s)" % (
                r["variant"], r["test"], " ".join(r["cpu_features_missing"]), "present" if "native" in refs else "MISSING"))
        if refs.get("native", {}).get("same_as_recorded") is False:
            agree = False
            print("REFERENCES DISAGREE: %s/%s this processor prints something else than the recorded output in tests/ref" % (r["variant"], r["test"]))
        if "native" in refs and "wine" in refs and refs["native"].get("sha256") != refs["wine"].get("sha256"):
            agree = False
            print("REFERENCES DISAGREE: %s/%s native=%s wine=%s" % (r["variant"], r["test"], refs["native"], refs["wine"]))
    json.dump({"results": results, "references_agree": agree}, open(os.path.join(a.work, "build.json"), "w"), indent=1)
    print("built %d programs (%d failed); references agree with each other: %s" % (len(results) - len(bad), len(bad), agree))
    for r in bad:
        print("BUILD FAILED %s/%s: %s" % (r["variant"], r["test"], r.get("error", "")))
    return 1 if bad else 0


def recomp_one(work, tag, vname, test, cc):
    d = os.path.join(work, vname)
    exe = os.path.join(d, test + ".exe")
    res = {"variant": vname, "test": test, "ok": False}
    lift_dir = os.path.join(d, test + ".lift")
    shutil.rmtree(lift_dir, ignore_errors=True)
    r = sh([sys.executable, LIFT, exe, "--out", lift_dir, "--quiet"])
    if r.returncode:
        res["error"] = "lift: " + r.stderr.decode("utf8", "replace")[-600:]
        return res
    rep = json.load(open(os.path.join(lift_dir, "report.json")))
    res.update(functions=rep["functions"], instructions=rep["instructions"],
               unsupported=rep["instructions_unsupported"], unsupported_by_mnemonic=rep["unsupported_by_mnemonic"])
    binp = os.path.join(d, "%s.recomp.%s" % (test, tag))
    srcs = [os.path.join(lift_dir, f) for f in sorted(os.listdir(lift_dir)) if f.endswith(".c")]
    srcs += [os.path.join(RUNTIME, f) for f in ("rt.c", "win32.c", "vk_bridge.c", "win32_recomp.c", "main_cli.c", "blob.S")]
    if os.environ.get("RECOMP_EXT"):  # also link the larger Win32 layer (the one the ETS2 demo build uses)
        srcs += [os.path.join(RUNTIME, f) for f in sorted(os.listdir(RUNTIME)) if f.startswith("win32_ext") and f.endswith(".c")]
    r = sh(cc + HOST_CFLAGS + ["-I" + RUNTIME, "-I" + lift_dir, '-DPE_PATH="%s"' % os.path.abspath(exe), "-o", binp] + srcs + ["-lpthread", "-lm", "-ldl"])
    if r.returncode:
        res["error"] = "cc: " + r.stderr.decode("utf8", "replace")[-900:]
        return res
    try:
        r = sh([binp], timeout=300)
    except subprocess.TimeoutExpired:
        res["error"] = "timeout"
        return res
    open(os.path.join(d, "%s.recomp.%s.txt" % (test, tag)), "wb").write(r.stdout)
    res["recompiled"] = {"exit": r.returncode, "bytes": len(r.stdout), "sha256": sha(r.stdout)}
    cmp = {}
    for ref in ("native", "wine"):
        p = os.path.join(d, "%s.%s.txt" % (test, ref))
        if os.path.exists(p):
            want = open(p, "rb").read()
            same = want == r.stdout
            cmp[ref] = {"identical": same, "bytes": len(want), "sha256": sha(want)}
            if not same:
                n = min(len(want), len(r.stdout))
                first = next((i for i in range(n) if want[i] != r.stdout[i]), n)
                cmp[ref]["first_difference_at_byte"] = first
                cmp[ref]["original"] = want[max(0, first - 60):first + 60].decode("latin1")
                cmp[ref]["recompiled"] = r.stdout[max(0, first - 60):first + 60].decode("latin1")
    res["compare"] = cmp
    res["ok"] = bool(cmp) and all(c["identical"] for c in cmp.values()) and r.returncode == 0
    if r.returncode and "error" not in res:
        res["stderr"] = r.stderr.decode("utf8", "replace")[-400:]
    return res


def stage_recomp(a):
    cc = a.cc.split()
    vs = sorted(v for v in os.listdir(a.work) if os.path.isdir(os.path.join(a.work, v)))
    jobs = [(v, t) for v in vs for t in TESTS if os.path.exists(os.path.join(a.work, v, t + ".exe"))]
    results = []
    with cf.ThreadPoolExecutor(max_workers=a.jobs) as ex:
        futs = [ex.submit(recomp_one, a.work, a.tag, v, t, cc) for v, t in jobs]
        for f in futs:
            results.append(f.result())
    ok = sum(1 for r in results if r["ok"])
    total_bytes = sum(r["recompiled"]["bytes"] for r in results if r.get("ok"))
    summary = {"tag": a.tag, "machine": platform.machine(), "programs": len(results), "identical": ok,
               "output_bytes_compared": total_bytes,
               "instructions_translated": sum(r.get("instructions", 0) for r in results),
               "references": sorted({k for r in results for k in r.get("compare", {})}),
               "results": results}
    if a.report:
        os.makedirs(os.path.dirname(os.path.abspath(a.report)), exist_ok=True)
        json.dump(summary, open(a.report, "w"), indent=1)
    print("%-10s %-12s %-8s %s" % ("variant", "test", "result", "detail"))
    for r in results:
        detail = ""
        if not r["ok"]:
            detail = r.get("error") or json.dumps({k: v for k, v in r.get("compare", {}).items() if not v["identical"]})[:300] or r.get("stderr", "")
        else:
            detail = "%d bytes, sha256 %s, refs: %s" % (r["recompiled"]["bytes"], r["recompiled"]["sha256"][:16], ",".join(sorted(r["compare"])))
        print("%-10s %-12s %-8s %s" % (r["variant"], r["test"], "IDENTICAL" if r["ok"] else "DIFFERENT", detail))
    print("\n%d of %d programs: recompiled output identical to the original, byte for byte (%d bytes compared) [%s %s]" % (
        ok, len(results), total_bytes, a.tag, platform.machine()))
    return 0 if ok == len(results) and results else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("stage", choices=["build", "recomp"])
    ap.add_argument("--work", required=True)
    ap.add_argument("--tag", default="host")
    ap.add_argument("--cc", default="cc")
    ap.add_argument("--report")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    a = ap.parse_args()
    sys.exit(stage_build(a) if a.stage == "build" else stage_recomp(a))


if __name__ == "__main__":
    main()

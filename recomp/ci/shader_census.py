#!/usr/bin/env python3
"""Census of the game's shaders for the OpenGL ES way of drawing (runtime/gl_es.h).

The game keeps its OpenGL shaders as text inside its archives (the log names them /effect/.../_shd/<id>.glsl.vso
and .fso). This script reads every shader out of the archives on the test machine and reports, for ALL of them and
not only the ones a play session happens to use:
  1. what they are (version lines, extension lines, what stands before the version line, sampler types, ...);
  2. the reference compiler (glslangValidator) on the shaders as they are: they must be valid OpenGL 3.3 shaders,
     which shows that the shaders were read out of the archive correctly;
  3. the reference compiler on the text the layer makes of them (es_tool text): valid OpenGL ES shaders?
  4. the compiler of a real OpenGL ES library (Mesa's) on the same, through the layer, strict and not strict.
Only counts and compiler messages go into the report; no shader text is published.

usage: shader_census.py <es_tool> <work dir> <archive.scs> [...]
"""
import collections, os, re, struct, subprocess, sys, zlib


def archive_entries(path):
    """SCS archive ("HashFS", version 1): 20 bytes of header, then a table of 32-byte entries."""
    with open(path, "rb") as f:
        head = f.read(20)
        if len(head) < 20 or head[:4] != b"SCS#":
            raise ValueError("not an SCS archive (first bytes %r)" % head[:8])
        _, version, _salt, method, count, start = struct.unpack("<4sHH4sII", head)
        if version != 1 or method != b"CITY":
            raise ValueError("archive version %d, name hashing %r: this reader knows version 1 / CITY" % (version, method))
        f.seek(start)
        table = f.read(count * 32)
        size_of_file = os.path.getsize(path)
        for i in range(count):
            _hash, off, flags, _crc, size, zsize = struct.unpack_from("<QQIIII", table, i * 32)
            if flags & 1 or off + zsize > size_of_file:      # a directory listing, or an entry that does not fit
                continue
            f.seek(off)
            raw = f.read(zsize)
            if flags & 2:
                try:
                    raw = zlib.decompress(raw)
                except zlib.error:
                    yield None
                    continue
            if len(raw) != size:
                yield None
                continue
            yield raw


def norm(msg):
    return re.sub(r"\d+", "#", msg)


def glslang(files, strip):
    """Runs glslangValidator over files; returns (files with errors, Counter of messages, first file per message)."""
    bad, kinds, first = set(), collections.Counter(), {}
    for i in range(0, len(files), 60):
        part = files[i:i + 60]
        out = subprocess.run(["glslangValidator"] + part, capture_output=True, text=True, errors="replace").stdout
        cur = None
        for line in out.splitlines():
            line = line.rstrip()
            if line in part:
                cur = line
                continue
            if not line.startswith("ERROR:") or "compilation errors" in line or "No code generated" in line:
                continue
            m = re.match(r"ERROR: [^:]*:\d+: (.*)", line)
            msg = norm(m.group(1) if m else line)
            if cur:
                bad.add(cur)
            if (cur, msg) in first:
                continue
            first[(cur, msg)] = 1
            kinds[msg] += 1                                   # shaders that have this message
    return bad, kinds


def table(counter, limit=60, unit="shaders"):
    rows = counter.most_common(limit)
    out = ["%7d  %s" % (n, k) for k, n in rows]
    if len(counter) > limit:
        out.append("    ... %d more" % (len(counter) - limit))
    return "\n".join(out) if out else "    (none)"


def main():
    tool, work, archives = sys.argv[1], sys.argv[2], sys.argv[3:]
    os.makedirs(work, exist_ok=True)
    shaders = []                                              # (stage, text bytes)
    unreadable = 0
    where = collections.Counter()
    for a in archives:
        n_entries = n_here = 0
        try:
            for data in archive_entries(a):
                n_entries += 1
                if data is None:
                    unreadable += 1
                    continue
                i = data.find(b"#version")
                if i < 0 or i > 4096:
                    continue
                ls = data.rfind(b"\n", 0, i) + 1
                if data[ls:i].strip(b" \t"):
                    continue                                  # the word inside other text, not a version line
                before = data[:i]
                if b"\0" in before or any(c < 9 for c in before):
                    where["text inside a container (binary data before the version line)"] += 1
                    text = data[ls:]
                    end = text.find(b"\0")
                    if end >= 0:
                        text = text[:end]
                else:
                    text = data
                    end = text.find(b"\0")
                    if end >= 0:
                        text = text[:end]
                    where["plain text file"] += 1
                stage = "vert" if b"gl_Position" in text else "frag"
                shaders.append((stage, text))
                n_here += 1
        except (OSError, ValueError) as e:
            print("%s: %s" % (os.path.basename(a), e))
            continue
        print("%s: %d files inside, %d of them shaders (text with a \"#version\" line)" % (os.path.basename(a), n_entries, n_here))
    if unreadable:
        print("entries that could not be unpacked: %d" % unreadable)
    if not shaders:
        print("RESULT: no shaders found")
        return 1
    nv = sum(1 for s, _ in shaders if s == "vert")
    print("shaders: %d (%d write gl_Position: vertex; %d others: fragment); kept as: %s" % (len(shaders), nv, len(shaders) - nv, ", ".join("%s %d" % kv for kv in where.items())))
    print("sizes: smallest %d bytes, largest %d bytes, all together %d bytes" % (min(len(t) for _, t in shaders), max(len(t) for _, t in shaders), sum(len(t) for _, t in shaders)))

    # 1. what they are
    ver, ext, before, samplers, words, layouts = (collections.Counter() for _ in range(6))
    look = [rb"gl_ClipDistance", rb"gl_CullDistance", rb"noperspective", rb"textureQueryLod", rb"gl_FragColor", rb"gl_FragData", rb"texture2D", rb"\bdouble\b", rb"gl_FragDepth",
            rb"texelFetch", rb"textureSize", rb"dFdx|dFdy|fwidth", rb"gl_VertexID", rb"gl_InstanceID", rb"\bsample\b", rb"gl_SampleID|gl_SamplePosition|gl_SampleMask",
            rb"\bflat\b", rb"\bcentroid\b", rb"\bsmooth\b", rb"\bswitch\b", rb"gl_PrimitiveID", rb"\bprecision\b", rb"\bhighp\b|\bmediump\b|\blowp\b", rb"#define", rb"#if",
            rb"gl_PointSize", rb"gl_FrontFacing", rb"\bdiscard\b", rb"gl_FragCoord", rb"origin_upper_left|pixel_center_integer", rb"\bout\s+\w+\s+\w+\s*\[", rb"uniform\s+\w+\s+\w+\s*=",
            rb"\bmat\dx\d\b", rb"floatBitsToInt|floatBitsToUint|intBitsToFloat|uintBitsToFloat", rb"\bunsigned\b", rb"\bfilter\b|\binput\b|\boutput\b|\bhalf\b|\bfixed\b|\bcommon\b|\bactive\b|\bpartition\b|\bresource\b|\bpatch\b|\bsuperp\b|\bnamespace\b|\busing\b"]
    for stage, t in shaders:
        i = t.find(b"#version")
        ver[t[i:t.find(b"\n", i) if t.find(b"\n", i) >= 0 else len(t)].strip().decode("latin1")] += 1
        pre = t[:t.rfind(b"\n", 0, i) + 1]
        before["nothing" if not pre else "blank lines only (%d)" % pre.count(b"\n") if not pre.strip() else "other text (%d lines)" % pre.count(b"\n")] += 1
        for m in set(re.findall(rb"^[ \t]*#extension[^\n]*", t, re.M)):
            ext[re.sub(r"\s+", " ", m.strip().decode("latin1"))] += 1
        for m in set(re.findall(rb"\b[iu]?sampler\w+", t)):
            samplers[m.decode("latin1")] += 1
        for m in set(re.sub(rb"\s+", b"", x) for x in re.findall(rb"layout\s*\([^)]*\)\s*\w+", t)):
            layouts[norm(m.decode("latin1"))] += 1
        for w in look:
            if re.search(w, t):
                words[w.decode("latin1").replace("\\b", "").replace("\\s+", " ").replace("\\w+", "X").replace("\\s*", "").replace("\\d", "N").replace("\\[", "[")] += 1
    print("\n--- 1. what the shaders are (number of shaders)")
    print("version lines:\n" + table(ver))
    print("what stands before the version line:\n" + table(before))
    print("extension lines:\n" + table(ext))
    print("sampler types:\n" + table(samplers))
    print("layout qualifiers:\n" + table(layouts, 40))
    print("words of interest:\n" + table(words, 60))

    # files for the compilers (in the work directory only)
    orig, conv = [], []
    for n, (stage, t) in enumerate(shaders):
        p = os.path.join(work, "s%05d.%s" % (n, stage))
        open(p, "wb").write(t)
        orig.append(p)
        q = os.path.join(work, "e%05d.%s" % (n, stage))
        r = subprocess.run([tool, "text", "32", "GL_EXT_clip_cull_distance"], input=t, capture_output=True)
        open(q, "wb").write(r.stdout)
        conv.append(q)

    # fragment outputs: OpenGL ES wants a number on each as soon as a shader has two (ANGLE checks this, Mesa does not)
    outs, left = collections.Counter(), 0
    decl = re.compile(rb"^[ \t]*((?:layout\s*\([^)]*\)\s*)?)out\s+\w+\s+(\w+)\s*(?:\[[^\]]*\])?\s*;", re.M)
    for n, (stage, t) in enumerate(shaders):
        if stage != "frag":
            continue
        outs[" ".join(sorted(m.group(2).decode("latin1") for m in decl.finditer(t))) or "(none)"] += 1
        after = [m for m in decl.finditer(open(conv[n], "rb").read())]
        nums = [re.search(rb"location\s*=\s*(\d+)", m.group(1)) for m in after]
        if len(after) >= 2 and (not all(nums) or len(set(x.group(1) for x in nums)) != len(nums)):
            left += 1
    print("\n--- 1b. outputs of the fragment shaders (number of shaders with this set of names)")
    print(table(outs, 30))
    print("fragment shaders with two or more outputs that still lack a number of their own after the layer: %d" % left)
    print("RESULT outputs: %s" % ("every fragment shader with several outputs has them numbered" if not left else "%d fragment shaders would be refused by a strict OpenGL ES compiler" % left))

    have_glslang = subprocess.run(["sh", "-c", "command -v glslangValidator"], capture_output=True).returncode == 0
    if have_glslang:
        print("\n--- 2. reference compiler (glslangValidator) on the shaders as the game has them (OpenGL 3.3)")
        bad, kinds = glslang(orig, work)
        print("shaders: %d; valid: %d; with errors: %d" % (len(orig), len(orig) - len(bad), len(bad)))
        if kinds:
            print("messages (number of shaders):\n" + table(kinds, 30))
        print("\n--- 3. reference compiler on the text the layer makes of them (OpenGL ES 3.2 shaders)")
        bad, kinds = glslang(conv, work)
        print("shaders: %d; valid OpenGL ES: %d; with errors: %d" % (len(conv), len(conv) - len(bad), len(bad)))
        if kinds:
            print("messages (number of shaders):\n" + table(kinds, 80))
        print("RESULT glslang: %d of %d shaders valid as OpenGL ES after the layer" % (len(conv) - len(bad), len(conv)))
    else:
        print("\nglslangValidator is not installed: parts 2 and 3 not run")

    print("\n--- 4. a real OpenGL ES compiler (Mesa's) through the layer, on every shader")
    for strict in ("1", ""):
        env = dict(os.environ)
        if strict:
            env["RECOMP_ES_STRICT"] = "1"
        else:
            env.pop("RECOMP_ES_STRICT", None)
        print("strict (no whole-number-to-decimal extension, as on ANGLE):" if strict else "with the extension GL_EXT_shader_implicit_conversions, where the device has it:")
        r = subprocess.run([tool, "compile"], input="\n".join(orig) + "\n", capture_output=True, text=True, errors="replace", env=env)
        print(r.stdout.rstrip() or "(no output; exit %d) %s" % (r.returncode, r.stderr[:300]))
        m = re.search(r"shaders: (\d+); taken: (\d+)", r.stdout)
        if m:
            print("RESULT mesa %s: %s of %s shaders taken" % ("strict" if strict else "with implicit conversions", m.group(2), m.group(1)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""The game's OpenGL shaders turned into Vulkan shaders (SPIR-V) ahead of time, for the renderer written on Vulkan
(runtime/vkr.c). Nothing is compiled on the phone: the renderer looks a shader up by the hash of the text the game
hands over and finds the SPIR-V made here.

  shader_pack.py pack <out.vkpack> <report.txt> <archive.scs | folder with *.vert / *.frag / *.glsl> [...]

What is done to a text before the reference compiler (glslangValidator) gets it:
  * a vertex shader: OpenGL keeps depth between -1 and 1 after the division, Vulkan between 0 and 1. The shader's
    main() is renamed and a new main() calls it and then moves gl_Position.z into Vulkan's range.
  * nothing else. The compiler runs with -R (uniforms outside blocks are gathered into one block, the way OpenGL
    programs written for 3.3 expect), --aml and --amb (inputs, outputs and samplers get numbers; the renderer renumbers
    them when it joins a vertex and a fragment shader, by name).
The names of inputs, outputs, uniforms and samplers stay in the SPIR-V (the renderer finds them by name); everything
else that is only for debugging is removed.

File format (little endian): "VKSP0001", count; per shader: hash (FNV-1a 64 of the game's text from its "#version" to its last non-blank byte), offset, packed size,
size, stage (0 vertex, 1 fragment); then the SPIR-V of each, zlib-compressed.
Only counts and compiler messages go into the report; no shader text.
"""
import collections, concurrent.futures, os, re, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

MAIN_RE = re.compile(rb"\bvoid\s+main\s*\(\s*(void)?\s*\)")
EPILOGUE = b"\nvoid main() { recomp_game_main(); gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n"


def fnv64(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


def fnv64_fast(data):
    # the same value, 8 times less Python: bytes are still folded one by one (the hash has no block form)
    h = 0xcbf29ce484222325
    M = 0xFFFFFFFFFFFFFFFF
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & M
    return h


def name_part(text):
    """The bytes a shader is named by: from its "#version" to its last byte that is not blank or zero. The game hands the
    archive's text to OpenGL with a byte before it (session 41, render-shaders.txt), so the bytes around must not count.
    runtime/vkr.c (gl_ShaderSource) does the same."""
    i = text.find(b"#version")
    return text[max(i, 0):].rstrip(b"\0 \t\r\n")


def transform(stage, text):
    """Returns (text for the compiler, None) or (None, reason)."""
    if stage != "vert":
        return text, None
    found = MAIN_RE.findall(text)
    if len(MAIN_RE.findall(text)) != 1:
        return None, "vertex shader with %d main() functions" % len(found)
    return MAIN_RE.sub(b"void recomp_game_main()", text, count=1) + EPILOGUE, None


# ---- SPIR-V: read the interface, drop what is only for debugging
OP_NAME, OP_MEMBER_NAME, OP_VARIABLE, OP_TYPE_STRUCT, OP_TYPE_POINTER, OP_DECORATE, OP_MEMBER_DECORATE = 5, 6, 59, 30, 32, 71, 72
DROP = {2, 3, 4, 7, 8, 317, 330}      # SourceContinued, Source, SourceExtension, String, Line, NoLine, ModuleProcessed


def spv_words(blob):
    n = len(blob) // 4
    return list(struct.unpack("<%dI" % n, blob[:4 * n]))


def spv_str(words):
    b = struct.pack("<%dI" % len(words), *words)
    return b.split(b"\0")[0].decode("latin1")


def spv_interface(blob, strip=True):
    """Returns (stripped SPIR-V, facts). facts: inputs, outputs, samplers (name -> kind), block members (name -> offset), block size."""
    w = spv_words(blob)
    if len(w) < 5 or w[0] != 0x07230203:
        raise ValueError("not SPIR-V")
    ins = []
    i = 5
    while i < len(w):
        n = w[i] >> 16
        if n == 0:
            raise ValueError("broken SPIR-V")
        ins.append((w[i] & 0xFFFF, w[i + 1:i + n]))
        i += n
    names, members, var, ptr, structs, deco, mdeco, types = {}, collections.defaultdict(dict), {}, {}, {}, collections.defaultdict(dict), collections.defaultdict(dict), {}
    for op, a in ins:
        if op == OP_NAME:
            names[a[0]] = spv_str(a[1:])
        elif op == OP_MEMBER_NAME:
            members[a[0]][a[1]] = spv_str(a[2:])
        elif op == OP_VARIABLE:
            var[a[1]] = (a[0], a[2])
        elif op == OP_TYPE_POINTER:
            ptr[a[0]] = a[2]
        elif op == OP_TYPE_STRUCT:
            structs[a[0]] = a[1:]
        elif op == OP_DECORATE:
            deco[a[0]][a[1]] = a[2] if len(a) > 2 else 1
        elif op == OP_MEMBER_DECORATE:
            mdeco[a[0]][(a[1], a[2])] = a[3] if len(a) > 3 else 1
        if 19 <= op <= 33:
            types[a[0]] = (op, a[1:])
    facts = {"in": {}, "out": {}, "samplers": {}, "uniforms": {}, "block": 0}
    keep = set()
    for vid, (tptr, sc) in var.items():
        name = names.get(vid, "")
        t = ptr.get(tptr)
        if not name and sc in (1, 3):
            continue                                       # gl_PerVertex and the like
        if sc == 1 and not name.startswith("gl_"):
            facts["in"][name] = deco[vid].get(30, -1); keep.add(vid)
        elif sc == 3 and not name.startswith("gl_"):
            facts["out"][name] = deco[vid].get(30, -1); keep.add(vid)
        elif sc == 0:
            kind = "?"
            tt = types.get(t)
            if tt and tt[0] == 27:
                img = types.get(tt[1][0])
                if img:
                    kind = {1: "2D", 3: "cube", 2: "3D", 0: "1D"}.get(img[1][1], "dim%d" % img[1][1]) + (" shadow" if img[1][2] == 1 else "")
            facts["samplers"][name] = kind; keep.add(vid)
        elif sc == 2 and t in structs:
            keep.add(vid); keep.add(t)
            for k in range(len(structs[t])):
                facts["uniforms"][members[t].get(k, "?")] = mdeco[t].get((k, 35), -1)
            facts["block_name"] = names.get(t, "")
    if not strip:
        return blob, facts
    out = w[:5]
    for op, a in ins:
        if op in DROP:
            continue
        if op == OP_NAME and a[0] not in keep:
            continue
        if op == OP_MEMBER_NAME and a[0] not in keep:
            continue
        out.append(((len(a) + 1) << 16) | op)
        out.extend(a)
    return struct.pack("<%dI" % len(out), *out), facts


def compile_one(job):
    idx, stage, text, work, compiler = job
    src, why = transform(stage, text)
    if src is None:
        return idx, None, why, None
    path = os.path.join(work, "s%05d.%s" % (idx, stage))
    spv = path + ".spv"
    with open(path, "wb") as f:
        f.write(src)
    r = subprocess.run([compiler, "-V", "-R", "--aml", "--amb", "-S", stage, "-o", spv, path], capture_output=True, text=True, errors="replace")
    os.unlink(path)
    if r.returncode != 0 or not os.path.exists(spv):
        msg = [l for l in (r.stdout + r.stderr).splitlines() if l.startswith("ERROR")]
        return idx, None, re.sub(r"\S*s\d{5}\.(vert|frag):\d+", "", msg[0] if msg else "compiler exit %d" % r.returncode)[:200], None
    blob = open(spv, "rb").read()
    os.unlink(spv)
    try:
        small, facts = spv_interface(blob)
    except ValueError as e:
        return idx, None, str(e), None
    facts["raw"] = len(blob)
    return idx, small, None, facts


def gather(sources):
    """[(stage, text bytes)] from archives and folders, each different text once."""
    from shader_census import archive_entries
    seen, out = set(), []
    def add(text):
        if text in seen:
            return
        seen.add(text)
        out.append(("vert" if b"gl_Position" in text else "frag", text))
    for src in sources:
        if os.path.isdir(src):
            for name in sorted(os.listdir(src)):
                if name.endswith((".vert", ".frag", ".glsl")):
                    add(open(os.path.join(src, name), "rb").read())
            continue
        for data in archive_entries(src):
            if data is None:
                continue
            i = data.find(b"#version")
            if i < 0 or i > 4096:
                continue
            ls = data.rfind(b"\n", 0, i) + 1
            if data[ls:i].strip(b" \t"):
                continue
            text = data[ls:]
            end = text.find(b"\0")
            if end >= 0:
                text = text[:end]
            add(text)
    return out


def pack(out_path, report_path, sources):
    compiler = os.environ.get("GLSLANG", "glslangValidator")
    shaders = gather(sources)
    rep = open(report_path, "w")
    def say(*a):
        print(*a, file=rep); rep.flush()
    say("shader texts (each different text once): %d (%d vertex, %d fragment), %d bytes of text"
        % (len(shaders), sum(1 for s, _ in shaders if s == "vert"), sum(1 for s, _ in shaders if s == "frag"), sum(len(t) for _, t in shaders)))
    v = subprocess.run([compiler, "--version"], capture_output=True, text=True, errors="replace").stdout.splitlines()
    say("compiler: %s" % (v[0] if v else "?"))
    done = {}
    fails = collections.Counter()
    with tempfile.TemporaryDirectory() as work:
        jobs = [(i, s, t, work, compiler) for i, (s, t) in enumerate(shaders)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(2, os.cpu_count() or 2)) as ex:
            for idx, spv, why, facts in ex.map(compile_one, jobs):
                if spv is None:
                    fails[(shaders[idx][0], why)] += 1
                else:
                    done[idx] = (spv, facts)
    say("turned into Vulkan SPIR-V: %d of %d" % (len(done), len(shaders)))
    for (stage, why), n in fails.most_common(30):
        say("  not converted: %d %s shaders: %s" % (n, stage, why))
    # the pack
    table, blobs, off = [], [], 0
    hashes = set()
    for idx in sorted(done):
        spv, facts = done[idx]
        h = fnv64_fast(name_part(shaders[idx][1]))
        if h in hashes:
            say("  two different texts with the same hash %016x: the second is left out" % h)
            continue
        hashes.add(h)
        z = zlib.compress(spv, 9)
        table.append((h, off, len(z), len(spv), 0 if shaders[idx][0] == "vert" else 1))
        blobs.append(z)
        off += len(z)
    table.sort()
    with open(out_path, "wb") as f:
        f.write(b"VKSP0001" + struct.pack("<I", len(table)))
        for h, o, zs, s, st in table:
            f.write(struct.pack("<QIIII", h, o, zs, s, st))
        f.write(b"".join(blobs))
    say("pack: %d shaders, %d bytes (SPIR-V as the compiler wrote it: %d bytes; without debugging data: %d; packed: %d)"
        % (len(table), os.path.getsize(out_path), sum(f["raw"] for _, f in done.values()), sum(len(s) for s, _ in done.values()), off))
    # what the renderer has to deal with
    vin, fout, kinds, vout = collections.Counter(), collections.Counter(), collections.Counter(), collections.Counter()
    max_block = [0, 0]; max_samp = [0, 0]; max_in = 0; max_vary = 0; uni = collections.Counter(); blocks = collections.Counter()
    for idx, (spv, f) in done.items():
        st = 0 if shaders[idx][0] == "vert" else 1
        if st == 0:
            vin.update(f["in"].keys()); max_in = max(max_in, len(f["in"])); max_vary = max(max_vary, len(f["out"])); vout.update(f["out"].keys())
        else:
            fout[" ".join(sorted(f["out"].keys())) or "(none)"] += 1
        kinds.update(f["samplers"].values())
        max_samp[st] = max(max_samp[st], len(f["samplers"]))
        offs = [o for o in f["uniforms"].values() if o >= 0]
        max_block[st] = max(max_block[st], (max(offs) + 16) if offs else 0)
        uni[len(f["uniforms"])] += 1
        blocks[f.get("block_name", "(no block)")] += 1
    say("")
    say("what the renderer has to offer, over all converted shaders:")
    say("  inputs of vertex shaders (name: shaders): " + ", ".join("%s: %d" % kv for kv in vin.most_common(40)))
    say("  most inputs in one vertex shader: %d; most outputs of one vertex shader: %d; different output names: %d" % (max_in, max_vary, len(vout)))
    say("  outputs of fragment shaders (set of names: shaders): " + ", ".join("%s: %d" % kv for kv in fout.most_common(12)))
    say("  sampler kinds (kind: uses): " + ", ".join("%s: %d" % kv for kv in kinds.most_common()))
    say("  most samplers in one shader: vertex %d, fragment %d" % (max_samp[0], max_samp[1]))
    say("  block of loose uniforms, name: " + ", ".join("%s: %d" % kv for kv in blocks.most_common(5)))
    say("  largest block of loose uniforms, bytes (to the last member): vertex %d, fragment %d" % (max_block[0], max_block[1]))
    say("  shaders by number of loose uniforms: " + ", ".join("%d: %d" % kv for kv in sorted(uni.items())[:60]))
    say("RESULT vulkan shaders: %d of %d converted" % (len(done), len(shaders)))
    rep.close()
    return 0


if __name__ == "__main__":
    if len(sys.argv) >= 5 and sys.argv[1] == "pack":
        sys.exit(pack(sys.argv[2], sys.argv[3], sys.argv[4:]))
    sys.exit(__doc__)

#!/usr/bin/env python3
"""Where the game's own renderer is, as far as the executable and a run can tell. Text reports only.

  render_map.py rtti <game.exe> <out dir>
      Reads the C++ type information the compiler left in the executable (class names, their tables of virtual
      functions, their base classes) and lists the classes that belong to drawing. Writes render-classes.txt
      (for people) and render-vtables.txt (class | slot | address of the function, for render_map.py join).
  render_map.py sites <app log> <symbols of libets2.so (nm -n)> <out dir>
      With RECOMP_GL_MAP=1 the runtime logs every place of the game that called an OpenGL function
      (runtime/win32_ext.c). This turns the places into the list of the game's functions that call OpenGL:
      that set is the game's OpenGL renderer. Writes render-sites.txt.
  render_map.py join <render-vtables.txt> <render-sites.txt> <out file>
      Which classes the functions that call OpenGL belong to.
  render_map.py args <app log> <out file>
      The values the game gave to the OpenGL functions, what the library under it answered, its extensions and the
      functions the game asked for by name (all logged with RECOMP_GL_MAP=1): what a renderer of our own must offer.
  render_map.py shaders <folder with the shader texts the game sent> <archive.scs> <out file>
      Are the texts the game hands to OpenGL the texts kept in its archive, byte for byte? Counts only.
"""
import bisect, collections, os, re, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "lifter"))

WORDS = re.compile(r"(?i)(^|[_:<, ])(gl|ogl|opengl|dx11|dx9|d3d|d3d11|dx|gfx|render|renderer|shader|texture|vertex|index|buffer|device|vulkan|vk|"
                   r"material|effect|framebuffer|sampler|pipeline|draw|mesh|geometry)([_:>, ]|\d|$)")


def plain(mangled):
    """.?AVname@inner@outer@@ -> outer::inner::name (templates and the like stay as they are)."""
    m = re.match(r"\.\?A[VUW]([A-Za-z0-9_@$?]+)@@$", mangled)
    if not m or "?" in m.group(1) or "$" in m.group(1):
        return mangled
    return "::".join(reversed(m.group(1).split("@")))


def rtti(exe, out):
    from pe import PE
    data = open(exe, "rb").read()
    pe = PE(data)
    base = pe.image_base
    secs = pe.sections
    def blob(s):
        return data[s.raw_off:s.raw_off + min(s.raw_size, s.vsize)]
    # 1. type descriptors: the name ".?AV...@@" stands 16 bytes after the start of the descriptor
    td = {}
    for s in secs:
        b = blob(s)
        for m in re.finditer(rb"\.\?A[VU][\x21-\x7e]{1,400}?@@\x00", b):
            td[s.va + m.start() - 16] = m.group(0)[:-1].decode("ascii", "replace")
    os.makedirs(out, exist_ok=True)
    rep = open(os.path.join(out, "render-classes.txt"), "w")
    def say(*a):
        print(*a, file=rep)
    say("classes with type information in the executable: %d" % len(td))
    if not td:
        say("the executable carries no C++ type information: nothing to list")
        rep.close()
        open(os.path.join(out, "render-vtables.txt"), "w").close()
        return
    # 2. object locators: signature 1, then offsets, the descriptor, the hierarchy, and their own address
    col = {}          # rva of the locator -> (rva of the type descriptor, offset inside the object, rva of the hierarchy)
    for s in secs:
        if s.executable:
            continue
        b = blob(s)
        for off in range(0, len(b) - 24, 4):
            if b[off:off + 4] != b"\x01\x00\x00\x00":
                continue
            sig, ofs, cd, ptd, pcd, pself = struct.unpack_from("<6I", b, off)
            if pself == s.va + off and ptd in td:
                col[pself] = (ptd, ofs, pcd)
    # 3. tables of virtual functions: the 8 bytes before a table hold the address of its locator
    vt = collections.defaultdict(list)       # rva of the type descriptor -> [(offset in the object, [function addresses])]
    for s in secs:
        if s.executable:
            continue
        b = blob(s)
        vals = struct.unpack_from("<%dQ" % (len(b) // 8), b, 0)
        i = 0
        while i < len(vals):
            r = vals[i] - base
            if vals[i] > base and r in col:
                fns = []
                j = i + 1
                while j < len(vals) and pe.is_code(vals[j]) and not (vals[j] > base and (vals[j] - base) in col):
                    fns.append(vals[j])
                    j += 1
                vt[col[r][0]].append((col[r][1], fns))
                i = j
            else:
                i += 1
    # 4. base classes
    def bases(ptd):
        for r, (t, ofs, pcd) in col.items():
            if t != ptd:
                continue
            try:
                n = pe.u32(pcd + 8)
                arr = pe.u32(pcd + 12)
                names = []
                for k in range(min(n, 40)):
                    b_td = pe.u32(pe.u32(arr + 4 * k))
                    if b_td in td and b_td != ptd:
                        names.append(plain(td[b_td]))
                return names
            except Exception:
                return []
        return []
    all_fns = set()
    for lst in vt.values():
        for _, fns in lst:
            all_fns.update(fns)
    say("classes that have a table of virtual functions: %d; tables: %d; different functions in them: %d"
        % (len(vt), sum(len(v) for v in vt.values()), len(all_fns)))
    rows = []
    for ptd, name in td.items():
        p = plain(name)
        b = bases(ptd)
        if WORDS.search(p) or any(WORDS.search(x) for x in b):
            slots = sum(len(f) for _, f in vt.get(ptd, []))
            rows.append((p, slots, b, ptd))
    rows.sort()
    say("classes whose name, or the name of a base class, speaks of drawing: %d" % len(rows))
    if len(td) < 2000:
        # few classes: the program was built without type information for its own classes; show whose classes these are
        groups = collections.Counter()
        for n in td.values():
            p = plain(n)
            groups[p.split("::")[0] if "::" in p else ("(no namespace) " + p.split("<")[0][:28])] += 1
        say("whose classes these are (namespace: count): " + ", ".join("%s: %d" % kv for kv in groups.most_common(40)))
    kinds = collections.Counter()
    for p, slots, b, _ in rows:
        low = p.lower()
        kinds["OpenGL in the name" if re.search(r"(^|[_:])(gl|ogl|opengl)([_:]|\d|$)", low) else
              "Direct3D in the name" if re.search(r"(^|[_:])(dx11|dx9|d3d11|d3d|dx)([_:]|\d|$)", low) else "neither"] += 1
    for k, v in sorted(kinds.items()):
        say("  %s: %d" % (k, v))
    say("")
    say("class | virtual functions | base classes")
    for p, slots, b, _ in rows[:900]:
        say("%s | %d | %s" % (p[:110], slots, ", ".join(x[:60] for x in b[:6]) or "-"))
    if len(rows) > 900:
        say("... %d more" % (len(rows) - 900))
    # base classes shared by an OpenGL class and a Direct3D class: the interface both renderers implement
    by_base = collections.defaultdict(lambda: [set(), set()])
    for p, slots, b, _ in rows:
        low = p.lower()
        which = 0 if re.search(r"(^|[_:])(gl|ogl|opengl)([_:]|\d|$)", low) else 1 if re.search(r"(^|[_:])(dx11|d3d11|d3d|dx)([_:]|\d|$)", low) else -1
        if which < 0:
            continue
        for x in b:
            by_base[x][which].add(p)
    say("")
    say("base classes that both an OpenGL class and a Direct3D class derive from (the interface the two renderers share):")
    name_to_td = {plain(n): t for t, n in td.items()}
    shared = [(x, g, d) for x, (g, d) in by_base.items() if g and d]
    for x, g, d in sorted(shared):
        slots = sum(len(f) for _, f in vt.get(name_to_td.get(x, -1), []))
        say("  %s | %d virtual functions | OpenGL: %s | Direct3D: %s" % (x[:90], slots, ", ".join(sorted(g))[:160], ", ".join(sorted(d))[:160]))
    if not shared:
        say("  none found by name")
    rep.close()
    with open(os.path.join(out, "render-vtables.txt"), "w") as f:
        for p, slots, b, ptd in rows:
            for ofs, fns in vt.get(ptd, []):
                for k, a in enumerate(fns):
                    f.write("%s|%d|%d|%#x\n" % (p, ofs, k, a))


def sites(log, syms, out):
    starts = []
    for line in open(syms, errors="replace"):
        p = line.split()
        if len(p) >= 3 and p[2].startswith("f_"):
            try:
                a = int(p[2][2:], 16)
            except ValueError:
                continue
            if 0x140000000 <= a < 0x150000000:
                starts.append(a)
    starts = sorted(set(starts))
    seen = {}            # (name, ret) -> calls
    dump = None
    for line in open(log, errors="replace"):
        if not line.startswith("[glmap] "):
            continue
        p = line.split()
        if p[1] == "site" and len(p) >= 4:
            seen.setdefault((p[2], int(p[3], 16)), 0)
        elif p[1] == "dump" and p[2] == "begin:":
            dump = {}
        elif p[1] == "count" and len(p) >= 5 and dump is not None:
            dump[(p[2], int(p[3], 16))] = int(p[4])
    if dump:
        for k, v in dump.items():
            seen[k] = v
    os.makedirs(out, exist_ok=True)
    rep = open(os.path.join(out, "render-sites.txt"), "w")
    def say(*a):
        print(*a, file=rep)
    say("places of the game that called an OpenGL function in this run: %d" % len(seen))
    if not seen:
        say("no [glmap] line in the log (RECOMP_GL_MAP was not set, or the game did not get to draw)")
        rep.close()
        return
    fn = collections.defaultdict(lambda: [0, 0, set()])       # function start -> [places, calls, OpenGL names]
    gl = collections.Counter()
    gl_sites = collections.Counter()
    lost = 0
    for (name, ret), calls in seen.items():
        i = bisect.bisect_right(starts, ret) - 1
        if i < 0 or ret - starts[i] > (1 << 20):
            lost += 1
            continue
        e = fn[starts[i]]
        e[0] += 1
        e[1] += calls
        e[2].add(name)
        gl[name] += calls
        gl_sites[name] += 1
    size = {}
    for a in fn:
        i = bisect.bisect_right(starts, a)
        size[a] = (starts[i] - a) if i < len(starts) else 0
    say("functions of the game those places are in: %d (of %d functions in the recompiled game); places not inside a known function: %d"
        % (len(fn), len(starts), lost))
    say("size of those functions in the original executable: %d bytes of x86-64 code (to the start of the next function)" % sum(size.values()))
    say("different OpenGL functions called: %d; calls counted at the last count in the log: %d" % (len(gl), sum(gl.values())))
    say("")
    say("OpenGL function | places that call it | calls")
    for name, n in sorted(gl.items(), key=lambda kv: (-kv[1], kv[0])):
        say("%s | %d | %d" % (name, gl_sites[name], n))
    say("")
    say("function of the game (address in the original executable) | bytes | places | calls | OpenGL functions it calls")
    for a in sorted(fn):
        e = fn[a]
        say("%#x | %d | %d | %d | %s" % (a, size[a], e[0], e[1], " ".join(sorted(e[2]))))
    rep.close()


def join(vtables, sites_file, out):
    owner = collections.defaultdict(list)
    for line in open(vtables, errors="replace"):
        p = line.rstrip("\n").split("|")
        if len(p) == 4:
            owner[int(p[3], 16)].append((p[0], int(p[2])))
    rows = []
    for line in open(sites_file, errors="replace"):
        p = [x.strip() for x in line.split("|")]
        if len(p) == 5 and p[0].startswith("0x"):
            rows.append((int(p[0], 16), int(p[1]), int(p[3]), p[4]))
    per = collections.defaultdict(lambda: [0, 0, 0])
    direct = 0
    with open(out, "w") as f:
        for a, size, calls, names in rows:
            o = owner.get(a)
            if o:
                direct += 1
                for cls, slot in o[:1]:
                    per[cls][0] += 1
                    per[cls][1] += size
                    per[cls][2] += calls
        f.write("functions of the game that call OpenGL: %d; of them, entries of a class's table of virtual functions: %d "
                "(the others are called by those, or are not virtual)\n\n" % (len(rows), direct))
        f.write("class | of its virtual functions, how many call OpenGL | bytes | calls\n")
        for cls, (n, size, calls) in sorted(per.items(), key=lambda kv: -kv[1][2]):
            f.write("%s | %d | %d | %d\n" % (cls, n, size, calls))


def args(log, out):
    last, cur = {}, None
    facts = collections.OrderedDict()
    procs, shaders = {}, {}
    for line in open(log, errors="replace"):
        if not line.startswith("[glmap] "):
            continue
        p = line.split()
        k = p[1]
        if k == "dump" and p[2] == "begin:":
            cur = {}
        elif k == "dump" and p[2] == "end":
            if cur:
                last = cur
            cur = None
        elif k == "args" and cur is not None and len(p) >= 4:
            cur[(p[2], tuple(p[3:-1]))] = int(p[-1][1:])
        elif k in ("int", "float", "string", "ext-count"):
            facts[" ".join(p[1:3])] = " ".join(p[1:])
        elif k == "ext":
            facts.setdefault("ext", set()).update(p[2:])
        elif k == "proc" and len(p) >= 4:
            procs[p[2]] = p[3]
        elif k == "shader" and len(p) >= 4:
            shaders[p[2]] = int(p[3])
    with open(out, "w") as f:
        f.write("values the game gave to OpenGL functions (function | values of the watched arguments, see g_glc_spec in runtime/win32_ext.c | calls)\n")
        if not last:
            f.write("no count in the log\n")
        for (name, vals), n in sorted(last.items(), key=lambda kv: (kv[0][0], -kv[1])):
            f.write("%s | %s | %d\n" % (name, " ".join(vals) or "-", n))
        f.write("\nwhat the library under the game answered (glGetIntegerv / glGetFloatv / glGetString: name of the value, then the answer)\n")
        for k, v in facts.items():
            if k != "ext":
                f.write(v + "\n")
        ext = sorted(facts.get("ext", ()))
        f.write("\nextensions the library offers: %d\n" % len(ext))
        for i in range(0, len(ext), 6):
            f.write("  " + " ".join(ext[i:i + 6]) + "\n")
        f.write("\nfunctions the game asked for by name (wglGetProcAddress): %d, of them not available: %d\n" % (len(procs), sum(1 for v in procs.values() if v == "0")))
        names = sorted(procs)
        for i in range(0, len(names), 5):
            f.write("  " + " ".join(n + ("" if procs[n] == "1" else "(NO)") for n in names[i:i + 5]) + "\n")
        f.write("\nshader texts the game sent: %d different, %d bytes together (smallest %d, largest %d)\n"
                % (len(shaders), sum(shaders.values()), min(shaders.values() or [0]), max(shaders.values() or [0])))


def shaders(folder, archive, out):
    from shader_census import archive_entries
    files = {}                       # text -> how many archive entries hold it
    raw_tail = collections.Counter()
    n_entries = 0
    for data in archive_entries(archive):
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
        raw_tail["text ends the entry" if end < 0 or end == len(text) - 1 else "more data after the text"] += 1
        if end >= 0:
            text = text[:end]
        files[text] = files.get(text, 0) + 1
        n_entries += 1
    seen = []
    for name in sorted(os.listdir(folder)):
        if name.endswith(".glsl"):
            seen.append(open(os.path.join(folder, name), "rb").read())
    kinds = collections.Counter()
    stages = collections.Counter()
    for t in seen:
        stages["vertex (writes gl_Position)" if b"gl_Position" in t else "fragment"] += 1
        t0 = t.rstrip(b"\0")
        if t in files or t0 in files:
            kinds["byte for byte the text of an archive entry"] += 1
            continue
        hit = None
        for ft in files:
            if len(ft) >= 64 and ft in t0:
                hit = "an archive text with %d bytes before it and %d bytes after it" % (t0.find(ft), len(t0) - t0.find(ft) - len(ft))
                break
            if len(t0) >= 64 and t0 in ft:
                hit = "a part of an archive text"
                break
        kinds[hit or "not found in the archive"] += 1
    with open(out, "w") as f:
        f.write("shader texts in %s: %d entries, %d different texts; %s\n" % (os.path.basename(archive), n_entries, len(files), ", ".join("%s: %d" % kv for kv in raw_tail.items())))
        f.write("shader texts the game handed to OpenGL in this session: %d different (%s)\n" % (len(seen), ", ".join("%s: %d" % kv for kv in stages.items())))
        for k, v in kinds.most_common(40):
            f.write("  %d: %s\n" % (v, k))
        same = kinds["byte for byte the text of an archive entry"]
        f.write("RESULT shader texts: %d of %d are byte for byte a text of the archive\n" % (same, len(seen)))


if __name__ == "__main__":
    if len(sys.argv) >= 4 and sys.argv[1] == "args":
        args(sys.argv[2], sys.argv[3]); sys.exit(0)
    if len(sys.argv) >= 5 and sys.argv[1] == "shaders":
        shaders(sys.argv[2], sys.argv[3], sys.argv[4]); sys.exit(0)
    if len(sys.argv) >= 4 and sys.argv[1] == "rtti":
        rtti(sys.argv[2], sys.argv[3])
    elif len(sys.argv) >= 5 and sys.argv[1] == "sites":
        sites(sys.argv[2], sys.argv[3], sys.argv[4])
    elif len(sys.argv) >= 5 and sys.argv[1] == "join":
        join(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)

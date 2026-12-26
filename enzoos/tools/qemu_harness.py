# q.py — harness QEMU para o EnzoOS (reconstruído)
# QEMU roda com cwd=/tmp/qb: comandos HMP (pmemsave/screendump) exigem
# paths RELATIVOS. ISO/disco absolutos. Teclado via QMP send-key com
# hold-time (poll PS/2 do kernel = 50 ms).
import subprocess, time, os, socket, json, struct

QEMU = "/home/user/5/enzoos/tools/toolchain/bin/qemu-system-x86_64"
DIR = "/tmp/qb"

class Q:
    def __init__(self, iso, disk, mem="512"):
        self.dir = DIR
        os.makedirs(self.dir, exist_ok=True)
        for f in ("serial-enz.log", "qmp.sock", "hmp.sock", "qemu.err"):
            try: os.unlink(os.path.join(self.dir, f))
            except OSError: pass
        cmd = [QEMU,
               "-m", mem,
               "-L", os.path.join(self.dir, "bios"),
               "-vga", "std",
               "-cdrom", os.path.abspath(iso),
               "-drive", "file=%s,format=raw,if=none,id=hd0" % os.path.abspath(disk),
               "-device", "ahci,id=ahci",
               "-device", "ide-hd,drive=hd0,bus=ahci.0",
               "-serial", "file:serial-enz.log",
               "-qmp", "unix:qmp.sock,server,nowait",
               "-monitor", "unix:hmp.sock,server,nowait",
               "-display", "none"]
        self.errf = open(os.path.join(self.dir, "qemu.err"), "wb")
        self.p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                  stderr=self.errf, cwd=self.dir)
        # QMP
        self.qmp = self._sock("qmp.sock", 10.0)
        if self.qmp:
            self.qmpf = self.qmp.makefile("rw")
            self.qmpf.readline()  # saudação
            self.cmd("qmp_capabilities")
        # HMP
        self.hmp_sock = self._sock("hmp.sock", 10.0)
        if self.hmp_sock:
            self.hmpf = self.hmp_sock.makefile("rw")
            time.sleep(0.3)
            try:
                self.hmpf.readline()
            except Exception:
                pass

    # ---------------- soquetes ----------------
    def _sock(self, name, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(os.path.join(self.dir, name))
                return s
            except OSError:
                time.sleep(0.1)
        raise RuntimeError("sem socket " + name)

    # ---------------- QMP ----------------
    def cmd(self, execute, **args):
        msg = {"execute": execute}
        if args: msg["arguments"] = args
        self.qmpf.write(json.dumps(msg) + "\n")
        self.qmpf.flush()
        while True:
            line = self.qmpf.readline()
            if not line:
                return None
            try:
                r = json.loads(line)
            except ValueError:
                continue
            if "return" in r or "error" in r:
                return r

    # qcodes QMP inválidas que aparecem em scripts antigos -> nomes corretos
    QCODE_ALIAS = {"enter": "ret", "space": "spc", "return": "ret"}

    def key(self, k, hold=90):
        """QMP send-key com hold-time: o kernel faz poll PS/2 a 50 ms."""
        name = k
        mods = []
        parts = k.split("-")
        if len(parts) > 1:
            mods = parts[:-1]
            name = parts[-1]
        name = self.QCODE_ALIAS.get(name, name)
        mods = [self.QCODE_ALIAS.get(m, m) for m in mods]
        keys = [{"type": "qcode", "data": m} for m in mods] + \
               [{"type": "qcode", "data": name}]
        return self.cmd("send-key", keys=keys, **{"hold-time": hold})

    def keys(self, ks, delay=0.25):
        for k in ks:
            self.key(k)
            time.sleep(delay)

    # ---------------- HMP ----------------
    def hmp(self, cmdstr, wait=0.35):
        self.hmpf.write(cmdstr + "\n")
        self.hmpf.flush()
        time.sleep(wait)
        self.hmp_sock.setblocking(False)
        buf = b""
        try:
            while True:
                b = self.hmp_sock.recv(65536)
                if not b: break
                buf += b
        except BlockingIOError:
            pass
        self.hmp_sock.setblocking(True)
        self.hmpf  # mantem arquivo aberto
        return buf.decode("latin1")

    # ---------------- memória ----------------
    def memread(self, addr, size, relname):
        try: os.unlink(os.path.join(self.dir, relname))
        except OSError: pass
        self.hmp("pmemsave 0x%X %d %s" % (addr, size, relname))
        p = os.path.join(self.dir, relname)
        for _ in range(80):
            time.sleep(0.08)
            try:
                if os.path.getsize(p) >= size:
                    return open(p, "rb").read()
            except OSError:
                pass
        raise RuntimeError("pmemsave falhou p/ " + relname)

    def _gfx_find(self):
        """Localiza o struct gfx (w,h,pitch,lfb,shadow) no .kdata.
        Endereço do struct muda a cada rebuild — escaneia pela assinatura
        (w=640, h=480, pitch=2560) em vez de confiar em VA fixo."""
        blob = self.memread(0x100000, 0x40000, "kd.bin")
        sig = struct.pack("<III", 640, 480, 2560)
        i = blob.find(sig)
        if i < 0:
            return None
        st = blob[i:i+28]
        w, h, pitch = struct.unpack_from("<III", st, 0)
        lfb, shadow = struct.unpack_from("<QQ", st, 12)
        return w, h, pitch, shadow

    def shot(self, relname):
        """Screenshot via shadow buffer: struct 28B (w,h,pitch,lfb,shadow).
        Localiza o struct por assinatura em .kdata (VA muda a cada rebuild)."""
        info = self._gfx_find()
        if info is None:
            raise RuntimeError("struct gfx não encontrado em .kdata")
        w, h, pitch, shadow = info
        data = self.memread(shadow, pitch * h, "shadowraw.bin")
        out = bytearray()
        for y in range(h):
            row = data[y*pitch:(y+1)*pitch]
            for x in range(w):
                v = struct.unpack_from("<I", row, x*4)[0] & 0xFFFFFF
                out += bytes(((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF))
        open(os.path.join(self.dir, relname), "wb").write(
            b"P6\n%d %d\n255\n" % (w, h) + bytes(out))
        return relname

    # ---------------- serial / vida ----------------
    def serial_tail(self, n=2000):
        try:
            d = open(os.path.join(self.dir, "serial-enz.log"), "rb").read()
            return d[-n:].decode("latin1")
        except OSError:
            return ""

    def wait_serial(self, text, timeout=30):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if text in self.serial_tail(4000):
                return True
            time.sleep(0.3)
        return False

    def alive(self):
        return self.p.poll() is None

    def kill(self):
        try: self.p.terminate()
        except Exception: pass
        time.sleep(0.5)
        try: self.p.kill()
        except Exception: pass
        try: self.p.wait(timeout=5)
        except Exception: pass
        for f in (self.qmp, self.hmp_sock):
            try: f.close()
            except Exception: pass
        try: self.errf.close()
        except Exception: pass


# ---------------- imagens ----------------
def png_pixels(path):
    """PPM P6 -> (w, h, bytes RGB)"""
    d = open(path, "rb").read()
    if not d.startswith(b"P6"):
        raise ValueError("nao é PPM: " + path)
    parts = d.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def count(data, rgb):
    """conta pixels 0xRRGGBB num buffer RGB"""
    r, g, b = (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF
    n = 0
    for i in range(0, len(data), 3):
        if data[i] == r and data[i+1] == g and data[i+2] == b:
            n += 1
    return n

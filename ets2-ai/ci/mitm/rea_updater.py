#!/usr/bin/env python3
"""REA do online_updater.exe (SCS) — alvo: a allowlist de CERTIFICATOS.

Run 50407189061: o updater passou do Welcome (lanes), baixou o master.scsc
pela ponte HTTP:80 (200/2834) e TRAVOU no canal:
  "[download] server certificate is not among the allowed ones"
  -> code 17 ssl_error -> Initialization failed: 15 (channel_download_error)
Ou seja: CERT PINNING. Este script cata no binario:
  - strings (ascii+utf16) por categoria (cert/ssl/pin/allow/http/sii/scsc...)
  - vizinhos da mensagem de pinning (mensagens/paths da allowlist)
  - certificados DER embutidos (magic 30 82 + tbs SEQ + PKCS OID) ->
    salvos em rea-updater-certs/*.der + fingerprint sha256
  - blocos PEM (-----BEGIN)
  - arquivos cert-like no diretorio do jogo
Uso: python rea_updater.py <exe> [<exe> ...]   (stdout -> rea-updater.log)
"""
import hashlib
import os
import re
import sys
from pathlib import Path

KW = {
    "PIN": re.compile(r"(not among|allow|pin|fingerprint|trusted|verif|"
                      r"certificate|cert\b|issuer|subject|x509|pem|crt|der\b)",
                      re.I),
    "URL": re.compile(r"(https?://|scssoft|scsc|channels?|patches?|"
                      r"diff_|updater|mirror|host|url)", re.I),
    "SII": re.compile(r"(sii|config|settings|option|param|torrent|proxy|"
                      r"channel_name|http_only|no_ssl|verify)", re.I),
    "ERR": re.compile(r"(error|fail|\[download\]|initializ)", re.I),
}
MAX_PER = 220


def ascii_strings(b, minlen=6):
    for m in re.finditer(rb"[\x20-\x7e]{%d,}" % minlen, b):
        yield m.start(), m.group().decode("ascii", "replace")


def utf16_strings(b, minlen=6):
    pat = rb"(?:[\x20-\x7e]\x00){%d,}" % minlen
    for m in re.finditer(pat, b):
        try:
            yield m.start(), m.group().decode("utf-16le")
        except Exception:
            pass


def find_pin_neighbors(b):
    """Offset da mensagem de pinning + strings num raio de 2 KB."""
    out = []
    for m in re.finditer(rb"not among the allowed", b):
        lo, hi = max(0, m.start() - 2048), min(len(b), m.end() + 2048)
        for off, s in ascii_strings(b[lo:hi]):
            out.append((lo + off, s))
    return out


def find_der_certs(b):
    """Certificate ::= SEQ { tbs SEQ { serial INTEGER .. }, sigAlg, sig }.
    Heuristica: 30 82 LL LL 30 82 (tbs) e OID PKCS (2a 86 48 86 f7 0d)
    dentro do bloco. Devolve (offset, der_bytes) deduplicado."""
    seen, out = set(), []
    for m in re.finditer(rb"\x30\x82", b):
        i = m.start()
        if i + 6 > len(b):
            continue
        try:
            ln = int.from_bytes(b[i + 2:i + 4], "big")
        except Exception:
            continue
        end = i + 4 + ln
        if end > len(b) or ln < 100:
            continue
        blob = b[i:end]
        if not blob.startswith(b"\x30\x82"):
            continue
        if blob[4:6] != b"\x30\x82":
            continue
        if b"\x2a\x86\x48\x86\xf7\x0d" not in blob:
            continue
        h = hashlib.sha256(blob).hexdigest()
        if h in seen:
            continue
        seen.add(h)
        out.append((i, blob))
    return out


def find_pem(b):
    out = []
    for m in re.finditer(rb"-----BEGIN [A-Z ]+-----", b):
        out.append(m.start())
    return out


def cert_like_files(root):
    p = Path(root)
    if not p.exists():
        return []
    pat = re.compile(r"(cert|\.pem$|\.crt$|\.cer$|\.key$|\.sii$|\.scsc$)",
                     re.I)
    out = []
    for f in p.rglob("*"):
        try:
            if f.is_file() and pat.search(f.name):
                out.append((str(f), f.stat().st_size))
        except Exception:
            pass
    return out[:80]


def main(argv):
    exes = argv[1:] or [r"C:\ets2demo\bin\win_x64\online_updater.exe"]
    outdir = Path("rea-updater-certs")
    outdir.mkdir(exist_ok=True)
    for exe in exes:
        print("=" * 70)
        print("EXE:", exe)
        try:
            b = Path(exe).read_bytes()
        except Exception as e:
            print("  (indisponivel: %r)" % e)
            continue
        print("  tamanho: %d bytes  sha256=%s" %
              (len(b), hashlib.sha256(b).hexdigest()[:32]))
        certs = find_der_certs(b)
        for n, (off, blob) in enumerate(certs):
            fp = hashlib.sha256(blob).hexdigest()
            fn = outdir / ("%s-%d-%d.der" %
                           (Path(exe).stem[:12], n, off))
            fn.write_bytes(blob)
            print("  CERT#%d off=0x%x len=%d sha256=%s -> %s" %
                  (n, off, len(blob), fp, fn))
        pems = find_pem(b)
        if pems:
            print("  PEM markers em offsets:", [hex(x) for x in pems[:10]])
        nb = find_pin_neighbors(b)
        if nb:
            print("  --- vizinhos da mensagem de pinning (2 KB):")
            for off, s in nb[:60]:
                print("    0x%08x %s" % (off, s[:110]))
        for cat, rx in KW.items():
            hits = []
            for off, s in ascii_strings(b):
                if rx.search(s):
                    hits.append((off, s))
            if not hits:
                for off, s in utf16_strings(b):
                    if rx.search(s):
                        hits.append((off, s + " [u16]"))
            print("  --- %s (%d):" % (cat, len(hits)))
            for off, s in hits[:MAX_PER]:
                print("    0x%08x %s" % (off, s[:110]))
    print("=" * 70)
    print("ARQUIVOS cert-like no diretorio do jogo:")
    for f, sz in cert_like_files(r"C:\ets2demo"):
        print("  %s (%d b)" % (f, sz))
    print("REA concluido.")


if __name__ == "__main__":
    sys.exit(main(sys.argv))

#!/usr/bin/env python3
"""v119.4: ponte MITM para o online_updater da SCS — DUAS PORTAS + STREAMING.

PROTOCOL DECODIFICADO (master.scsc do servidor real, lido por HTTP:80):
  /ets2updater/channels/<CHANNEL>.scsc          <- o updater pede por HTTPS:443
  /ets2updater/master.scsc                      <- HTTP:80 (e o canal tambem!)
  /ets2updater/patches/<DEST_HASH>/<SRC_HASH>.scsc      <- HTTP:80
  /ets2updater/diff_metadatas/<DIFF_HASH>.scsc          <- HTTP:80
  /ets2updater/diff_storage_infos/<DIFF_HASH>.scsc      <- HTTP:80
  /ets2updater/diff_containers/<CONTAINER_HASH>.scsc    <- HTTP:80
O TLS do vhost quebrou no servidor (SSL 35 para todos os stacks); a porta
80 responde 200 para TUDO. A ponte: https://127.0.0.1:443 (cert do repo) e
http://127.0.0.1:80 (plain), ambos repassando ao IP real por HTTP:80 — o
updater nem percebe.

Porta 80 no runner (run 50383346667): exclusao ADMINISTERED (deletavel) + http.sys (PID 4) em 0.0.0.0:80 — liberacao: delete excludedportrange + iplisten 127.0.0.2 + restart http. Antes: exclusao do WinNAT da WinError 10013 — tentamos bind,
se falhar: net stop winnat -> retry -> net start winnat (liberacao canonica
de porta em CI). Patches grandes: STREAMING (nunca carrega o arquivo todo
na RAM).

Lancada por WMI (Win32_Process.Create) pelo workflow: escapa do job object
do pwsh do step (a v119.1 morreu na transicao de steps).
"""
import http.server
import os
import socket
import socketserver
import ssl
import subprocess
import sys
import threading
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
TARGET_HOST = "update.scssoft.com"
REAL_IPS = os.environ.get("MITM_REAL_IPS", "188.68.35.202,188.68.34.209").split(",")
TLS_PORT = int(os.environ.get("MITM_TLS_PORT", "443"))
PLAIN_PORT = int(os.environ.get("MITM_PLAIN_PORT", "80"))
CHUNK = 262144
LOG = open(HERE / "mitm-bridge.log", "a", buffering=1)


def log(msg):
    LOG.write(time.strftime("[%H:%M:%S] ") + msg + "\n")


def _diag_ports():
    try:
        out = subprocess.run(
            ["netsh", "interface", "ipv4", "show", "excludedportrange",
             "protocol=tcp"], capture_output=True, text=True, timeout=30)
        log("excludedportrange:\n" + (out.stdout or out.stderr))
    except Exception as e:
        log(f"diag ports falhou: {e!r}")
    try:
        out = subprocess.run(["netstat", "-ano"], capture_output=True,
                             text=True, timeout=30)
        lines = [l for l in (out.stdout or "").splitlines()
                 if f":{PLAIN_PORT} " in l or f":{TLS_PORT} " in l]
        log("netstat 80/443:\n" + "\n".join(lines[:12]))
    except Exception as e:
        log(f"netstat falhou: {e!r}")


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def _fwd(self, send_body=True):
        try:
            n = int(self.headers.get("Content-Length") or 0)
        except Exception:
            n = 0
        body = self.rfile.read(n) if n else None
        port_used = self.server.server_address[1]
        log(f">> {self.command} {self.path} (porta {port_used})")
        err = None
        for ip in REAL_IPS:
            try:
                req = urllib.request.Request(
                    f"http://{ip}{self.path}", data=body, method=self.command)
                for k, v in self.headers.items():
                    if k.lower() in ("host", "connection", "content-length",
                                     "accept-encoding", "proxy-connection"):
                        continue
                    req.add_header(k, v)
                req.add_header("Host", TARGET_HOST)
                r = urllib.request.urlopen(req, timeout=300)
                clen = int(r.headers.get("Content-Length") or 0)
                self.send_response(r.status)
                for k, v in r.headers.items():
                    if k.lower() in ("transfer-encoding", "content-length",
                                     "connection"):
                        continue
                    self.send_header(k, v)
                self.send_header("Content-Length", str(clen))
                self.end_headers()
                sent = 0
                if send_body and self.command != "HEAD":
                    while True:
                        b = r.read(CHUNK)
                        if not b:
                            break
                        self.wfile.write(b)
                        sent += len(b)
                r.close()
                log(f"<< {r.status} {sent or clen} bytes via {ip} ({self.path})")
                if clen >= 8 * 1024 * 1024 or sent >= 8 * 1024 * 1024:
                    self.close_connection = True
                return
            except Exception as e:
                err = e
                log(f"-- {ip} falhou: {e!r}")
        try:
            self.send_response(502)
            self.send_header("Content-Length", "0")
            self.end_headers()
        except Exception:
            pass
        log(f"<< FAIL {err!r} ({self.path})")

    def do_GET(self):
        self._fwd()

    def do_POST(self):
        self._fwd()

    def do_HEAD(self):
        self._fwd(send_body=False)


class ThreadingServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def _run(cmd, t=90):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=t)
        return (r.returncode, (r.stdout or "") + (r.stderr or ""))
    except Exception as e:
        return (None, repr(e))


def _free_port80():
    """Run 50383346667: porta 80 tem EXCLUSAO 'administered' (netsh) E o
    http.sys (PID 4) escuta em 0.0.0.0:80. Liberacao, na ordem:
    1) deletar a exclusao administrada (admin pode);
    2) iplisten 127.0.0.2 => http.sys so escuta nesse IP;
    3) restart do servico http p/ valer;
    4) danca do winnat (exclusoes dinamicas).
    Logs de tudo em mitm-bridge.log (netsh http show servicestate antes)."""
    rc, out = _run(["netsh", "http", "show", "servicestate", "view=requestq"])
    log("http servicestate (antes):\n" + out[:2000])
    rc, out = _run(["netsh", "int", "ipv4", "delete", "excludedportrange",
                    "protocol=tcp", "startport=80", "numberofports=1"])
    log(f"delete excludedportrange 80: rc={rc} {out.strip()[:300]}")
    rc, out = _run(["netsh", "http", "add", "iplisten", "127.0.0.2"])
    log(f"iplisten 127.0.0.2: rc={rc} {out.strip()[:300]}")
    rc, out = _run(["net", "stop", "http", "/y"], t=180)
    log(f"net stop http /y: rc={rc} {out.strip()[:500]}")
    rc, out = _run(["net", "start", "http"], t=180)
    log(f"net start http: rc={rc} {out.strip()[:500]}")
    rc, out = _run(["net", "stop", "winnat"], t=90)
    log(f"net stop winnat: rc={rc} {out.strip()[:300]}")


def _bind_with_winnat(port):
    try:
        return ThreadingServer(("127.0.0.1", port), Handler)
    except PermissionError as e:
        log(f"bind :{port} recusado ({e!r}) — liberando a porta")
        _free_port80()
        time.sleep(3)
        try:
            srv = ThreadingServer(("127.0.0.1", port), Handler)
            try:
                subprocess.run(["net", "start", "winnat"], capture_output=True,
                               text=True, timeout=90)
            except Exception:
                pass
            log(f"bind :{port} OK depois da liberacao")
            return srv
        except Exception as ex:
            log(f"bind :{port} falhou MESMO liberado: {ex!r}")
            _diag_ports()
            return None


def heartbeat():
    while True:
        log("ponte viva")
        time.sleep(30)


def main():
    plain = _bind_with_winnat(PLAIN_PORT)
    if plain is not None:
        threading.Thread(target=plain.serve_forever, daemon=True).start()
        log(f"ponte PLAIN http://127.0.0.1:{PLAIN_PORT} -> http://{REAL_IPS}")
    else:
        log(f"!!! porta {PLAIN_PORT} indisponivel — seguindo SO com TLS "
            f"(o updater pode falhar no master.scsc http)")

    tls_srv = _bind_with_winnat(TLS_PORT)
    if tls_srv is None:
        log(f"!!! porta {TLS_PORT} indisponivel — ponte INUTIL (fatal)")
        return 1
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(HERE / "mitm-cert.pem"), str(HERE / "mitm-key.pem"))
    tls_srv.socket = ctx.wrap_socket(tls_srv.socket, server_side=True)
    threading.Thread(target=tls_srv.serve_forever, daemon=True).start()
    log(f"ponte TLS https://127.0.0.1:{TLS_PORT} (cert self-signed) -> http://{REAL_IPS}")

    threading.Thread(target=heartbeat, daemon=True).start()
    print(f"[mitm] ponte no ar: :{TLS_PORT} (tls) + "
          f"{':%d (plain)' % PLAIN_PORT if plain is not None else '(80 INDISPONIVEL)'}",
          flush=True)
    while True:
        time.sleep(3600)


if __name__ == "__main__":
    sys.exit(main())

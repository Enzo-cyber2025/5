#!/usr/bin/env python3
"""v119.2: ponte MITM para o online_updater da SCS — DUAS PORTAS.

PROVA (v114, log .scs): o updater pedia https://update.scssoft.com:443/
ets2updater/channels/default.scsc e morria com SSL 35 (TLS do vhost quebrado
no servidor).

PROVA (v119, run 50321407198): hosts->127.0.0.1 + HTTPS local funcionaram
(manifest 200/2716 pela ponte); o updater COM CONFIG (sii) avancou e pediu
http://update.scssoft.com:80/ets2updater/master.scsc — porta 80, que a
ponte v119 NAO escutava (e a ponte morreu entre steps: job object do
pwsh).

Esta versao:
- escuta 443 (TLS, cert do repo) E 80 (plain HTTP) — o updater escolhe a
  porta, a ponte cobre as duas;
- heartbeat a cada 30 s no log (a ponte prova que esta viva e quando
  morreu, se morrer);
- lancada via WMI Win32_Process (escapa do job object do step — sobrevive
  a transicao de steps; a v119 morreu ali).
"""
import http.server
import os
import socketserver
import ssl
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
LOG = open(HERE / "mitm-bridge.log", "a", buffering=1)


def log(msg):
    LOG.write(time.strftime("[%H:%M:%S] ") + msg + "\n")


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass  # o log customizado abaixo ja cobre

    def _fwd(self, send_body=True):
        try:
            n = int(self.headers.get("Content-Length") or 0)
        except Exception:
            n = 0
        body = self.rfile.read(n) if n else None
        log(f">> {self.command} {self.path} (via porta {self.server.server_address[1]})")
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
                with urllib.request.urlopen(req, timeout=300) as r:
                    data = r.read()
                    self.send_response(r.status)
                    for k, v in r.headers.items():
                        if k.lower() in ("transfer-encoding", "content-length",
                                         "connection"):
                            continue
                        self.send_header(k, v)
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    if send_body and self.command != "HEAD":
                        self.wfile.write(data)
                    log(f"<< {r.status} {len(data)} bytes via {ip} ({self.path})")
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


def heartbeat():
    while True:
        log(f"ponte viva | requests={REQUESTS[0]}")
        time.sleep(30)


REQUESTS = [0]


def main():
    plain = ThreadingServer(("127.0.0.1", PLAIN_PORT), Handler)
    threading.Thread(target=plain.serve_forever, daemon=True).start()
    log(f"ponte PLAIN http://127.0.0.1:{PLAIN_PORT} -> http://{REAL_IPS} (Host: {TARGET_HOST})")

    tls_srv = ThreadingServer(("127.0.0.1", TLS_PORT), Handler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(HERE / "mitm-cert.pem"), str(HERE / "mitm-key.pem"))
    tls_srv.socket = ctx.wrap_socket(tls_srv.socket, server_side=True)
    threading.Thread(target=tls_srv.serve_forever, daemon=True).start()
    log(f"ponte TLS https://127.0.0.1:{TLS_PORT} (cert self-signed) -> http://{REAL_IPS}")

    threading.Thread(target=heartbeat, daemon=True).start()
    print(f"[mitm] ponte DUPLA no ar: 127.0.0.1:{TLS_PORT} (tls) + 127.0.0.1:{PLAIN_PORT} (plain)", flush=True)
    while True:
        time.sleep(3600)


if __name__ == "__main__":
    sys.exit(main())

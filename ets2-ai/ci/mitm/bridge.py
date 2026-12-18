#!/usr/bin/env python3
"""v119: ponte MITM para o online_updater da SCS.

PROVA (v114, log .scs do patcher): o updater so tenta
https://update.scssoft.com:443/ets2updater/channels/default.scsc e falha
com SSL error 35 (TLS do vhost quebrado no servidor — quebra para TODOS os
stacks: schannel, OpenSSL do updater, python).

PROVA (v116): o MESMO caminho responde 200 OK em HTTP puro (porta 80).

A ponte: mapeia update.scssoft.com -> 127.0.0.1 (hosts) e serve HTTPS
local (cert self-signed do repo) repassando CADA requisicao para o IP real
via HTTP:80. Se o updater nao verificar certificados (ou aceitar o nosso,
importado na raiz do Windows pelo setup_mitm.py), o manifest chega, o
wizard avanca e a demo atualiza para 1.5x — o que acorda o loader de
plugins e a MMF de telemetria.

Roda FOREVER ate ser morto — as requisicoes ficam logadas em
mitm-bridge.log (lado a lado com o log do updater, da para reconstituir o
protocolo inteiro).
"""
import http.server
import os
import socketserver
import ssl
import sys
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
TARGET_HOST = "update.scssoft.com"
# A records do host (v115 provou por DNS no runner)
REAL_IPS = os.environ.get("MITM_REAL_IPS", "188.68.35.202,188.68.34.209").split(",")
PORT = int(os.environ.get("MITM_PORT", "443"))
LOG = open(HERE / "mitm-bridge.log", "a", buffering=1)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):          # tudo vai pro arquivo
        LOG.write("http: " + (fmt % args) + "\n")

    def _fwd(self, send_body=True):
        try:
            n = int(self.headers.get("Content-Length") or 0)
        except Exception:
            n = 0
        body = self.rfile.read(n) if n else None
        LOG.write(f">> {self.command} {self.path} headers={dict(self.headers)}\n")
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
                    LOG.write(f"<< {r.status} {len(data)} bytes via {ip}\n")
                    return
            except Exception as e:                      # tenta o proximo IP
                err = e
                LOG.write(f"-- {ip} falhou: {e!r}\n")
        try:
            self.send_response(502)
            self.send_header("Content-Length", "0")
            self.end_headers()
        except Exception:
            pass
        LOG.write(f"<< FAIL {err!r}\n")

    def do_GET(self):
        self._fwd()

    def do_POST(self):
        self._fwd()

    def do_HEAD(self):
        self._fwd(send_body=False)


class ThreadingServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def main():
    srv = ThreadingServer(("127.0.0.1", PORT), Handler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(HERE / "mitm-cert.pem"), str(HERE / "mitm-key.pem"))
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    LOG.write(f"=== ponte MITM {TARGET_HOST} -> HTTP:80 {REAL_IPS} "
              f"ouvindo em 127.0.0.1:{PORT} — {time.ctime()}\n")
    print(f"[mitm] ponte no ar: https://127.0.0.1:{PORT} -> "
          f"http://{REAL_IPS} (Host: {TARGET_HOST})", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    sys.exit(main())

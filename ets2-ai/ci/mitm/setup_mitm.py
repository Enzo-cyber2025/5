#!/usr/bin/env python3
"""v119: prepara o runner para a ponte MITM do updater.

1. hosts: update.scssoft.com -> 127.0.0.1 (o job roda elevado: HKLM/hosts OK)
2. importa o cert self-signed na raiz do Windows (best-effort — cobre o caso
   do updater verificar certificados contra o repositorio do sistema)
3. escreve C:\\ets2demo\\online_updater.sii com use_torrent: false (arquivos
   direto por HTTP — torrent na CI nao funciona e a ponte nao fala bittorrent)
"""
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent


def main():
    hosts = Path(r"C:\Windows\System32\drivers\etc\hosts")
    try:
        txt = hosts.read_text(encoding="utf-8", errors="replace")
    except Exception as e:
        print(f"[mitm] hosts ilegivel: {e!r}")
        txt = ""
    if "update.scssoft.com" in txt:
        print("[mitm] hosts ja aponta update.scssoft.com")
    else:
        with open(hosts, "a", encoding="utf-8") as f:
            f.write("\n127.0.0.1 update.scssoft.com\n")
        print("[mitm] hosts: update.scssoft.com -> 127.0.0.1 ADICIONADO")

    try:
        r = subprocess.run(
            ["certutil", "-addstore", "-f", "ROOT", str(HERE / "mitm-cert.pem")],
            capture_output=True, text=True, timeout=90)
        out = ((r.stdout or "") + (r.stderr or "")).strip()
        print(f"[mitm] certutil -addstore ROOT rc={r.returncode}: {out[:300]}")
    except Exception as e:
        print(f"[mitm] certutil falhou (best-effort): {e!r}")

    sii = ('SiiNunit\n'
           '{\n'
           'patcher_config : patcher.config {\n'
           ' channel: default\n'
           ' use_torrent: false\n'
           ' keep_downloaded_files: false\n'
           ' proxy_type: none\n'
           ' proxy_address: ""\n'
           ' proxy_port: 8080\n'
           '}\n'
           '\n'
           '}\n')
    p = Path(r"C:\ets2demo\online_updater.sii")
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(sii, encoding="utf-8")
    print("[mitm] online_updater.sii escrito (use_torrent: false)")
    print("[mitm] setup completo")


if __name__ == "__main__":
    main()

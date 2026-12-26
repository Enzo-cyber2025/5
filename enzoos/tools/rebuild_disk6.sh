#!/bin/bash
# =============================================================================
#  EnzoOS — tools/rebuild_disk6.sh
#  Reconstrói o disco ENZFS 8GB (disk6.img) com 6GB de conteúdo real navegável:
#  27 repos de fontes reais em /FONTES + 1085 apps em /APPS + demos + docs.
#
#  Requer: nasm + python3 + curl + qemu-system-x86_64 (tools/toolchain/bin).
#  Rede: codeload.github.com (tarballs) — todos os hosts abaixo são permitidos.
#
#  Saída: /tmp/disk6.img (8GB) — monte como AHCI + enzos.iso como CD no QEMU.
#  Tempo: ~10 min (download + addsrc dos 27 repos).
# =============================================================================
set -e
cd "$(dirname "$0")/.."   # enzoos/
export PATH="$PWD/tools/toolchain/bin:$PATH"
PY="python3"
OUT="${1:-/tmp/disk6.img}"
REPODIR="${2:-/tmp/repos}"

echo "== EnzoOS: rebuild disk6.img (8GB, 6GB conteúdo, 27 repos) =="

# ---- 1) build ISO + disco pequeno (apps/demos) ----
echo "[1/5] build enzos.iso + release/disk.img (apps)..."
bash build.sh >/dev/null 2>&1

# ---- 2) gerar 1085 apps .ENZ ----
echo "[2/5] gerar 1085 apps .ENZ (genapps+buildapps)..."
$PY tools/genapps.py apps/gen 1.15 >/dev/null 2>&1
$PY tools/buildapps.py 1.15 >/dev/null 2>&1

# popular release/disk.img com os apps
APPS_ARGS=""
for f in $(ls obj/apps/*.ENZ 2>/dev/null | sort); do
    APPS_ARGS="$APPS_ARGS APPS/$(basename "$f")=$f"
done
$PY tools/mkfs.py --blocks 8192 release/disk.img \
    LEIA.TXT=obj/LEIA.TXT ENZFS.TXT=demos/ENZFS.TXT \
    DEMOS/MANDEL.TXT=apps/mandel.enz $APPS_ARGS >/dev/null 2>&1

# ---- 3) init disk6 8GB + copy apps ----
echo "[3/5] init $OUT (8GB) + copy apps/demos..."
$PY tools/mkbigdisk.py init "$OUT" $((8*1024*1024*1024)) >/dev/null 2>&1
$PY tools/mkbigdisk.py copy "$OUT" release/disk.img >/dev/null 2>&1

# ---- 4) baixar 27 tarballs de repos reais ----
echo "[4/5] baixar 27 tarballs de codeload.github.com em $REPODIR..."
mkdir -p "$REPODIR"
declare -A R
R[LINUX]="torvalds/linux/v6.6"
R[LLVM]="llvm/llvm-project/llvmorg-17.0.6"
R[NODE]="nodejs/node/v21.5.0"
R[RUST]="rust-lang/rust/1.74.0"
R[TENSORFLOW]="tensorflow/tensorflow/v2.15.0"
R[GO]="golang/go/go1.21.5"
R[PYTHON]="python/cpython/v3.12.1"
R[EMACS]="emacs-mirror/emacs/emacs-29.3"
R[POSTGRES]="postgres/postgres/REL_16_1"
R[FFMPEG]="FFmpeg/FFmpeg/n6.1"
R[SYSTEMD]="systemd/systemd/v255"
R[CMAKE]="Kitware/CMake/v3.28.1"
R[GIT]="git/git/v2.43.0"
R[VIM]="vim/vim/v9.1.0000"
R[OPENSSL]="openssl/openssl/openssl-3.2.0"
R[PHP]="php/php-src/php-8.3.0"
R[MAGICK]="ImageMagick/ImageMagick/7.1.1-29"
R[CURL]="curl/curl/curl-8_5_0"
R[NGINX]="nginx/nginx/release-1.25.3"
R[REDIS]="redis/redis/7.2.3"
R[ZLIB]="madler/zlib/v1.3.1"
R[ANTLR]="Antlr/Antlr4/4.13.1"
R[JQ]="jqlang/jq/jq-1.7.1"
R[GIT2]="git/git/v2.44.0"
R[JQ2]="jqlang/jq/jq-1.7"
R[REDIS3]="redis/redis/7.4.0"
R[VIM2]="vim/vim/v9.1.0200"
pids=()
for name in "${!R[@]}"; do
  r="${R[$name]}"; owner_repo="${r%/*}"; tag="${r##*/}"
  out="$REPODIR/${name}.tgz"
  [ -s "$out" ] && continue
  ( curl -sL "https://codeload.github.com/$owner_repo/tar.gz/refs/tags/$tag" -o "$out" ) &
  pids+=($!)
done
wait

# ---- 5) addsrc de cada repo em /FONTES/REPO_NN ----
echo "[5/5] addsrc (extrai fontes -> /FONTES/REPO_NN, 600 arq/shard)..."
for tgz in "$REPODIR"/*.tgz; do
  [ -s "$tgz" ] || continue
  sz=$(stat -c%s "$tgz")
  [ "$sz" -lt 1000 ] && continue   # pula 404
  name=$(basename "$tgz" .tgz)
  # PHP/TENSORFLOW têm arquivos grandes: max_shard=600 evita "dir cheio (13 blocos)"
  $PY - "$name" "$tgz" "$OUT" <<'PYEOF'
import sys
sys.path.insert(0,"tools")
from mkbigdisk import Enz, do_addsrc
name, tgz, out = sys.argv[1], sys.argv[2], sys.argv[3]
e = Enz(out)
try:
    n, b, lim = do_addsrc(e, name, tgz, max_shard=600)
    print("  %-12s %6d arq %8.1f MB" % (name, n, b/2**20))
except Exception as ex:
    print("  %-12s ERRO: %s" % (name, ex))
PYEOF
done

echo
echo "== rebuild_disk6 CONCLUÍDO =="
$PY tools/mkbigdisk.py report "$OUT"
echo
echo "Monte no QEMU:"
echo "  qemu-system-x86_64 -m 512 -cdrom release/enzos.iso \\"
echo "    -drive file=$OUT,format=raw,if=none,id=hd0 \\"
echo "    -device ahci,id=ahci -device ide-hd,drive=hd0,bus=ahci.0"

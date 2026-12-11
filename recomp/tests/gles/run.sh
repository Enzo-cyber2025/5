#!/bin/bash
# Checks of the OpenGL 3.3 -> OpenGL ES layer (runtime/gl_es.h) without a graphics processor. Usage: run.sh <work dir>
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"; W="${1:?work dir}"; mkdir -p "$W"
${CC:-cc} -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=undefined -rdynamic -I "$HERE/../../runtime" -o "$W/test_es" "$HERE/test_es.c" -ldl 2> "$W/test_es.err" \
  || ${CC:-cc} -O1 -g -w -rdynamic -I "$HERE/../../runtime" -o "$W/test_es" "$HERE/test_es.c" -ldl 2>> "$W/test_es.err" || { cat "$W/test_es.err"; echo "gles layer: BUILD FAILED"; exit 1; }
grep -c "warning" "$W/test_es.err" | sed 's/^/compiler warnings: /'
"$W/test_es" || exit 1
# The same layer against the real OpenGL ES library of this machine (Mesa's on the test machines), twice:
# compressed textures as the library takes them, and decoded by the layer.
${CC:-cc} -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -I "$HERE/../../runtime" -o "$W/real_es" "$HERE/real_es.c" -ldl 2> "$W/real_es.err" || { cat "$W/real_es.err"; echo "gles layer, real library: BUILD FAILED"; exit 1; }
RC=0
echo "--- real OpenGL ES library"
"$W/real_es"; R=$?; [ "$R" = 1 ] && RC=1
if [ "$R" != 2 ]; then
  echo "--- real OpenGL ES library, compressed textures decoded by the layer"
  RECOMP_ES_NO_BC=1 "$W/real_es" | grep -vE '^\[layer\] (es ext|OpenGL ES [0-9])'; [ "${PIPESTATUS[0]}" = 1 ] && RC=1
fi
exit $RC

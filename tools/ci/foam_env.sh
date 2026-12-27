#!/bin/sh
# Source the OpenFOAM environment safely, whatever the runner layout is.
#
#   . tools/ci/foam_env.sh
#
# Never fails: if OpenFOAM cannot be found the caller can check
# `command -v simpleFoam` afterwards.

for rc in \
    /usr/lib/openfoam/openfoam*/etc/bashrc \
    /opt/openfoam*/etc/bashrc \
    /usr/lib/openfoam/openfoam*/etc/config.sh/bashrc
do
    if [ -f "$rc" ]; then
        # shellcheck disable=SC1090
        . "$rc" >/dev/null 2>&1 || true
        break
    fi
done

if command -v simpleFoam >/dev/null 2>&1; then
    echo "OpenFOAM ready: $(command -v simpleFoam)"
else
    echo "WARNING: OpenFOAM not found on PATH" >&2
fi

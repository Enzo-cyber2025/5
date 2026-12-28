#!/bin/sh
# Rebuild the FluidDyn mod zip (contents only, no leading directory).
set -e
cd "$(dirname "$0")/.."
rm -f .delivery/FluidDyn.zip
zip -q -r .delivery/FluidDyn.zip \
  lua/vehicle/extensions/fluiddyn \
  lua/vehicle/extensions/auto/fluiddyn.lua \
  settings/fluiddyn/config.json \
  settings/fluiddyn/cfdof/manual.json \
  README.md docs/CFD_OF_PIPELINE.md
ls -l .delivery/FluidDyn.zip

#!/bin/bash
# Build bomdan2_main.gba (product ROM). Extra defines via EXTRA_CFLAGS env.
# Requires devkitPro: set DEVKITPRO (or DEVKITARM / LIBGBA) to your install.
set -eu
cd "$(dirname "$0")"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="${DEVKITARM:-$DEVKITPRO/devkitARM}"
export LIBGBA="${LIBGBA:-$DEVKITPRO/libgba}"
make clean >/dev/null
make
ls -la bomdan2_main.gba

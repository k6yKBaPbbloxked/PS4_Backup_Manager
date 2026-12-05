#!/usr/bin/env bash
set -euo pipefail
: "${OO_PS4_TOOLCHAIN:=/opt/OpenOrbis}"
export OO_PS4_TOOLCHAIN
make clean
make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)" OO_PS4_TOOLCHAIN="$OO_PS4_TOOLCHAIN"
test -s PS4_Custom_Backup.pkg
sha256sum PS4_Custom_Backup.pkg

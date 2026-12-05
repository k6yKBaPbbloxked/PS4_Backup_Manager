#!/usr/bin/env bash
set -euo pipefail
export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/OpenOrbis}"
make clean
make -j"$(nproc)" OO_PS4_TOOLCHAIN="$OO_PS4_TOOLCHAIN"
test -s PS4_Custom_Backup.pkg
ls -lh PS4_Custom_Backup.pkg

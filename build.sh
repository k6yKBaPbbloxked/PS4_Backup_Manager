#!/usr/bin/env bash
set -euo pipefail
export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/home/clauder/opt/OpenOrbis}"
make clean
make -j"$(nproc)"
ls -lh PS4_Custom_Backup.pkg

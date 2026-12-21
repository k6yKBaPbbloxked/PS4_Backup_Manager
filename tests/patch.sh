#!/usr/bin/env bash
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -Wall -Wextra -Werror -ffunction-sections -Wl,--gc-sections -Itests -Iinclude \
    -DUPDATE_BASE=\"$1\" -DAPP_VERSION=\"01.39\" tests/update.c src/update_pkg.c src/integrity.c -o "$tmp/install"
"$tmp/install" "$2" "$3" PS4BACKUP.pkg "$(sha256sum PS4BACKUP.pkg | cut -d' ' -f1)" \
    PS4BACKUP_PATCH.pkg "$(sha256sum PS4BACKUP_PATCH.pkg | cut -d' ' -f1)"

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
file=PKG_BACKUP_unprivileged_buildable.zip
unzip -qo "$file" -d "$work"
dir="$work/PKG_BACKUP_unprivileged"
cp -r src include Makefile build.sh README.md "$dir/"
if [ -d tests ]; then cp -r tests "$dir/"; fi
cp assets/sce_sys/icon0.png "$dir/assets/sce_sys/"
(cd "$dir" && bash tests/run.sh)
(cd "$work" && zip -qr bundle.zip PKG_BACKUP_unprivileged)
mv "$work/bundle.zip" "$file"

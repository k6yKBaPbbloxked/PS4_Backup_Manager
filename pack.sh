#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
file=PKG_BACKUP_unprivileged_buildable.zip
dir="$work/PKG_BACKUP_unprivileged"
mkdir -p "$dir/assets/sce_sys"
cp -r src include tests tools ps4-libjbc docs Makefile build.sh README.md LICENSE "$dir/"
cp assets/sce_sys/icon0.png "$dir/assets/sce_sys/"
cp assets/ca-bundle.pem assets/ca-bundle.LICENSE "$dir/assets/"
(cd "$dir" && bash tests/run.sh)
find "$dir" -type d -name __pycache__ -prune -exec rm -rf {} +
(cd "$work" && zip -qr bundle.zip PKG_BACKUP_unprivileged)
mv "$work/bundle.zip" "$file"

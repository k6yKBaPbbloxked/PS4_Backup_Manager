#!/usr/bin/env bash
# Build the patch in a clean tree. The full PKG still uses the stock SDK tool.
set -euo pipefail
out="$PWD/build/patch"
mkdir -p "$out"
rev=92a4e7f8e5914cb06b52ba3ae6b0675da438a051
src="${LIBORBISPKG_SOURCE:-$out/upstream}"
if [[ ! -d "$src/.git" ]]; then
    git init -q "$src"
    git -C "$src" fetch --no-tags --depth=1 https://github.com/OpenOrbis/LibOrbisPkg.git "$rev"
fi
compiler=$(mktemp -d "$out/compiler.XXXXXX")
trap 'rm -rf "$compiler"' EXIT
git -C "$src" archive "$rev" | tar -xf - -C "$compiler"
git init -q "$compiler"
git -C "$compiler" apply --unidiff-zero "$PWD/tools/openorbis-patch.diff"
sed -i 's/net8.0/net10.0/' "$compiler/Directory.Build.props"
mkdir -p "$out/offline"
dotnet build "$compiler/PkgTool.Core/PkgTool.Core.csproj" -c Release --source "$out/offline" -p:NuGetAudit=false
python3 tools/patch_pkg.py "$1" "$2" "$3" "$4" "$compiler/PkgTool.Core/bin/Release/net10.0/PkgTool.Core.dll"

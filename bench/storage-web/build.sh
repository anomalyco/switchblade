#!/usr/bin/env bash
# Builds the Storage view alone, for measuring it in a browser. Only text measurement is imported.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$here/../.." && pwd)"
. "$ROOT/scripts/toolchain.sh"
. "$ROOT/scripts/web-host.sh"
ensure_std_store
dest="${1:?Pass an output directory}"
mkdir -p "$dest"
dest="$(cd "$dest" && pwd)"
build_web_host "$here" storage_web "$dest/storage.wasm"
cp "$ROOT/libs/gui2/linux/shaders.wgsl" "$dest/storage.wgsl"
cp "$here"/{index.html,session.js,paint.js,main.js,desk.png,panel.wgsl} "$dest/"
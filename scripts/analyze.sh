#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build/tools -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++
cmake --build build/tools --target xbe_recomp xbe_symbols
mkdir -p reports config
build/tools/xbe_symbols game/DEFAULT.XBE sdk/xdk --library Nascar06.dll --name nascar06 --out config/scanned.toml 2>&1 | tee reports/symbols.log
# Upstream assumes an assets/ directory; keep the user's game folder in place.
sed -i '' 's|path = "assets/DEFAULT.XBE"|path = "game/DEFAULT.XBE"|' config/scanned.toml
build/tools/xbe_recomp config/game.toml --xdk sdk/xdk 2>&1 | tee reports/recompile.log

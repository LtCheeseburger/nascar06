#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ ! -f generated/nascar06/x86_func_mapping.cpp ]]; then bash scripts/analyze.sh; fi
build/tools/xbe_recomp config/game.toml --xdk sdk/xdk
cmake -S . -B build/tools -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ -DCMAKE_OBJCXX_COMPILER=/usr/bin/clang++ \
  -DNASCAR_BUILD_GUEST=ON -DNASCAR_BUILD_MAC=ON -DNASCAR_BUILD_HEADLESS=OFF -DNASCAR_GUEST_ARCHIVE=
cmake --build build/tools --target nascar06_mac memory_smoke mac_controls mac_audio -j 4
ctest --test-dir build/tools --output-on-failure
bash scripts/bundle-mac.sh

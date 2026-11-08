#!/bin/bash
# Fast runtime iteration only. Regenerate/rebuild the guest with build-mac.sh
# after editing config/*.toml, SDK CPU headers or the recompiler.
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build/mac-host -G 'Unix Makefiles' -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ -DCMAKE_OBJCXX_COMPILER=/usr/bin/clang++ \
  -DNASCAR_BUILD_GUEST=ON -DNASCAR_BUILD_MAC=ON \
  -DNASCAR_GUEST_ARCHIVE="$PWD/build/tools/libnascar06_guest.a" \
  -DFETCHCONTENT_SOURCE_DIR_ZYDIS="$PWD/build/tools/_deps/zydis-src" \
  -DFETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS="$PWD/build/tools/_deps/tomlplusplus-src"
cmake --build build/mac-host --target nascar06_mac memory_smoke mac_controls mac_audio -j 4
ctest --test-dir build/mac-host --output-on-failure
echo 'Host built. Close the test app before bundling:'
echo 'NASCAR_MAC_BINARY=build/mac-host/nascar06_mac bash scripts/bundle-mac.sh'

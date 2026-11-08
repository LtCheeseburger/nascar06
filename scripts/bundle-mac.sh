#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
app="build/NASCAR 06.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Frameworks" "$app/Contents/Resources"
cp src/mac/Info.plist "$app/Contents/Info.plist"
cp "${NASCAR_MAC_BINARY:-build/tools/nascar06_mac}" "$app/Contents/MacOS/nascar06_mac"
sdl_lib="$(pkg-config --variable=libdir sdl3)/libSDL3.0.dylib"
sdl_id=$(otool -D "$sdl_lib" | sed -n '2s/^[[:space:]]*//p')
if [[ -f "$app/Contents/Frameworks/libSDL3.0.dylib" ]]; then chmod u+w "$app/Contents/Frameworks/libSDL3.0.dylib"; fi
cp -L "$sdl_lib" "$app/Contents/Frameworks/libSDL3.0.dylib"
chmod u+w "$app/Contents/Frameworks/libSDL3.0.dylib"
install_name_tool -change "$sdl_id" '@executable_path/../Frameworks/libSDL3.0.dylib' "$app/Contents/MacOS/nascar06_mac"
install_name_tool -id '@executable_path/../Frameworks/libSDL3.0.dylib' "$app/Contents/Frameworks/libSDL3.0.dylib"
sdl_prefix=$(pkg-config --variable=prefix sdl3)
if [[ -f "$sdl_prefix/LICENSE.txt" ]]; then cp "$sdl_prefix/LICENSE.txt" "$app/Contents/Resources/SDL-LICENSE.txt"; fi
cp sdk/LICENSE "$app/Contents/Resources/XboxXBERecomp-LICENSE.txt"
codesign --force --sign - "$app/Contents/Frameworks/libSDL3.0.dylib"
codesign --force --sign - "$app"
echo "Built $PWD/$app"

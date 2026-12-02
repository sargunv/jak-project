#!/usr/bin/env bash
# Installs the pinned Vita3K build (vita/tools/versions.sh) into $VITA3K_HOME/Vita3K.app, and
# builds what vita3k-run.sh needs to screenshot it into $VITA3K_HOME/vulkan: the screenshot layer,
# a copy of the Vulkan loader and a driver manifest for Vita3K's own MoltenVK. Vita3K's state
# (config.yml and the emulated memory card) lives in $VITA3K_HOME/home, apart from any Vita3K you
# use yourself.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$here/versions.sh"

: "${VITA3K_HOME:?set VITA3K_HOME to the install directory (mise sets it)}"
: "${VULKAN_HEADERS_DIR:?set VULKAN_HEADERS_DIR (mise run vita:setup sets it)}"
: "${VULKAN_LOADER_DIR:?set VULKAN_LOADER_DIR (mise run vita:setup sets it)}"
cache=${OG_VITA_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/opengoal-vita}/downloads
stamp_file="$VITA3K_HOME/.opengoal-vita-stamp"

# The layer, rebuilt every time since it takes a second.
vk="$VITA3K_HOME/vulkan"
mkdir -p "$vk"
clang++ -std=c++17 -O2 -Wall -shared -fPIC -fvisibility=hidden -I"$VULKAN_HEADERS_DIR/include" \
  "$here/vk-screenshot/screenshot_layer.cpp" -o "$vk/libVkLayer_opengoal_screenshot.dylib"
cp "$here/vk-screenshot/VkLayer_opengoal_screenshot.json" "$vk/"
cp -L "$VULKAN_LOADER_DIR/lib/libvulkan.1.dylib" "$vk/libvulkan.1.dylib"
ln -sf libvulkan.1.dylib "$vk/libvulkan.dylib"
printf '%s\n' '{' '  "file_format_version": "1.0.0",' '  "ICD": {' \
  "    \"library_path\": \"$VITA3K_HOME/Vita3K.app/Contents/Frameworks/libMoltenVK.dylib\"," \
  '    "api_version": "1.4.0",' '    "is_portability_driver": true' '  }' '}' \
  >"$vk/MoltenVK_icd.json"
echo "Built the screenshot layer in $vk"

if [[ -f $stamp_file && $(cat "$stamp_file") == "$VITA3K_BUILD" && -x "$VITA3K_HOME/Vita3K.app/Contents/MacOS/Vita3K" ]]; then
  echo "Vita3K $VITA3K_BUILD is up to date in $VITA3K_HOME"
  exit 0
fi

asset=$(vita3k_asset "$(uname -s)-$(uname -m)") || {
  echo "error: no pinned Vita3K build for $(uname -s) $(uname -m) (only macOS is set up)" >&2
  exit 1
}
read -r sha name <<<"$asset"

mkdir -p "$cache" "$VITA3K_HOME"
out="$cache/$name"
if [[ ! -f $out ]] || ! echo "$sha  $out" | shasum -a 256 -c --status; then
  echo "Downloading $VITA3K_URL/$name"
  curl --fail --location --silent --show-error -o "$out.part" "$VITA3K_URL/$name"
  echo "$sha  $out.part" | shasum -a 256 -c --status || {
    echo "error: $name doesn't match its pinned SHA-256" >&2
    rm -f "$out.part"
    exit 1
  }
  mv "$out.part" "$out"
fi

mnt=$(mktemp -d)
staging=$(mktemp -d "$VITA3K_HOME/.staging.XXXXXX")
cleanup() {
  hdiutil detach -quiet "$mnt" 2>/dev/null || true
  rm -rf "$staging"
  rmdir "$mnt" 2>/dev/null || true
}
trap cleanup EXIT
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$mnt" "$out"
cp -R "$mnt/Vita3K.app" "$staging/"
rm -rf "$VITA3K_HOME/Vita3K.app"
mv "$staging/Vita3K.app" "$VITA3K_HOME/Vita3K.app"
echo "$VITA3K_BUILD" >"$stamp_file"
echo "Installed Vita3K $VITA3K_BUILD into $VITA3K_HOME"

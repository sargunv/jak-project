#!/usr/bin/env bash
# Installs the pinned VitaSDK and libraries (vita/tools/versions.sh) into $VITASDK.
# Does nothing when $VITASDK already holds the same pins. Only replaces a directory that it
# installed itself, so an SDK installed by hand is never touched.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$here/versions.sh"

: "${VITASDK:?set VITASDK to the install directory (mise sets it)}"
cache=${OG_VITA_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/opengoal-vita}/downloads
stamp_file="$VITASDK/.opengoal-vita-stamp"
stamp=$(vita_pins_stamp)

if [[ -f $stamp_file && $(cat "$stamp_file") == "$stamp" ]]; then
  echo "VitaSDK is up to date in $VITASDK"
  exit 0
fi
if [[ -e $VITASDK && ! -f $stamp_file ]]; then
  echo "error: $VITASDK exists but this script didn't install it; move it or set VITASDK elsewhere" >&2
  exit 1
fi

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64) host=arm64-apple-darwin ;;
  Darwin-x86_64) host=x86_64-apple-darwin ;;
  Linux-x86_64) host=x86_64-linux-gnu ;;
  Linux-aarch64) host=aarch64-linux-gnu ;;
  *) echo "error: no pinned VitaSDK for $(uname -s) $(uname -m)" >&2; exit 1 ;;
esac

# fetch <url> <sha256> <file>: downloads into the cache once and checks the hash
fetch() {
  local url=$1 sha=$2 out="$cache/$3"
  mkdir -p "$cache"
  if [[ ! -f $out ]] || ! echo "$sha  $out" | shasum -a 256 -c --status; then
    echo "Downloading $url"
    curl --fail --location --silent --show-error -o "$out.part" "$url"
    echo "$sha  $out.part" | shasum -a 256 -c --status || {
      echo "error: $url doesn't match its pinned SHA-256" >&2
      rm -f "$out.part"
      exit 1
    }
    mv "$out.part" "$out"
  fi
}

archive="vitasdk-bootstrap-$host.tar.bz2"
fetch "$VITASDK_RELEASE_URL/$archive" "$(vitasdk_bootstrap_sha256 $host)" "$VITASDK_RELEASE-$archive"
pkg_files=()
for entry in "${VITASDK_PACKAGES[@]}"; do
  read -r sha name <<<"$entry"
  fetch "$VITASDK_PACKAGES_URL/$name" "$sha" "$name"
  pkg_files+=("$cache/$name")
done

# Unpack next to the target and move it into place, so a failed install leaves nothing behind.
parent=$(dirname "$VITASDK")
mkdir -p "$parent"
staging=$(mktemp -d "$parent/.vitasdk-staging.XXXXXX")
trap 'rm -rf "$staging"' EXIT
echo "Unpacking $archive"
tar -xjf "$cache/$VITASDK_RELEASE-$archive" -C "$staging"
sdk="$staging/vitasdk"
VITASDK="$sdk" "$sdk/bin/vdpm" pacman -- -U --noconfirm "${pkg_files[@]}"

rm -rf "$VITASDK"
mv "$sdk" "$VITASDK"
echo "$stamp" >"$stamp_file"
echo "Installed VitaSDK $VITASDK_RELEASE and $VITASDK_PACKAGES_RELEASE into $VITASDK"

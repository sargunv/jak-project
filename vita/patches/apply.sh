#!/bin/sh
# Applies vita/patches/vitagl-*.patch to vitaGL's source in the current folder (vita/vitagl.cmake's
# patch step). A patch already applied is skipped, so the step can run again after a patch is
# added.
set -eu
dir=$(cd "$(dirname "$0")" && pwd)
for p in "$dir"/vitagl-*.patch; do
  if patch -p1 -R -s -f --dry-run -i "$p" >/dev/null 2>&1; then
    echo "vitaGL: $(basename "$p") already applied"
  else
    patch -p1 -i "$p"
  fi
done

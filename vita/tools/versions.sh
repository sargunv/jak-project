# Pinned versions of the Vita toolchain and emulator, sourced by the vita/tools scripts.
# Change a pin here, then run `mise run vita:setup`, which reinstalls what changed.

# VitaSDK: the core of the 2026.08 release series (`vdpm channels`), from vitasdk/autobuilds.
VITASDK_RELEASE=sdk-snapshot-20260825.611.1
VITASDK_RELEASE_URL=https://github.com/vitasdk/autobuilds/releases/download/$VITASDK_RELEASE
# SHA-256 of vitasdk-bootstrap-<host>.tar.bz2, per host (the release's SHA256SUMS)
vitasdk_bootstrap_sha256() {
  case $1 in
    arm64-apple-darwin) echo f9aeb500a4928703a5ce63d8742da07a368f5de0630720d784a8eee49c392625 ;;
    x86_64-apple-darwin) echo fffc64ba2d6fe727a9a36c1aecfedeb498697afafbc1aef8b301f25e8376cbbe ;;
    x86_64-linux-gnu) echo 3d5be8ad0fae5de872c13328f3508a59b9e1eec504269eec64e47d06de78b098 ;;
    aarch64-linux-gnu) echo e52e3a74a54022f7aa03c65e7f38ad8afb4daef165a6a267df04964766845e3f ;;
    *) return 1 ;;
  esac
}

# Libraries, from the 2026.08 series' package snapshot in vitasdk/vitasdk-autobuild. vdpm would
# install whatever the series holds today, so the setup installs these files with pacman instead.
VITASDK_PACKAGES_RELEASE=packages-2026.08-snapshot-20261118.73.1
VITASDK_PACKAGES_URL=https://github.com/vitasdk/vitasdk-autobuild/releases/download/$VITASDK_PACKAGES_RELEASE
VITASDK_PACKAGES=(
  "535bd8d6845d2ec6e9924efba98c1b8cb7432fffdc84ce07dc164442d5cdd148 SceShaccCgExt-1.0.1-2-vita.pkg.tar.xz"
  "85149ebf0c1c66d0c5ee2071792b594ab1fdcc5bf79e3015d4f44afb917e246b kubridge-0.0.0.r19.g417ddde-1-vita.pkg.tar.xz"
  "a95d46d74f6e7acab5986592aec2432f8395af0975551d29dfe9a04421e25184 libmathneon-0.0.0.r11.g0faab81-1-vita.pkg.tar.xz"
  "7511ae79e58ab8e55114aa19124d01a116df0b95971d5c828b313cd820718847 sdl3-3.4.20-1-vita.pkg.tar.xz"
  "93d2075b6b61a164224a2aad651d3d6787f31f3a19c3e2bada7c99844f9fae90 taihen-0.11-1-vita.pkg.tar.xz"
  "72a7f90434fded8301ff29084f24dca224350dcf55c5ffdd53eccdf1626013d7 vitaGL-0.0.0.r1539.gee07531-1-vita.pkg.tar.xz"
  "d41879db12c8e1434dc41d9936b14701a9d064b24b8b1c56a74680099db632a9 vitaShaRK-1.7-1-vita.pkg.tar.xz"
  "2c04f1c9f2e52ebdc8473ec63cf4374d2b5a3051172cbf323a8ed97bd097b01b zlib-1.4-1-vita.pkg.tar.xz"
)

# vitaGL's source at the commit of the vitaGL package above, for vita/tools/glsl-translate (its GLSL
# to Cg translator on the desktop). GitHub's archive of that commit.
VITAGL_COMMIT=ee075319f1a3220db2fd12f67ff69591e7db2ccc
VITAGL_SRC_SHA256=7a882cd9a3e7b9a722464e75d91260b9dce619201830d31f075f6bca94801e89
VITAGL_SRC_URL=https://github.com/Rinnegatamante/vitaGL/archive/$VITAGL_COMMIT.tar.gz

# Vita3K: a numbered build from Vita3K/Vita3K-builds. 4477 or later: earlier builds overwrite vertex
# data in their ring buffer before the GPU reads it, which garbles draws from large vertex buffers
# (Vita3K commit ab107e3a).
VITA3K_BUILD=4477
VITA3K_URL=https://github.com/Vita3K/Vita3K-builds/releases/download/$VITA3K_BUILD
vita3k_asset() {
  case $1 in
    Darwin-arm64) echo "f1228cefd9c720585ad45edc573aa7b6831ceb3617ebc557cae8a6bec521ade9 vita3k-4477-3220343f-macos-arm64.dmg" ;;
    Darwin-x86_64) echo "f88f6c4e3bb95402c6cbd3efd44dbb72abb6d67c66c44c7dc4bccddb789b934c vita3k-4477-3220343f-macos-intel.dmg" ;;
    *) return 1 ;;
  esac
}

# A hash of the pins above, which each install records to know when to redo itself.
vita_pins_stamp() {
  {
    echo "$VITASDK_RELEASE $VITASDK_PACKAGES_RELEASE"
    printf '%s\n' "${VITASDK_PACKAGES[@]}"
  } | shasum -a 256 | cut -c1-16
}

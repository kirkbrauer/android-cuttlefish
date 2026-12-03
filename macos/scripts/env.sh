# Shared settings of the macOS build and run scripts. Sourced, not run.
#
# Everything a build makes goes under PREFIX; nothing is installed system-wide. The package has the layout of
# Linux's cuttlefish-common (the Debian package), and `cvd` substitutes its macOS tools into every host package a
# device uses: Google's, as `cvd fetch` gets it, runs unchanged.
#
#   PREFIX/cuttlefish-common/          the package: bin/ (cvd and the host tools), usr/share/ (WebRTC client, Vulkan
#                                      drivers), qemu -> ../qemu, gfxlib -> ../gfxlib
#   PREFIX/qemu/                       QEMU with HVF, rutabaga and vhost-user
#   PREFIX/gfxlib/                     the Android Emulator's graphics libraries (gfxstream backend, ANGLE, MoltenVK)
#   PREFIX/rutabaga/                   rutabaga_gfx_ffi (gfxstream for QEMU)
#   PREFIX/src/                        downloaded sources and build trees
#   PREFIX/images/<device>/            guest images and Google's host package, from `cvd fetch`

set -euo pipefail

MACOS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO_DIR="$(cd "$MACOS_DIR/.." && pwd)"
CVD_SRC="$REPO_DIR/base/cvd"
FRONTEND_SRC="$REPO_DIR/frontend/src"

PREFIX="${PREFIX:-$HOME/cuttlefish-macos}"
SRC="$PREFIX/src"
HOSTPKG="$PREFIX/cuttlefish-common"
QEMU_PREFIX="$PREFIX/qemu"
GFXLIB="$PREFIX/gfxlib"
RUTABAGA_PREFIX="$PREFIX/rutabaga"
CVD_BIN="$HOSTPKG/bin/cvd"
IMAGES="$PREFIX/images"

# The Android SDK: its emulator package provides the macOS graphics libraries, netsimd, and adb.
ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
EMULATOR_DIR="$ANDROID_HOME/emulator"

# Pins. The host tools are this checkout; these are the other sources.
QEMU_VERSION="v11.1.0"
QEMU_REPO="https://gitlab.com/qemu-project/qemu.git"
RUTABAGA_VERSION="v0.1.85"
RUTABAGA_REPO="https://github.com/magma-gpu/rutabaga_gfx.git"
VHOST_DEVICE_VSOCK_VERSION="0.3.0"
# The Emulator release whose libraries this was built and tested against.
EMULATOR_TESTED="37.2.12"

# The SDK the Bazel toolchain is pinned to (toolchain/llvm.MODULE.bazel): SDK 27 breaks its linker.
SDK_PIN="/Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk"

# Bazel keeps its cache outside PREFIX, so that a new PREFIX does not rebuild the world.
BAZEL_DISK_CACHE="${BAZEL_DISK_CACHE:-$HOME/.cache/cuttlefish-macos-bazel}"

# Runtime: unix socket paths are capped at 104 bytes on macOS; keep the temp dir short.
export TMPDIR=/tmp

log() { printf '\033[1m==> %s\033[0m\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

# Replace a signed Mach-O: overwriting one in place gets it killed (Killed: 9).
install_bin() { # src dest
  rm -f "$2"
  cp "$1" "$2"
  chmod u+w,a+rx "$2"
  codesign --force -s - "$2" 2>/dev/null || true
}

# The PATH the host tools run with: our QEMU and host tools first, never Homebrew's QEMU.
cvd_path() {
  printf '%s' "$QEMU_PREFIX/bin:$HOSTPKG/bin:/usr/bin:/bin:/usr/sbin:/sbin:/opt/homebrew/bin"
}

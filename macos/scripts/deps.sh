#!/usr/bin/env bash
# Check what the build needs, and say how to get what is missing. Changes nothing.
source "$(dirname "$0")/env.sh"

missing=0
need() { # what, test command, how to get it
  if eval "$2" >/dev/null 2>&1; then
    printf '  ok       %s\n' "$1"
  else
    printf '  MISSING  %s\n           %s\n' "$1" "$3"
    missing=1
  fi
}

log "checking build prerequisites"
need "Apple Silicon Mac" '[ "$(uname -m)" = arm64 ]' "Cuttlefish on macOS runs arm64 guests under Hypervisor.framework"
need "Command Line Tools with the macOS 26.5 SDK" "[ -d '$SDK_PIN' ]" \
  "xcode-select --install; the Bazel toolchain is pinned to MacOSX26.5.sdk (SDK 27 breaks its linker)"
need "Homebrew" "command -v brew" "https://brew.sh"
for f in bazelisk meson ninja pkgconf glib pixman libslirp opus go rustup; do
  need "brew: $f" "brew list --versions $f" "brew install $f"
done
need "cargo (Rust)" "command -v cargo" "rustup default stable"
need "Android SDK at \$ANDROID_HOME ($ANDROID_HOME)" "[ -d '$ANDROID_HOME' ]" \
  "install Android Studio or the command line tools, or set ANDROID_HOME"
need "Android Emulator package" "[ -f '$EMULATOR_DIR/lib64/libgfxstream_backend.dylib' ]" \
  "\$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager emulator"
need "adb" "[ -x '$ANDROID_HOME/platform-tools/adb' ]" \
  "\$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager platform-tools"

if [ -f "$EMULATOR_DIR/source.properties" ]; then
  have=$(sed -n 's/^Pkg.Revision=//p' "$EMULATOR_DIR/source.properties")
  [ "$have" = "$EMULATOR_TESTED" ] || \
    printf '  note     Android Emulator %s installed; this was tested with %s\n' "$have" "$EMULATOR_TESTED"
fi

[ "$missing" = 0 ] || die "install what is missing above, then run make again"
log "all prerequisites present"

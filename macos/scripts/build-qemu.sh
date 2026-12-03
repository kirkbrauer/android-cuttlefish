#!/usr/bin/env bash
# The graphics stack and QEMU: what runs the guest.
#
#   gfxlib     The Android Emulator ships native arm64 macOS builds of gfxstream's host backend, ANGLE,
#              MoltenVK and kosmickrisp (Mesa's Vulkan on Metal). They are collected into PREFIX/gfxlib and
#              made self-contained: they find each other through @rpath, which nothing sets under run_cvd.
#   rutabaga   rutabaga_gfx_ffi, the C interface QEMU's virtio-gpu-rutabaga uses, built with gfxstream.
#   QEMU       With Hypervisor.framework, rutabaga, cocoa and vhost-user (vsock, input, the Wi-Fi radio),
#              plus this port's patch (macos/patches/qemu): the rawfb display that feeds the WebRTC streamer,
#              crosvm's display identity, and vhost-user notifiers that work on pipes. No OpenGL (nothing here
#              uses QEMU's own GL) and no optional libraries: at run time it needs only glib, pixman and
#              libslirp from Homebrew, which a package can declare.
source "$(dirname "$0")/env.sh"

[ -f "$EMULATOR_DIR/lib64/libgfxstream_backend.dylib" ] || die "no Android Emulator at $EMULATOR_DIR (make deps)"
mkdir -p "$SRC"

log "collecting the Android Emulator's graphics libraries into $GFXLIB"
rm -rf "$GFXLIB"; mkdir -p "$GFXLIB"
cp "$EMULATOR_DIR"/lib64/*.dylib "$GFXLIB/"
cp "$EMULATOR_DIR"/lib64/gles_angle/*.dylib "$GFXLIB/"     # ANGLE libEGL/libGLESv2 for gfxstream's composer
cp "$EMULATOR_DIR"/lib64/vulkan/libMoltenVK.dylib "$GFXLIB/"
( cd "$GFXLIB"
  for f in *.dylib; do
    chmod u+w "$f"
    install_name_tool -id "$PWD/$f" "$f" 2>/dev/null || true
    for dep in $(otool -L "$f" | grep -oE '@rpath/[^ ]*\.dylib' | sed 's|@rpath/||' | sort -u); do
      [ -f "$PWD/$dep" ] && install_name_tool -change "@rpath/$dep" "$PWD/$dep" "$f" 2>/dev/null || true
    done
    codesign --force -s - "$f" 2>/dev/null || true
  done )

log "building rutabaga_gfx $RUTABAGA_VERSION"
if [ ! -d "$SRC/rutabaga_gfx/.git" ]; then
  git clone --quiet --branch "$RUTABAGA_VERSION" --depth 1 "$RUTABAGA_REPO" "$SRC/rutabaga_gfx"
fi
( cd "$SRC/rutabaga_gfx/ffi" && GFXSTREAM_PATH="$GFXLIB" cargo build --release --features gfxstream )
rm -rf "$RUTABAGA_PREFIX"; mkdir -p "$RUTABAGA_PREFIX/lib/pkgconfig" "$RUTABAGA_PREFIX/include/rutabaga_gfx"
cp "$SRC/rutabaga_gfx/target/release/librutabaga_gfx_ffi.dylib" "$RUTABAGA_PREFIX/lib/"
header=$(find "$SRC/rutabaga_gfx" -name rutabaga_gfx_ffi.h -not -path '*/target/*' | head -1)
cp "$header" "$RUTABAGA_PREFIX/include/"
cp "$header" "$RUTABAGA_PREFIX/include/rutabaga_gfx/"   # QEMU includes <rutabaga_gfx/rutabaga_gfx_ffi.h>
cat > "$RUTABAGA_PREFIX/lib/pkgconfig/rutabaga_gfx_ffi.pc" <<PC
prefix=$RUTABAGA_PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: rutabaga_gfx_ffi
Description: C FFI bindings to Rutabaga VGI (gfxstream feature)
Version: ${RUTABAGA_VERSION#v}
Libs: -L\${libdir} -lrutabaga_gfx_ffi
Cflags: -I\${includedir}
PC
# Absolute install names: run_cvd does not forward DYLD_LIBRARY_PATH to QEMU.
R="$RUTABAGA_PREFIX/lib/librutabaga_gfx_ffi.dylib"
install_name_tool -id "$R" "$R"
install_name_tool -change '@rpath/libgfxstream_backend.dylib' "$GFXLIB/libgfxstream_backend.dylib" "$R"
codesign --force -s - "$R"

log "building QEMU $QEMU_VERSION"
if [ ! -d "$SRC/qemu/.git" ]; then
  git clone --quiet --branch "$QEMU_VERSION" --depth 1 "$QEMU_REPO" "$SRC/qemu"
fi
( cd "$SRC/qemu"
  if git apply --check "$MACOS_DIR/patches/qemu/qemu-macos-cuttlefish.patch" 2>/dev/null; then
    git apply "$MACOS_DIR/patches/qemu/qemu-macos-cuttlefish.patch"
  elif ! git apply --check -R "$MACOS_DIR/patches/qemu/qemu-macos-cuttlefish.patch" 2>/dev/null; then
    die "the QEMU patch neither applies nor is applied in $SRC/qemu"
  fi )
rm -rf "$SRC/qemu-build"; mkdir -p "$SRC/qemu-build"
( cd "$SRC/qemu-build"
  PKG_CONFIG_PATH="$RUTABAGA_PREFIX/lib/pkgconfig" "$SRC/qemu/configure" \
    --prefix="$QEMU_PREFIX" --target-list=aarch64-softmmu \
    --enable-hvf --enable-cocoa --enable-rutabaga-gfx --enable-vhost-user \
    --disable-vhost-net --disable-opengl --disable-virglrenderer --disable-spice --disable-pvg \
    --disable-sdl --disable-gtk --disable-vnc-jpeg --disable-docs --disable-guest-agent \
    --disable-capstone --disable-gnutls --disable-png --disable-zstd --disable-libusb --disable-libssh \
    --disable-curl --disable-bzip2 --disable-lzo --disable-snappy --disable-libnfs --disable-curses \
    --disable-gcrypt --disable-nettle
  ninja install )

# gfxstream loads its Vulkan loader and drivers from lib64/vulkan beside the binary.
mkdir -p "$QEMU_PREFIX/bin/lib64/vulkan"
cp "$EMULATOR_DIR"/lib64/vulkan/*.dylib "$EMULATOR_DIR"/lib64/vulkan/*.json "$QEMU_PREFIX/bin/lib64/vulkan/"

# Hypervisor.framework needs the entitlement on the binary.
cat > "$SRC/hvf.entitlements" <<'ENT'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>com.apple.security.hypervisor</key><true/></dict></plist>
ENT
xattr -cr "$QEMU_PREFIX/bin/qemu-system-aarch64"
codesign --entitlements "$SRC/hvf.entitlements" --force -s - "$QEMU_PREFIX/bin/qemu-system-aarch64"
"$QEMU_PREFIX/bin/qemu-system-aarch64" -device help | grep -q vhost-user-test-device-pci \
  || die "QEMU lacks the generic vhost-user device (the Wi-Fi radio)"
log "QEMU installed in $QEMU_PREFIX"

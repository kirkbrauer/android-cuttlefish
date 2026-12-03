#!/usr/bin/env bash
# A relocatable release tarball of the macOS cuttlefish-common, for a Homebrew formula (or any other install):
#
#   PREFIX/dist/cuttlefish-macos-<version>-darwin-arm64.tar.gz      (+ .sha256)
#
# It holds one directory, cuttlefish-common/, with QEMU and the graphics libraries inside, and refers to nothing
# under PREFIX: every library it ships is found relative to what loads it (@loader_path, @executable_path). At
# run time it needs only Homebrew's glib, pixman and libslirp (QEMU's).
#
# VERSION defaults to the date; the commit is recorded inside, in cuttlefish-common/VERSION.
source "$(dirname "$0")/env.sh"

VERSION="${VERSION:-$(date +%Y.%m.%d)}"
COMMIT=$(git -C "$REPO_DIR" rev-parse --short HEAD)
[ -x "$CVD_BIN" ] || die "build first (make qemu host)"
git -C "$REPO_DIR" diff --quiet HEAD -- base macos || log "warning: the checkout has uncommitted changes"

DIST="$PREFIX/dist"; STAGE="$DIST/stage"; PKG="$STAGE/cuttlefish-common"
rm -rf "$STAGE"; mkdir -p "$PKG"
log "staging cuttlefish-common $VERSION ($COMMIT)"
cp -R "$HOSTPKG/bin" "$PKG/bin"
mkdir -p "$PKG/usr/share"; cp -R "$HOSTPKG/usr/share/webrtc" "$PKG/usr/share/webrtc"
mkdir -p "$PKG/qemu"; cp -R "$QEMU_PREFIX/bin" "$QEMU_PREFIX/share" "$PKG/qemu/"
mkdir -p "$PKG/qemu/lib"; cp "$RUTABAGA_PREFIX/lib/librutabaga_gfx_ffi.dylib" "$PKG/qemu/lib/"
cp -R "$GFXLIB" "$PKG/gfxlib"
# One copy of the Vulkan drivers (libLLVM alone is 150 MB): QEMU's lib64/vulkan, which the ICD manifests in
# usr/share/vulkan/icd.d name relative to themselves.
mkdir -p "$PKG/usr/share/vulkan"; ln -s ../../../qemu/bin/lib64/vulkan "$PKG/usr/share/vulkan/icd.d"
printf '%s\n%s\n' "$VERSION" "$COMMIT" > "$PKG/VERSION"

log "making it relocatable"
chg() { install_name_tool -change "$2" "$3" "$1" 2>/dev/null || true; }
# The Emulator's graphics libraries: they name each other by absolute path once collected (build-qemu.sh).
for f in "$PKG"/gfxlib/*.dylib; do
  b=$(basename "$f")
  install_name_tool -id "@rpath/$b" "$f" 2>/dev/null || true
  for dep in $(otool -L "$f" | awk 'NR>1 {print $1}' | grep -F "$GFXLIB/" || true); do
    chg "$f" "$dep" "@loader_path/${dep#"$GFXLIB/"}"
  done
done
R="$PKG/qemu/lib/librutabaga_gfx_ffi.dylib"
install_name_tool -id "@rpath/librutabaga_gfx_ffi.dylib" "$R"
chg "$R" "$GFXLIB/libgfxstream_backend.dylib" "@loader_path/../../gfxlib/libgfxstream_backend.dylib"
Q="$PKG/qemu/bin/qemu-system-aarch64"
chg "$Q" "$RUTABAGA_PREFIX/lib/librutabaga_gfx_ffi.dylib" "@executable_path/../lib/librutabaga_gfx_ffi.dylib"

# Nothing may still point into PREFIX, and nothing may need a Homebrew library but these.
ALLOWED='^/opt/homebrew/opt/(glib|pixman|libslirp|gettext|pcre2)/'
bad=0
while IFS= read -r f; do
  file -b "$f" | grep -q Mach-O || continue
  while read -r dep; do
    case "$dep" in
      /usr/lib/*|/System/*|@*) ;;
      /opt/homebrew/*) [[ "$dep" =~ $ALLOWED ]] || { echo "  ${f#"$STAGE/"} needs $dep"; bad=1; } ;;
      *) echo "  ${f#"$STAGE/"} refers to $dep"; bad=1 ;;
    esac
  done < <(otool -arch arm64 -L "$f" 2>/dev/null | awk 'NR>1 {print $1}')   # arm64: universal files list each slice
done < <(find "$PKG" -type f \( -perm +111 -o -name '*.dylib' \))
[ "$bad" = 0 ] || die "the package is not relocatable (above)"

log "signing"
while IFS= read -r f; do
  file -b "$f" | grep -q Mach-O && codesign --force -s - "$f" 2>/dev/null || true
done < <(find "$PKG" -type f \( -perm +111 -o -name '*.dylib' \))
codesign --entitlements "$SRC/hvf.entitlements" --force -s - "$Q"   # Hypervisor.framework

TARBALL="$DIST/cuttlefish-macos-$VERSION-darwin-arm64.tar.gz"
log "writing $TARBALL"
tar -C "$STAGE" -czf "$TARBALL" cuttlefish-common
( cd "$DIST" && shasum -a 256 "$(basename "$TARBALL")" > "$(basename "$TARBALL").sha256" )
rm -rf "$STAGE"
du -h "$TARBALL" | awk '{print "  size:   " $1}'
echo "  sha256: $(cut -d' ' -f1 "$TARBALL.sha256")"

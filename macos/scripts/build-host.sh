#!/usr/bin/env bash
# The Cuttlefish host package for macOS, PREFIX/cuttlefish-common (the layout of Linux's Debian package):
#
#   bin/    built here: the host tools of this checkout (Bazel), the vhost-user daemons (cargo), the VHAL,
#           the WebRTC operator (Go), wmediumd (Bazel); netsimd from the Android Emulator; two shims.
#   usr/share/   the WebRTC client of this checkout, and the Vulkan drivers (kosmickrisp) the GPU uses.
#
# A device runs Google's host package (fetched with its images) with these tools substituted in, as Linux runs it
# with the Debian package's: its data (etc/) is the same on every host.
source "$(dirname "$0")/env.sh"

[ -x "$QEMU_PREFIX/bin/qemu-system-aarch64" ] || die "build QEMU first (make qemu)"
mkdir -p "$HOSTPKG/bin" "$SRC"

# --- Bazel -----------------------------------------------------------------------------------------------
# binary -> target. These are the host tools a macOS device uses; the rest of the Linux package (crosvm,
# casimir, modem simulator, OpenWrt...) does not build or does not run here.
BAZEL_TARGETS=(
  adb_connector=//cuttlefish/host/frontend/adb_connector
  assemble_cvd=//cuttlefish/host/commands/assemble_cvd
  console_forwarder=//cuttlefish/host/commands/console_forwarder
  control_env_proxy_server=//cuttlefish/host/commands/control_env_proxy_server
  cvd=//cuttlefish/host/commands/cvd
  cvd_internal_start=//cuttlefish/host/commands/start:cvd_internal_start
  cvd_internal_status=//cuttlefish/host/commands/status:cvd_internal_status
  cvd_internal_stop=//cuttlefish/host/commands/stop:cvd_internal_stop
  echo_server=//cuttlefish/host/commands/echo_server
  gnss_grpc_proxy=//cuttlefish/host/commands/gnss_grpc_proxy
  kernel_log_monitor=//cuttlefish/host/commands/kernel_log_monitor
  log_tee=//cuttlefish/host/commands/log_tee
  logcat_receiver=//cuttlefish/host/commands/logcat_receiver
  operator_proxy=//cuttlefish/host/frontend/operator_proxy
  process_restarter=//cuttlefish/host/commands/process_restarter
  run_cvd=//cuttlefish/host/commands/run_cvd
  screen_recording_server=//cuttlefish/host/commands/screen_recording_server
  secure_env=//cuttlefish/host/commands/secure_env
  sensors_simulator=//cuttlefish/host/commands/sensors_simulator
  simg2img=@android_system_core//:simg2img
  socket_vsock_proxy=//cuttlefish/host/commands/socket_vsock_proxy
  tcp_connector=//cuttlefish/host/commands/tcp_connector
  tombstone_receiver=//cuttlefish/host/commands/tombstone_receiver
  webRTC=//cuttlefish/host/frontend/webrtc:webRTC
  wmediumd=@wmediumd//:wmediumd
  wmediumd_gen_config=@wmediumd//:wmediumd_gen_config
)
# Scripts the package carries as they are (Google's host package has Linux builds of avbtool).
BAZEL_FILES=(
  avbtool=@avb//:avbtool.py
  avbtool.py=@avb//:avbtool.py
  extract-ikconfig=//cuttlefish/host/commands/extract_ikconfig:extract-ikconfig.sh
  extract-vmlinux=//cuttlefish/host/commands/extract_vmlinux:extract-vmlinux.sh
)
labels=(); for t in "${BAZEL_TARGETS[@]}" "${BAZEL_FILES[@]}"; do labels+=("${t#*=}"); done
log "building the host tools with Bazel (the first build takes a long while)"
( cd "$CVD_SRC" && bazelisk build --disk_cache="$BAZEL_DISK_CACHE" "${labels[@]}" )
for t in "${BAZEL_TARGETS[@]}"; do
  name=${t%%=*} label=${t#*=}
  out=$(cd "$CVD_SRC" && bazelisk cquery --disk_cache="$BAZEL_DISK_CACHE" --output=files "$label" 2>/dev/null \
        | grep -E "/$name\$" | head -1)
  [ -n "$out" ] || die "no output for $label"
  install_bin "$CVD_SRC/$out" "$HOSTPKG/bin/$name"
done
output_base=$(cd "$CVD_SRC" && bazelisk info output_base 2>/dev/null)
for t in "${BAZEL_FILES[@]}"; do
  name=${t%%=*} label=${t#*=}
  out=$(cd "$CVD_SRC" && bazelisk cquery --disk_cache="$BAZEL_DISK_CACHE" --output=files "$label" 2>/dev/null | head -1)
  for f in "$CVD_SRC/$out" "$output_base/$out"; do [ -f "$f" ] && break; done
  [ -f "$f" ] || die "no file for $label"
  install -m 755 "$f" "$HOSTPKG/bin/$name"
done

# --- Rust: the vhost-user daemons ----------------------------------------------------------------------
# Both are written against Linux epoll/eventfd; the crates they use get macOS shims (macos/patches/rust).
# A crate's source in cargo's registry cache (there may be several registries: crates.io, a mirror).
REG() { local d; for d in "$HOME"/.cargo/registry/src/*/"$1"; do [ -d "$d" ] && { echo "$d"; return; }; done; true; }
# Put exact crate versions in cargo's cache: the patches are written against them. name-suffix=... renames
# (two versions of one crate), as in vmm-sys-util-014="=0.14.0".
fetch_crates() {
  local tmp spec name version package
  tmp=$(mktemp -d)
  printf '[package]\nname = "fetch"\nversion = "0.0.0"\nedition = "2021"\n[dependencies]\n' > "$tmp/Cargo.toml"
  for spec in "$@"; do
    name=${spec%%=*}; version=${spec#*=}
    package=$(echo "$name" | sed -E 's/-[0-9]+$//')
    printf '%s = { package = "%s", version = "%s" }\n' "$name" "$package" "$version" >> "$tmp/Cargo.toml"
  done
  mkdir -p "$tmp/src"; echo 'fn main() {}' > "$tmp/src/main.rs"
  ( cd "$tmp" && cargo fetch -q )
  rm -rf "$tmp"
}

log "building vhost-device-vsock $VHOST_DEVICE_VSOCK_VERSION (vsock for adb, VHAL, Bluetooth, tombstones)"
fetch_crates vhost-device-vsock="=$VHOST_DEVICE_VSOCK_VERSION" vhost-user-backend="=0.20.0" \
  vmm-sys-util="=0.15.0" vmm-sys-util-014="=0.14.0"
B="$SRC/vhost-device-vsock"; rm -rf "$B"; mkdir -p "$B"
for c in vmm-sys-util-0.14.0 vmm-sys-util-0.15.0 vhost-user-backend-0.20.0 \
         "vhost-device-vsock-$VHOST_DEVICE_VSOCK_VERSION"; do
  src=$(REG "$c"); [ -n "$src" ] || die "crate $c not in the cargo registry"
  cp -R "$src" "$B/"; chmod -R u+w "$B/$c"
done
for c in vmm-sys-util-0.14.0 vmm-sys-util-0.15.0; do
  ( cd "$B/$c" && patch -s -p1 --no-backup-if-mismatch < "$MACOS_DIR/patches/rust/$c.patch" )
done
cp -R "$MACOS_DIR/patches/rust/epoll-macos-shim" "$B/"
cat > "$B/Cargo.toml" <<EOF
[workspace]
members = ["vhost-device-vsock-$VHOST_DEVICE_VSOCK_VERSION"]
resolver = "2"
[patch.crates-io]
vmm-sys-util = { path = "vmm-sys-util-0.15.0" }
vmm-sys-util-014 = { path = "vmm-sys-util-0.14.0", package = "vmm-sys-util" }
vhost-user-backend = { path = "vhost-user-backend-0.20.0" }
epoll = { path = "epoll-macos-shim" }
EOF
( cd "$B" && cargo build -q --release )
install_bin "$B/target/release/vhost-device-vsock" "$HOSTPKG/bin/vhost_device_vsock"

log "building cf_vhost_user_input (touch, keys, rotary for the WebRTC UI)"
B="$SRC/vhost_user_input"; rm -rf "$B"
cp -R "$CVD_SRC/cuttlefish/host/commands/vhost_user_input" "$B"; chmod -R u+w "$B"
( cd "$B" && cargo fetch -q )
fetch_crates vmm-sys-util="=0.12.1" command-fds="=0.3.3"
for c in vmm-sys-util-0.12.1 command-fds-0.3.3; do
  src=$(REG "$c"); [ -n "$src" ] || die "crate $c not in the cargo registry"
  cp -R "$src" "$B/"; chmod -R u+w "$B/$c"
done
( cd "$B/vmm-sys-util-0.12.1" && patch -s -p1 < "$MACOS_DIR/patches/rust/vmm-sys-util-0.12.1.patch" )
( cd "$B/command-fds-0.3.3" && patch -s -p2 < "$MACOS_DIR/patches/rust/command-fds-0.3.3-macos.patch" )
cat >> "$B/Cargo.toml" <<'TOML'
[patch.crates-io]
vmm-sys-util = { path = "vmm-sys-util-0.12.1" }
command-fds = { path = "command-fds-0.3.3" }
TOML
( cd "$B" && cargo build -q --release )
install_bin "$B/target/release/vhost_user_input" "$HOSTPKG/bin/cf_vhost_user_input"   # its Bazel name

# --- Go ------------------------------------------------------------------------------------------------
log "building the VHAL, the WebRTC operator and Host Orchestrator (Go)"
( cd "$MACOS_DIR/vhal-server" && go build -o "$SRC/vhal_proxy_server" . )
install_bin "$SRC/vhal_proxy_server" "$HOSTPKG/bin/vhal_proxy_server"
( cd "$FRONTEND_SRC/operator" && go build -o "$SRC/webrtc_operator" . )
install_bin "$SRC/webrtc_operator" "$HOSTPKG/bin/webrtc_operator"
( cd "$FRONTEND_SRC/host_orchestrator" && go build -o "$SRC/host_orchestrator" . )
install_bin "$SRC/host_orchestrator" "$HOSTPKG/bin/host_orchestrator"   # the REST API on :2080

# --- From the Android Emulator, and shims ---------------------------------------------------------------
log "netsimd, the Vulkan drivers and the shims"
install_bin "$EMULATOR_DIR/netsimd" "$HOSTPKG/bin/netsimd"   # Bluetooth controller simulator
mkdir -p "$HOSTPKG/usr/share/vulkan/icd.d"
cp "$EMULATOR_DIR"/lib64/vulkan/*.dylib "$EMULATOR_DIR"/lib64/vulkan/*.json "$HOSTPKG/usr/share/vulkan/icd.d/"
for s in newfs_msdos crosvm; do install -m 755 "$MACOS_DIR/shims/$s" "$HOSTPKG/bin/$s"; done

# The WebRTC client is this checkout's, to match its webRTC streamer.
rm -rf "$HOSTPKG/usr/share/webrtc/assets"; mkdir -p "$HOSTPKG/usr/share/webrtc"
cp -R "$CVD_SRC/cuttlefish/host/frontend/webrtc/html_client" "$HOSTPKG/usr/share/webrtc/assets"

# --- Layout --------------------------------------------------------------------------------------------
ln -sfn "$QEMU_PREFIX" "$HOSTPKG/qemu"      # <package>/bin/../qemu/bin, where assemble_cvd looks for QEMU
ln -sfn "$GFXLIB" "$HOSTPKG/gfxlib"         # <qemu>/bin/../../gfxlib, where gfxstream's composer finds ANGLE
rm -rf "$PREFIX/hostpkg"                    # (the layout of earlier versions)
log "package installed in $HOSTPKG"
echo "  cvd: $CVD_BIN   (add $HOSTPKG/bin to PATH to use cvd as on Linux)"

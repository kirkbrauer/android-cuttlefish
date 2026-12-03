#!/usr/bin/env bash
# Fetch guest images from Android CI with `cvd fetch`, and the host package's data files with them.
#
#   fetch-images.sh [phone|headunit ...]     (default: both)
#
# Builds are pinned to the ones this port was tested with; override with PHONE_BUILD / HEADUNIT_BUILD, as
# <build id>/<target> or <branch>/<target> (e.g. aosp-android-latest-release/aosp_cf_arm64_only_phone-userdebug).
# arm64 targets only: the Mac runs arm64 guests.
source "$(dirname "$0")/env.sh"

PHONE_BUILD="${PHONE_BUILD:-17087704/aosp_cf_arm64_only_phone-userdebug}"
HEADUNIT_BUILD="${HEADUNIT_BUILD:-16102939/aosp_cf_arm64_auto-userdebug}"

[ -x "$CVD_BIN" ] || die "build the host package first (make host)"
devices=("$@"); [ ${#devices[@]} -gt 0 ] || devices=(phone headunit)

for d in "${devices[@]}"; do
  case "$d" in
    phone) build=$PHONE_BUILD ;;
    headunit) build=$HEADUNIT_BUILD ;;
    *) die "unknown device $d (phone or headunit)" ;;
  esac
  dir="$IMAGES/$d"
  if [ -f "$dir/super.img" ] && [ -f "$dir/fetcher_config.json" ]; then
    log "$d images already in $dir"
    continue
  fi
  log "fetching $d images ($build) into $dir"
  mkdir -p "$dir"
  PATH="$(cvd_path)" "$CVD_BIN" fetch --default_build="$build" --target_directory="$dir"
done

# Google's host package came with the images. It is a Linux build: only its data files are used (etc/, the
# WebRTC certificates), which are the same for every host.
HOST_DATA="$IMAGES/${devices[0]}"
[ -d "$HOST_DATA/etc" ] || die "no host package data in $HOST_DATA"
log "host package data files from $HOST_DATA"
rm -rf "$HOSTPKG/etc"; cp -R "$HOST_DATA/etc" "$HOSTPKG/etc"
# The Debian package's marker would make cvd swap our binaries for /usr/lib/cuttlefish-common's.
if [ -f "$HOSTPKG/etc/debian_substitution_marker" ]; then
  mv "$HOSTPKG/etc/debian_substitution_marker" "$HOSTPKG/etc/debian_substitution_marker.disabled"
fi
if [ -d "$HOST_DATA/usr/share/webrtc/certs" ]; then
  rm -rf "$HOSTPKG/usr/share/webrtc/certs"; cp -R "$HOST_DATA/usr/share/webrtc/certs" "$HOSTPKG/usr/share/webrtc/"
fi
log "images in $IMAGES"

#!/usr/bin/env bash
# Fetch guest images from Android CI with `cvd fetch`, with Google's host package beside them (a device runs it,
# with this package's macOS tools substituted in).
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

log "images in $IMAGES"

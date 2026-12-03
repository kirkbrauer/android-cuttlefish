#!/usr/bin/env bash
# Run a Cuttlefish device on this Mac.
#
#   device.sh start phone|headunit [instance]    create (or start) it; prints adb and the WebRTC page
#   device.sh stop  phone|headunit               stop it (its disk stays; start again resumes)
#   device.sh remove phone|headunit              stop and delete it
#   device.sh status                             what cvd knows
#
# The instance number (default: 1 for the head unit, 2 for the phone) fixes the device's ports:
# adb 127.0.0.1:(6520+n-1), Bluetooth HCI 127.0.0.1:(7300+n-1). Two devices need two numbers.
source "$(dirname "$0")/env.sh"

OPERATOR_DIR=/tmp/cuttlefish           # where the host tools look for the operator (no /run on macOS)
OPERATOR_HTTP=1080

operator_up() {
  if [ -S "$OPERATOR_DIR/operator" ] && /usr/sbin/lsof -nP -iTCP:$OPERATOR_HTTP -sTCP:LISTEN >/dev/null 2>&1; then
    return
  fi
  log "starting the WebRTC operator on http://localhost:$OPERATOR_HTTP"
  mkdir -p "$OPERATOR_DIR"
  rm -f "$OPERATOR_DIR/operator" "$OPERATOR_DIR/operator_control"
  ( cd "$OPERATOR_DIR" && nohup "$HOSTPKG/bin/webrtc_operator" \
      -socket_path="$OPERATOR_DIR/operator" -control_socket_path="$OPERATOR_DIR/operator_control" \
      -http_port=$OPERATOR_HTTP -listen_addr=127.0.0.1 -stun_servers= > "$OPERATOR_DIR/operator.log" 2>&1 & )
  for _ in $(seq 1 20); do [ -S "$OPERATOR_DIR/operator" ] && return; sleep 0.5; done
  die "the operator did not start: $OPERATOR_DIR/operator.log"
}

env_config() { # device -> JSON for cvd load
  local device=$1 cpus memory
  case "$device" in
    phone) cpus=4 memory=4096 ;;
    headunit) cpus=4 memory=6144 ;;
    *) die "unknown device $device (phone or headunit)" ;;
  esac
  [ -f "$IMAGES/$device/super.img" ] || die "no $device images: make images"
  cat <<JSON
{
  "common": {"group_name": "$device", "host_package": "$IMAGES/$device"},
  "instances": [{"vm": {"cpus": $cpus, "memory_mb": $memory},
                 "disk": {"default_build": "$IMAGES/$device"}}]
}
JSON
}

cvd() { PATH="$(cvd_path)" "$CVD_BIN" "$@"; }

group_status() { # device -> status, or empty if there is no such group
  cvd fleet 2>/dev/null | python3 -c '
import json, sys
for g in json.load(sys.stdin).get("groups", []):
    if g["group_name"] == sys.argv[1]:
        print(g["instances"][0].get("status", "")); break' "$1"
}

cmd=${1:-}; device=${2:-}
case "$cmd" in
  start)
    [ -n "$device" ] || die "usage: device.sh start phone|headunit [instance]"
    default_instance=1; [ "$device" = phone ] && default_instance=2
    instance=${3:-$default_instance}
    operator_up
    status=$(group_status "$device")
    if [ "$status" = Running ]; then
      log "$device is already running"
    elif [ -n "$status" ]; then
      log "starting $device"
      cvd --group_name="$device" start --report_anonymous_usage_stats=n
    else
      log "creating $device as instance $instance (the first boot takes a minute or two)"
      mkdir -p "$PREFIX/run"
      env_config "$device" > "$PREFIX/run/$device.json"
      cvd load "$PREFIX/run/$device.json" --instance_nums="$instance"
    fi
    port=$(cvd fleet 2>/dev/null | python3 -c '
import json, sys
for g in json.load(sys.stdin)["groups"]:
    if g["group_name"] == sys.argv[1]:
        i = g["instances"][0]; print(i.get("adb_port", ""), i.get("webrtc_device_id", ""))' "$device")
    set -- $port
    log "$device is up"
    echo "  adb:    adb connect 127.0.0.1:$1"
    echo "  screen: http://localhost:$OPERATOR_HTTP/devices/$2/files/client.html"
    ;;
  stop) cvd --group_name="$device" stop ;;
  remove) cvd --group_name="$device" remove ;;
  status) cvd fleet ;;
  *) sed -n 2,10p "$0"; exit 1 ;;
esac

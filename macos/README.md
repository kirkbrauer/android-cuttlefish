# Cuttlefish on macOS (Apple Silicon)

This branch (`darwin-boot`) runs Android Cuttlefish devices natively on an Apple Silicon Mac. The guests run on
QEMU with Hypervisor.framework, and their graphics are accelerated on the Mac's GPU (gfxstream with ANGLE and
kosmickrisp, Mesa's Vulkan on Metal). Every Cuttlefish host service the devices need runs natively: VHAL, adb, the
WebRTC screen, touch, Bluetooth and Wi-Fi.

Everything is built from source here; nothing is installed outside `PREFIX` (default `~/cuttlefish-macos`).

## 1. Prerequisites

```console
$ xcode-select --install                    # Command Line Tools: they must include MacOSX26.5.sdk
$ brew install bazelisk meson ninja pkgconf glib pixman libslirp opus go rustup uv
$ rustup default stable
```

and the Android SDK (Android Studio, or the command line tools) with the emulator and platform tools:

```console
$ $ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager emulator platform-tools
```

The Android Emulator is not run. Its package has the native macOS graphics libraries (gfxstream's host backend,
ANGLE, MoltenVK, kosmickrisp) and the Bluetooth simulator (netsimd) that Cuttlefish uses here. This was tested with
Emulator 37.2.12; `make deps` says if yours differs.

Check everything with:

```console
$ cd macos
$ make deps
```

## 2. Build, and fetch the guest images

```console
$ make            # deps, qemu, host, images
```

| Step | What it does | Time |
| --- | --- | --- |
| `make qemu` | Collects the Emulator's graphics libraries, then builds rutabaga_gfx and QEMU 11.1 with this port's patch | ~15 min |
| `make host` | Bazel builds the host tools of this checkout, cargo the vhost-user daemons, Go the VHAL and the operator | ~1 h the first time |
| `make images` | `cvd fetch` of the arm64 phone and head unit (AAOS) builds from Android CI, about 4 GB each, with Google's host package data | ~5 min |

The builds are pinned: phone `17087704/aosp_cf_arm64_only_phone-userdebug`, head unit
`16102939/aosp_cf_arm64_auto-userdebug`. Set `PHONE_BUILD` or `HEADUNIT_BUILD` to another `<build>/<target>` or
`<branch>/<target>` to try others.

## 3. Run a device

```console
$ make start DEVICE=headunit
==> headunit is up
  adb:    adb connect 127.0.0.1:6520
  screen: http://localhost:1080/devices/headunit-1-1/files/client.html
$ make start DEVICE=phone            # instance 2: adb 127.0.0.1:6521
$ make stop DEVICE=phone             # make start resumes it; make remove deletes it
```

The **instance number** (`INSTANCE=n`) fixes a device's ports, so two devices on one Mac need two numbers. The
defaults are 1 for the head unit and 2 for the phone.

| | Instance n |
| --- | --- |
| adb | 127.0.0.1:(6520 + n - 1) |
| Bluetooth HCI (netsim) | 127.0.0.1:(7300 + n - 1) |
| Wi-Fi medium (wmediumd API) | /tmp/cf_env_&lt;uid&gt;/env-n/wmediumd_api_server |
| Wi-Fi radio addresses | 02:15:(b2 + n - 1):00:0x:00 |

## What is different from Linux Cuttlefish

- **VMM:** QEMU with HVF; crosvm has no macOS backend.
- **Wi-Fi:** the guest's radio is mac80211_hwsim on wmediumd, as with crosvm (QEMU's generic vhost-user device).
  There is no OpenWrt access point, so devices use their own access points and Wi-Fi Direct groups.
- **Audio:** off (Cuttlefish's audio server needs `SOCK_SEQPACKET` unix sockets).
- **Not available:** the modem simulator, UWB, NFC, and a host Weaver. Without the host Weaver, the lock screen has
  no Weaver-backed protection.

## Troubleshooting

- **`Killed: 9` from a host tool:** a signed binary was overwritten in place. The scripts replace binaries
  (`rm`, then `cp`, then `codesign`); do the same by hand.
- **Linker errors mentioning `arm64e`:** the build used SDK 27. Install Command Line Tools with MacOSX26.5.sdk.
- **Another QEMU is first on PATH (Homebrew's):** the host tools use `PREFIX/qemu` regardless, through the host
  package's `qemu` link.
- **A device does not start after a crash:** `make status`, then `make remove DEVICE=...`. Host processes exit with
  their launcher, so nothing should be left holding the ports.
- **Logs:** `/var/tmp/cvd/<uid>/<group>/home/cuttlefish/instances/cvd-<n>/logs/launcher.log`.

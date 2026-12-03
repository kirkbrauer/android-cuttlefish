# Cuttlefish on macOS (Apple Silicon): build the host tools from this checkout, fetch guest images, and run a
# device. See README.md.
#
#   make                 deps + qemu + host + images: everything a device needs
#   make deps            check the prerequisites (changes nothing)
#   make qemu            the graphics stack and QEMU
#   make host            the Cuttlefish host package
#   make images          guest images for the phone and the head unit (cvd fetch)
#   make start DEVICE=phone|headunit [INSTANCE=n]    run a device; prints adb and the WebRTC page
#   make stop DEVICE=...  /  make remove DEVICE=...  /  make status
#   make package         a relocatable release tarball (PREFIX/dist)
#
# Everything goes under PREFIX (default ~/cuttlefish-macos).

SHELL := /bin/bash
S := $(CURDIR)/scripts

.PHONY: all deps qemu host images start stop remove status package
all: deps qemu host images

deps:        ; $(S)/deps.sh
qemu:        ; $(S)/build-qemu.sh
host:        ; $(S)/build-host.sh
images:      ; $(S)/fetch-images.sh $(DEVICES)
start:       ; $(S)/device.sh start $(DEVICE) $(INSTANCE)
stop:        ; $(S)/device.sh stop $(DEVICE)
remove:      ; $(S)/device.sh remove $(DEVICE)
status:      ; $(S)/device.sh status

package:     ; $(S)/package.sh

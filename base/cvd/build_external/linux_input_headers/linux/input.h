/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * Minimal <linux/input.h> for macOS builds.
 *
 * Cuttlefish's webRTC frontend and input_connector use only the event-code
 * constants (BTN_*, KEY_*, ABS_*, EV_*) from this header -- 151 of them, with no
 * structs and no EVIOC* ioctls. Those codes are the virtio-input wire ABI the
 * Android guest expects, so they must match Linux exactly rather than be
 * approximated; input-event-codes.h beside this file is the unmodified UAPI
 * header, taken from the Android NDK sysroot.
 *
 * The real <linux/input.h> also pulls in <linux/types.h> and the input_event /
 * input_absinfo structs plus ioctls, none of which are used here and none of
 * which have a macOS meaning.
 */
#ifndef _MACOS_SHIM_LINUX_INPUT_H
#define _MACOS_SHIM_LINUX_INPUT_H

#include <linux/input-event-codes.h>

#endif /* _MACOS_SHIM_LINUX_INPUT_H */

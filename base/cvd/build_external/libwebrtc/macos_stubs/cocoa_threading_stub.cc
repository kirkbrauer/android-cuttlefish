/*
 * InitCocoaMultiThreading() for headless macOS builds.
 *
 * libwebrtc's ThreadManager constructor calls this under WEBRTC_MAC. Upstream
 * implements it in rtc_base/system/cocoa_threading.mm, which is Objective-C++
 * and so cannot be compiled by a cc_library; building it properly would mean
 * pulling in bazel's Apple CC toolchain for one 10-line function.
 *
 * What upstream does is force the Cocoa runtime out of single-threaded mode by
 * detaching one throwaway NSThread, because AppKit only becomes thread-safe
 * after the first detachNewThreadSelector. That matters for a process with a
 * Cocoa UI. Cuttlefish's webRTC frontend is a headless streamer: it links no
 * AppKit, creates no NSApplication and draws nothing, so there is no Cocoa
 * runtime state to protect. libwebrtc's own threads are pthreads and are
 * unaffected.
 *
 * If this binary ever gains a Cocoa UI, replace this with the real
 * implementation via an objc_library and the Apple CC toolchain.
 */

void InitCocoaMultiThreading() {}

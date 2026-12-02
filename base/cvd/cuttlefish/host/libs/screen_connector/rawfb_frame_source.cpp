/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Frame source for VMMs that cannot host a Wayland compositor connection.
//
// The usual path runs a Wayland server here and has the *guest* connect to it,
// which requires the VMM to hand the guest a Wayland socket -- crosvm's
// --wayland-sock. qemu has no equivalent, so under qemu the Wayland server
// never gets a client and no frames are ever produced.
//
// This implementation instead accepts a connection from the *host* side: qemu's
// "rawfb" display backend (-display rawfb,path=...) connects and pushes an
// uncompressed framebuffer, one header plus one full frame per refresh. The
// pixel format matches what a Wayland FrameSource delivers -- a DRM fourcc, a
// stride, and a pointer to host memory -- so nothing downstream changes.

#include "cuttlefish/host/libs/screen_connector/rawfb_frame_source.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <utility>
#include <vector>

#include "absl/log/check.h"
#include "absl/log/log.h"

#include "cuttlefish/host/libs/config/cuttlefish_config.h"
#include "cuttlefish/result/expect.h"

namespace cuttlefish {
namespace {

// Must match ui/rawfb.c in the qemu tree.
constexpr uint32_t kRawFbMagic = 0x52465831;  // "RFX1"
constexpr uint32_t kRawFbVersion = 1;

struct __attribute__((packed)) RawFbHeader {
  uint32_t magic;
  uint32_t version;
  uint32_t display;
  uint32_t width;
  uint32_t height;
  uint32_t stride;
  uint32_t fourcc;
  uint32_t size;
};
static_assert(sizeof(RawFbHeader) == 32, "rawfb header must be 32 bytes");

// A frame can exceed one read(), so loop. Returns false on EOF or error.
bool ReadExactly(int fd, void* buf, size_t len) {
  uint8_t* p = static_cast<uint8_t*>(buf);
  while (len > 0) {
    ssize_t n = read(fd, p, len);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      LOG(ERROR) << "rawfb: read failed: " << strerror(errno);
      return false;
    }
    if (n == 0) {
      return false;  // producer closed
    }
    p += n;
    len -= static_cast<size_t>(n);
  }
  return true;
}

}  // namespace

Result<std::unique_ptr<RawFbFrameSource>> RawFbFrameSource::Create(
    int server_fd) {
  CF_EXPECT(server_fd >= 0, "rawfb: invalid frame server fd");
  return std::unique_ptr<RawFbFrameSource>(new RawFbFrameSource(server_fd));
}

RawFbFrameSource::RawFbFrameSource(int server_fd) : server_fd_(server_fd) {}

RawFbFrameSource::~RawFbFrameSource() {
  running_ = false;
  if (server_fd_ >= 0) {
    // Unblock a thread parked in accept().
    shutdown(server_fd_, SHUT_RDWR);
  }
  if (thread_.joinable()) {
    thread_.join();
  }
  if (server_fd_ >= 0) {
    close(server_fd_);
  }
}

void RawFbFrameSource::SetFrameCallback(FrameCallback frame_callback) {
  {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    frame_callback_ = std::move(frame_callback);
  }
  MaybeStartReadLoop();
}

void RawFbFrameSource::SetDisplayEventCallback(
    DisplayEventCallback event_callback) {
  {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    event_callback_ = std::move(event_callback);

    // Announce the configured displays immediately, rather than waiting for the
    // first frame to reveal them.
    //
    // main.cpp calls streamer->Register() right after constructing the
    // DisplayHandler, and Register() sends the operator a snapshot of the
    // streamer's display list. On the Wayland path the guest has already created
    // its surfaces by then, so that list is populated. Here the first frame can
    // arrive much later -- after the guest's GPU stack is up -- so registering
    // first would report "displays":[] and a client would find nothing to
    // stream. The geometry comes from the same config the VMM used to create the
    // virtio-gpu scanouts, and a later frame whose size differs re-announces it.
    // Announce only display 0. The config may list more, but a display exists
    // for the client only if the guest actually scans out to it: any extra
    // <video> element stays at videoWidth/videoHeight 0, and because
    // scaleDisplayCoordinates() in the client's touch.js divides by
    // videoWidth/offsetWidth, a dead element both skews the flex layout that
    // sizes its live sibling and swallows pointer events aimed at it. The
    // observed symptom is touches landing in semi-random places and clicks on
    // one display arriving on the other.
    //
    // Extra displays are announced from the read loop below when their first
    // frame actually arrives, which is the same "a surface now exists" signal
    // Wayland gives upstream. On this stack the guest's hwcomposer reports a
    // single HWC display (card0-Virtual-2 stays "disconnected" and QEMU only
    // ever emits virtio_gpu_cmd_set_scanout id 0), so display 1 correctly never
    // appears -- see the max_outputs note in qemu_manager.cpp.
    auto config = CuttlefishConfig::Get();
    if (config && event_callback_) {
      auto instance = config->ForDefaultInstance();
      const auto& displays = instance.display_configs();
      if (!displays.empty()) {
        const auto w = static_cast<uint32_t>(displays[0].width);
        const auto h = static_cast<uint32_t>(displays[0].height);
        known_displays_[0] = {w, h};
        LOG(INFO) << "rawfb: announcing configured display 0 " << w << "x" << h
                  << " (" << displays.size()
                  << " configured; the rest are announced on their first frame)";
        event_callback_(DisplayCreatedEvent{0, w, h});
      }
    }
  }
  MaybeStartReadLoop();
}

// Start reading only once both callbacks are set, so the first frame is never
// consumed before it can be both rendered and announced.
void RawFbFrameSource::MaybeStartReadLoop() {
  std::lock_guard<std::mutex> lock(callback_mutex_);
  if (thread_.joinable() || !frame_callback_ || !event_callback_) {
    return;
  }
  running_ = true;
  thread_ = std::thread([this]() { ReadLoop(); });
}

void RawFbFrameSource::ReadLoop() {
  std::vector<uint8_t> frame;

  while (running_) {
    int client = accept(server_fd_, nullptr, nullptr);
    if (client < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (running_) {
        LOG(ERROR) << "rawfb: accept failed: " << strerror(errno);
      }
      return;
    }
    LOG(INFO) << "rawfb: display producer connected";

    while (running_) {
      RawFbHeader hdr;
      if (!ReadExactly(client, &hdr, sizeof(hdr))) {
        break;
      }
      if (hdr.magic != kRawFbMagic) {
        LOG(ERROR) << "rawfb: bad magic " << std::hex << hdr.magic
                   << "; stream is out of sync, dropping connection";
        break;
      }
      if (hdr.version != kRawFbVersion) {
        LOG(ERROR) << "rawfb: unsupported version " << hdr.version;
        break;
      }
      // Guard against a corrupt header asking for an absurd allocation.
      if (hdr.size == 0 || hdr.size > (64u << 20) ||
          hdr.size < hdr.stride * hdr.height) {
        LOG(ERROR) << "rawfb: implausible frame size " << hdr.size << " for "
                   << hdr.width << "x" << hdr.height << " stride "
                   << hdr.stride;
        break;
      }

      frame.resize(hdr.size);
      if (!ReadExactly(client, frame.data(), hdr.size)) {
        break;
      }

      std::lock_guard<std::mutex> lock(callback_mutex_);

      // The streamer builds its display list from these events -- without them
      // the device registers with "displays":[] and the client has nothing to
      // show. Wayland raises them when the guest creates a surface; here the
      // first frame for a display, and any later geometry change, is the
      // equivalent signal.
      // Only announce displays we have not seen. Do NOT re-announce on a size
      // change: DisplayHandler turns DisplayDestroyed into RemoveDisplay, which
      // tears down the video track a connected client has already bound its
      // touch handler and <video> element to, and the client does not rebind. The
      // guest's first frames are often a smaller boot resolution than the
      // configured one, so re-announcing would break input on every session.
      // Note: nothing rescales frames to the announced track size; see the
      // mismatch branch below.
      auto known = known_displays_.find(hdr.display);
      if (known == known_displays_.end()) {
        known_displays_[hdr.display] = {hdr.width, hdr.height};
        if (event_callback_) {
          event_callback_(
              DisplayCreatedEvent{hdr.display, hdr.width, hdr.height});
        }
      } else if (known->second.first != hdr.width ||
                 known->second.second != hdr.height) {
        // The frames do not match the size the track was created with. Nothing
        // rescales them -- DisplayHandler wraps the pixels at their header size
        // and hands them straight to the encoder -- so the browser's
        // videoWidth/videoHeight follow the frame, not the announcement. The
        // client's scaleDisplayCoordinates() then maps pointer coordinates
        // against the wrong geometry and touches land away from where they were
        // aimed. Log it once per size so this is visible rather than silent.
        LOG(ERROR) << "rawfb: display " << hdr.display << " frames are "
                   << hdr.width << "x" << hdr.height << " but the track was "
                   << "created " << known->second.first << "x"
                   << known->second.second
                   << "; touch coordinates will be misaligned";
        known->second = {hdr.width, hdr.height};
      }

      if (frame_callback_) {
        frame_callback_(hdr.display, hdr.width, hdr.height, hdr.fourcc,
                        hdr.stride, frame.data());
      }
    }

    LOG(INFO) << "rawfb: display producer disconnected";
    close(client);
  }
}

}  // namespace cuttlefish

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

#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "cuttlefish/host/libs/screen_connector/frame_source.h"
#include "cuttlefish/host/libs/wayland/wayland_server_callbacks.h"
#include "cuttlefish/result/result_type.h"

namespace cuttlefish {

// A FrameSource for VMMs that cannot give the guest a Wayland socket (qemu).
// It accepts a connection from the *host* side instead: qemu's "rawfb" display
// backend (-display rawfb,path=...) connects and pushes one uncompressed
// framebuffer per refresh. See ui/rawfb.c in the qemu tree for the producer.
class RawFbFrameSource : public FrameSource {
 public:
  // Takes ownership of `server_fd`, a listening unix socket.
  static Result<std::unique_ptr<RawFbFrameSource>> Create(int server_fd);

  ~RawFbFrameSource() override;
  RawFbFrameSource(const RawFbFrameSource&) = delete;
  RawFbFrameSource& operator=(const RawFbFrameSource&) = delete;

  void SetFrameCallback(FrameCallback callback) override;
  void SetDisplayEventCallback(DisplayEventCallback callback) override;

 private:
  explicit RawFbFrameSource(int server_fd);

  void ReadLoop();
  void MaybeStartReadLoop();

  int server_fd_ = -1;
  std::atomic<bool> running_{false};
  std::thread thread_;
  // display number -> (width, height), so a new display can be detected from
  // the frame headers alone.
  std::map<uint32_t, std::pair<uint32_t, uint32_t>> known_displays_;
  std::mutex callback_mutex_;
  FrameCallback frame_callback_;
  DisplayEventCallback event_callback_;
};

}  // namespace cuttlefish

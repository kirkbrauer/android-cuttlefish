//
// Copyright (C) 2020 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
//

#include "cuttlefish/host/frontend/webrtc/libdevice/server_connection.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "absl/log/log.h"
#include "json/json.h"

#include "cuttlefish/common/libs/fs/fd.h"
#include "cuttlefish/common/libs/fs/shared_fd.h"
#include "cuttlefish/common/libs/fs/shared_select.h"

namespace cuttlefish {
namespace webrtc_streaming {

// ServerConnection over Unix socket
// macOS does not implement SOCK_SEQPACKET for AF_UNIX; see Connect().
#ifdef __APPLE__
constexpr int kUnixSocketType = SOCK_STREAM;

// Read exactly len bytes, since a stream socket may return them in pieces.
// Returns false on EOF or error.
bool RecvExactly(SharedFD& conn, void* buf, size_t len) {
  uint8_t* p = static_cast<uint8_t*>(buf);
  while (len > 0) {
    auto n = conn->Recv(p, len, 0);
    if (n <= 0) {
      return false;
    }
    p += n;
    len -= static_cast<size_t>(n);
  }
  return true;
}
#else
constexpr int kUnixSocketType = SOCK_SEQPACKET;
#endif

class UnixServerConnection : public ServerConnection {
 public:
  UnixServerConnection(const std::string& addr,
                       std::weak_ptr<ServerConnectionObserver> observer);
  ~UnixServerConnection() override;

  bool Send(const Json::Value& msg) override;

 private:
  void Connect() override;
  void StopThread();
  void ReadLoop();

  const std::string addr_;
  SharedFD conn_;
  std::mutex write_mtx_;
  std::weak_ptr<ServerConnectionObserver> observer_;
  // The event fd must be declared before the thread to ensure it's initialized
  // before the thread starts and is safe to be accessed from it.
  SharedFD thread_notifier_;
  std::atomic_bool running_ = false;
  std::thread thread_;
};

std::unique_ptr<ServerConnection> ServerConnection::Connect(
    const std::string& operator_path,
    std::weak_ptr<ServerConnectionObserver> observer) {
  std::unique_ptr<ServerConnection> ret(
      new UnixServerConnection(operator_path, observer));
  ret->Connect();
  return ret;
}

void ServerConnection::Reconnect() { Connect(); }

// UnixServerConnection implementation

UnixServerConnection::UnixServerConnection(
    const std::string& addr, std::weak_ptr<ServerConnectionObserver> observer)
    : addr_(addr), observer_(observer) {}

UnixServerConnection::~UnixServerConnection() { StopThread(); }

bool UnixServerConnection::Send(const Json::Value& msg) {
  Json::StreamWriterBuilder factory;
  auto str = Json::writeString(factory, msg);
  std::lock_guard<std::mutex> lock(write_mtx_);
#ifdef __APPLE__
  // SOCK_STREAM: prefix the length so the peer can find the boundary. Written in
  // one call together with the payload so a message is never split by a partial
  // write at the front.
  std::vector<uint8_t> framed(sizeof(uint32_t) + str.size());
  const uint32_t len = static_cast<uint32_t>(str.size());
  memcpy(framed.data(), &len, sizeof(len));
  memcpy(framed.data() + sizeof(len), str.data(), str.size());
  size_t sent = 0;
  while (sent < framed.size()) {
    auto n = conn_->Send(framed.data() + sent, framed.size() - sent, 0);
    if (n <= 0) {
      LOG(ERROR) << "Failed to send data to signaling server: "
                 << conn_->StrError();
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
#else
  auto res =
      conn_->Send(reinterpret_cast<const uint8_t*>(str.c_str()), str.size(), 0);
  if (res < 0) {
    LOG(ERROR) << "Failed to send data to signaling server: "
               << conn_->StrError();
    // Don't call OnError() here, the receiving thread probably did it already
    // or is about to do it.
  }
  // A SOCK_SEQPACKET unix socket will send the entire message or fail, but it
  // won't send a partial message.
  return res == str.size();
#endif
}

void UnixServerConnection::Connect() {
  // The thread could be running if this is a Reconnect
  StopThread();

  // macOS has no AF_UNIX SOCK_SEQPACKET, so fall back to SOCK_STREAM and
  // reintroduce message boundaries with a 4-byte length prefix. The operator
  // does the same (see liboperator/operator/operator.go). Everything above this
  // layer still sees whole messages.
  conn_ = SharedFD::SocketLocalClient(addr_, false, kUnixSocketType);
  if (!conn_->IsOpen()) {
    LOG(ERROR) << "Failed to connect to unix socket: " << conn_->StrError();
    if (auto o = observer_.lock(); o) {
      o->OnError("Failed to connect to unix socket");
    }
    return;
  }
  thread_notifier_ = Fd::Event().value_or(Fd());
  if (!thread_notifier_->IsOpen()) {
    LOG(ERROR) << "Failed to create eventfd for background thread: "
               << thread_notifier_->StrError();
    if (auto o = observer_.lock(); o) {
      o->OnError("Failed to create eventfd for background thread");
    }
    return;
  }
  if (auto o = observer_.lock(); o) {
    o->OnOpen();
  }
  // Start the thread
  running_ = true;
  thread_ = std::thread([this]() { ReadLoop(); });
}

void UnixServerConnection::StopThread() {
  running_ = false;
  if (!thread_notifier_->IsOpen()) {
    // The thread won't be running if this isn't open
    return;
  }
  if (thread_notifier_->EventfdWrite(1) < 0) {
    LOG(ERROR) << "Failed to notify background thread, this thread may block";
  }
  if (thread_.joinable()) {
    thread_.join();
  }
}

void UnixServerConnection::ReadLoop() {
  if (!thread_notifier_->IsOpen()) {
    LOG(ERROR) << "The UnixServerConnection's background thread is unable to "
                  "receive notifications so it can't run";
    return;
  }
  std::vector<uint8_t> buffer(4096, 0);
  while (running_) {
    SharedFDSet rset;
    rset.Set(thread_notifier_);
    rset.Set(conn_);
    auto res = Select(&rset, nullptr, nullptr, nullptr);
    if (res < 0) {
      LOG(ERROR) << "Failed to select from background thread";
      break;
    }
    if (rset.IsSet(thread_notifier_)) {
      eventfd_t val;
      auto res = thread_notifier_->EventfdRead(&val);
      if (res < 0) {
        LOG(ERROR) << "Error reading from event fd: "
                   << thread_notifier_->StrError();
        break;
      }
    }
    if (rset.IsSet(conn_)) {
#ifdef __APPLE__
      // Read the 4-byte length, then exactly that many payload bytes. MSG_TRUNC
      // and MSG_PEEK-for-size are Linux extensions and there are no datagram
      // boundaries to discover here anyway.
      uint32_t msg_len = 0;
      if (!RecvExactly(conn_, &msg_len, sizeof(msg_len))) {
        auto observer = observer_.lock();
        if (observer) {
          observer->OnClose();
        }
        break;
      }
      if (msg_len > (16u << 20)) {
        LOG(ERROR) << "Signaling message length " << msg_len
                   << " is implausible; the stream is out of sync";
        if (auto observer = observer_.lock(); observer) {
          observer->OnError("signaling stream out of sync");
        }
        return;
      }
      buffer.resize(msg_len);
      if (msg_len > 0 && !RecvExactly(conn_, buffer.data(), msg_len)) {
        auto observer = observer_.lock();
        if (observer) {
          observer->OnClose();
        }
        break;
      }
      if (auto observer = observer_.lock(); observer) {
        observer->OnReceive(buffer.data(), msg_len, false);
      }
      continue;
#else
      auto size = conn_->Recv(buffer.data(), 0, MSG_TRUNC | MSG_PEEK);
      if (size > buffer.size()) {
        // Enlarge enough to accommodate size bytes and be a multiple of 4096
        auto new_size = (size + 4095) & ~4095;
        buffer.resize(new_size);
      }
      auto res = conn_->Recv(buffer.data(), buffer.size(), MSG_TRUNC);
      if (res < 0) {
        LOG(ERROR) << "Failed to read from server: " << conn_->StrError();
        if (auto observer = observer_.lock(); observer) {
          observer->OnError(conn_->StrError());
        }
        return;
      }
      if (res == 0) {
        auto observer = observer_.lock();
        if (observer) {
          observer->OnClose();
        }
        break;
      }
      auto observer = observer_.lock();
      if (observer) {
        observer->OnReceive(buffer.data(), res, false);
      }
#endif
    }
  }
}

}  // namespace webrtc_streaming
}  // namespace cuttlefish

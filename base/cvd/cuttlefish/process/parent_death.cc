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

#include "cuttlefish/process/parent_death.h"

#include <signal.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/prctl.h>
#endif

#ifdef __APPLE__
#include <errno.h>
#include <sys/event.h>
#include <sys/types.h>
#endif

namespace cuttlefish {

#ifdef __APPLE__
namespace {

// The sentinel: never returns.
[[noreturn]] void WatchParent(pid_t parent, pid_t child, int signal) {
  // Hold nothing open for anyone: a pipe end kept here would keep its reader
  // from seeing EOF for as long as the child lives.
  const int max_fd = static_cast<int>(sysconf(_SC_OPEN_MAX));
  for (int fd = 0; fd < (max_fd > 0 ? max_fd : 1024); fd++) {
    close(fd);
  }
  int kq = kqueue();
  if (kq < 0) {
    _exit(1);
  }
  struct kevent changes[2];
  EV_SET(&changes[0], parent, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0,
         nullptr);
  EV_SET(&changes[1], child, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0,
         nullptr);
  struct kevent events[2];
  // EV_RECEIPT: an error for either registration comes back as an event, so
  // one that is already gone (ESRCH) is seen at once.
  for (auto& change : changes) {
    change.flags |= EV_RECEIPT;
  }
  int n = kevent(kq, changes, 2, events, 2, nullptr);
  for (int i = 0; i < n; i++) {
    if ((events[i].flags & EV_ERROR) && events[i].data != 0) {
      if (static_cast<pid_t>(events[i].ident) == parent) {
        kill(child, signal);  // the parent was gone before we watched
      }
      _exit(0);
    }
  }
  if (getppid() != child || kill(parent, 0) != 0) {
    kill(child, signal);  // the parent exited before the kevent was armed
    _exit(0);
  }
  for (;;) {
    struct kevent event;
    n = kevent(kq, nullptr, 0, &event, 1, nullptr);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n == 1 && static_cast<pid_t>(event.ident) == parent) {
      kill(child, signal);
    }
    _exit(0);
  }
}

}  // namespace
#endif

void SignalOnParentDeath(int signal) {
#ifdef __linux__
  prctl(PR_SET_PDEATHSIG, signal);
#elif defined(__APPLE__)
  const pid_t child = getpid();
  const pid_t parent = getppid();
  if (parent <= 1) {
    return;  // already orphaned, or a child of launchd: nothing to follow
  }
  pid_t sentinel = fork();
  if (sentinel == 0) {
    WatchParent(parent, child, signal);
  }
  // On failure (-1) the child runs unwatched, as it did before.
#else
  (void)signal;
#endif
}

}  // namespace cuttlefish

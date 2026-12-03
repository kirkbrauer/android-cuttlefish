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

namespace cuttlefish {

/**
 * Sends `signal` to the calling process when its parent exits: Linux's
 * `prctl(PR_SET_PDEATHSIG, signal)`.
 *
 * On Linux that is the prctl. macOS has no such thing, so a sentinel process
 * is forked that waits with kqueue (EVFILT_PROC, NOTE_EXIT) for either the
 * caller or the caller's parent to exit: on the parent's exit it signals the
 * caller, on the caller's it exits. It closes every descriptor it inherited
 * first, so it holds no pipe or socket open on anyone's behalf.
 *
 * Only async-signal-safe calls are made: it may be called in the child
 * between fork() and exec().
 */
void SignalOnParentDeath(int signal);

}  // namespace cuttlefish

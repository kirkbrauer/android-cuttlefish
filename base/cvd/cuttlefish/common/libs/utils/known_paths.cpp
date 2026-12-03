/*
 * Copyright (C) 2018 The Android Open Source Project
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

#include "cuttlefish/common/libs/utils/known_paths.h"

#include <string>

#include "cuttlefish/common/libs/utils/environment.h"

namespace cuttlefish {

std::string TempDir() {
#ifdef __APPLE__
  // macOS gives every user a TMPDIR under /var/folders/ of about 50
  // characters. The unix sockets Cuttlefish makes under it (gRPC servers,
  // vhost-user, the control socket) then pass the 103 characters sun_path
  // allows. Use it only when it leaves room.
  const std::string tmpdir = StringFromEnv("TMPDIR", "/tmp");
  return tmpdir.size() <= 24 ? tmpdir : "/tmp";
#else
  return StringFromEnv("TMPDIR", "/tmp");
#endif
}

}  // namespace cuttlefish

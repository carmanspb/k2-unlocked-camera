// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 K2 Unlocked contributors
#include "camera_wait.h"

#include <poll.h>

int camera_wait(int camera_fd, int transport_fd, int connected, int timeout_ms) {
  struct pollfd fds[2] = {{.fd = connected ? camera_fd : -1, .events = POLLIN},
                          {.fd = transport_fd, .events = POLLIN}};
  return poll(fds, 2, timeout_ms);
}

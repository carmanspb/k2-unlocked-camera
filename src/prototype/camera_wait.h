// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 K2 Unlocked contributors
#ifndef K2_CAMERA_WAIT_H
#define K2_CAMERA_WAIT_H

// Ignore capture readiness until the transport can consume video.
int camera_wait(int camera_fd, int transport_fd, int connected, int timeout_ms);

#endif

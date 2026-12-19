// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 K2 Unlocked contributors
#include "camera_wait.h"

#include <stdio.h>
#include <time.h>
#include <unistd.h>

static long elapsed_ms(struct timespec start, struct timespec end) {
  return (end.tv_sec - start.tv_sec) * 1000 + (end.tv_nsec - start.tv_nsec) / 1000000;
}

int main(void) {
  int camera[2], transport[2];
  if (pipe(camera) || pipe(transport)) return 1;
  // Model a camera with queued frames throughout a stalled ICE handshake.
  if (write(camera[1], "x", 1) != 1) return 1;
  for (int i = 0; i < 3; i++) {
    struct timespec start, end;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) return 1;
    int ready = camera_wait(camera[0], transport[0], 0, 40);
    if (clock_gettime(CLOCK_MONOTONIC, &end)) return 1;
    if (ready != 0 || elapsed_ms(start, end) < 20) {
      fprintf(stderr, "Unread capture data bypassed the disconnected wait\n");
      return 1;
    }
  }
  // ICE must still wake the loop before video is usable.
  if (write(transport[1], "x", 1) != 1) return 1;
  if (camera_wait(camera[0], transport[0], 0, 0) != 1) return 1;
  char byte;
  if (read(transport[0], &byte, 1) != 1) return 1;
  // Once connected, the same queued camera frame must wake the loop.
  if (camera_wait(camera[0], transport[0], 1, 0) != 1) return 1;
  close(camera[0]);
  close(camera[1]);
  close(transport[0]);
  close(transport[1]);
  return 0;
}

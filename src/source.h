// SPDX-License-Identifier: GPL-3.0-only
#ifndef K2_SOURCE_H
#define K2_SOURCE_H
#include <stddef.h>
#include <stdint.h>
#define K2_FRAME_MAX (2 * 1024 * 1024)
typedef struct {
  int fd;
  int reported_buffer_error;
  unsigned width, height, fps, count;
  struct {
    void* data;
    size_t size;
  } buffers[4];
  uint8_t* fixture;
  size_t fixture_size, offset;
  uint64_t due_ms;
} CameraSource;
uint64_t monotonic_ms(void);
int source_open(CameraSource*, const char* device, const char* fixture, unsigned, unsigned,
                unsigned);
void source_close(CameraSource*);
void source_keyframe(CameraSource*);
// Copies one access unit; zero means not ready, negative means capture error.
int source_read(CameraSource*, uint8_t*, size_t, int* bad_buffer);
int h264_has(const uint8_t*, size_t, unsigned type);
#endif

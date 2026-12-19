// SPDX-License-Identifier: GPL-3.0-only
#ifndef K2_SNAPSHOT_H
#define K2_SNAPSHOT_H
#include <stddef.h>
#include <stdint.h>
int snapshot_jpeg(const char* executable, const uint8_t* h264, size_t size, unsigned frames, int ai,
                  uint8_t** jpeg, size_t* jpeg_size);
int snapshot_nv12(const uint8_t* h264, size_t size, unsigned frames, uint8_t** output,
                  size_t* output_size);
typedef void (*SnapshotAIReady)(const uint8_t* frame, size_t size, void* data);
int snapshot_pair(const uint8_t* h264, size_t size, unsigned frames, SnapshotAIReady on_ai,
                  void* data, uint8_t** jpeg, size_t* jpeg_size);
#endif

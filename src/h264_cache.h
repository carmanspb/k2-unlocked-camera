// SPDX-License-Identifier: MIT
#ifndef K2_H264_CACHE_H
#define K2_H264_CACHE_H
#include "source.h"
typedef struct {
  uint8_t* data;
  size_t size;
  unsigned frames;
  size_t key_size;
  uint64_t key_ms;
  uint8_t sps[2048], pps[2048];
  size_t sps_size, pps_size;
} H264Cache;
int h264_cache_init(H264Cache*);
void h264_cache_clear(H264Cache*);
void h264_cache_push(H264Cache*, const uint8_t*, size_t);
#endif

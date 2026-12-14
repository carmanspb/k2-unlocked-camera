// SPDX-License-Identifier: MIT
#include "h264_cache.h"

#include <stdlib.h>
#include <string.h>
int h264_cache_init(H264Cache* c) {
  memset(c, 0, sizeof(*c));
  c->data = malloc(K2_FRAME_MAX);
  return c->data ? 0 : -1;
}
void h264_cache_clear(H264Cache* c) {
  c->size = 0;
  c->frames = 0;
  c->key_size = 0;
  c->key_ms = 0;
  c->sps_size = 0;
  c->pps_size = 0;
}
void h264_cache_push(H264Cache* c, const uint8_t* p, size_t n) {
  // Keep parameter sets independent of whether the camera repeats them on IDR.
  for (size_t i = 0; i + 3 < n; i++)
    if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
      size_t at = i + 3, end = n;
      unsigned type = p[at] & 31;
      for (size_t j = at + 1; j + 3 < n; j++)
        if (!p[j] && !p[j + 1] && p[j + 2] == 1) {
          end = j;
          if (end && p[end - 1] == 0) end--;
          break;
        }
      size_t bytes = end - at + 4;
      if ((type == 7 || type == 8) && bytes <= 2048) {
        uint8_t* dst = type == 7 ? c->sps : c->pps;
        memcpy(dst, "\0\0\0\1", 4);
        memcpy(dst + 4, p + at, end - at);
        if (type == 7)
          c->sps_size = bytes;
        else
          c->pps_size = bytes;
      }
    }
  int idr = h264_has(p, n, 5), vcl = idr || h264_has(p, n, 1);
  if (idr) {
    c->size = 0;
    c->frames = 0;
    c->key_size = 0;
    c->key_ms = 0;
    if (!h264_has(p, n, 7) && c->sps_size) {
      memcpy(c->data + c->size, c->sps, c->sps_size);
      c->size += c->sps_size;
    }
    if (!h264_has(p, n, 8) && c->pps_size) {
      memcpy(c->data + c->size, c->pps, c->pps_size);
      c->size += c->pps_size;
    }
  }
  if ((c->frames || idr) && n <= K2_FRAME_MAX - c->size) {
    memcpy(c->data + c->size, p, n);
    c->size += n;
    if (vcl) c->frames++;
    if (idr) {
      c->key_size = c->size;
      c->key_ms = monotonic_ms();
    }
  } else if (c->frames || idr) {
    c->size = 0;
    c->frames = 0;
    c->key_size = 0;
    c->key_ms = 0;
  }
}

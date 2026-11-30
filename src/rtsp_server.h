// SPDX-License-Identifier: GPL-3.0-only
#ifndef K2_RTSP_SERVER_H
#define K2_RTSP_SERVER_H
#include <poll.h>
#include <stddef.h>
#include <stdint.h>

#include "rtp.h"
#define K2_RTSP_CLIENTS 4
#define K2_RTSP_QUEUE (256 * 1024)
typedef struct {
  int fd, playing, setup, channel, waiting;
  int packetizing, drop_pending;
  uint64_t touched;
  char input[8193];
  size_t input_size;
  uint8_t* output;
  size_t output_size, output_offset;
  RtpEncoder encoder;
} RtspClient;
typedef struct {
  int listener;
  unsigned fps;
  RtspClient clients[K2_RTSP_CLIENTS];
} RtspServer;
int rtsp_start(RtspServer*, const char*, unsigned fps);
void rtsp_stop(RtspServer*);
unsigned rtsp_viewers(const RtspServer*);
unsigned rtsp_pollfds(RtspServer*, struct pollfd*, unsigned cap);
void rtsp_step(RtspServer*, unsigned remaining_slots);
void rtsp_publish(RtspServer*, const uint8_t*, size_t, int idr);
#endif

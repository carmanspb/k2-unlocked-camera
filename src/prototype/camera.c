// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 K2 Unlocked contributors
#define _GNU_SOURCE
#if defined(__arm__) && !defined(__aarch64__)
#ifdef _TIME_BITS
#undef _TIME_BITS
#endif
#define _TIME_BITS 32
#endif
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "camera_wait.h"
#include "peer.h"

extern int k2_peer_socket_fd(PeerConnection*);
#if defined(__arm__) && !defined(__aarch64__)
_Static_assert(sizeof(struct v4l2_buffer) == 68, "Expected ARM time32 V4L2 ABI");
#endif
static volatile sig_atomic_t stopped;
static void stop(int sig) {
  (void)sig;
  stopped = 1;
}
static void onstate(PeerConnectionState s, void* data) {
  (void)data;
  fprintf(stderr, "native_state=%s\n", peer_connection_state_to_string(s));
}
static int camera = -1;
static struct {
  void* addr;
  size_t length;
} buffers[2];
static unsigned count;
static int xioctl(int fd, unsigned long req, void* p) {
  int r;
  do {
    r = ioctl(fd, req, p);
  } while (r < 0 && errno == EINTR && !stopped);
  return r;
}
static void close_camera(void) {
  if (camera < 0) return;
  enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  xioctl(camera, VIDIOC_STREAMOFF, &type);
  for (unsigned i = 0; i < count; i++)
    if (buffers[i].addr && buffers[i].addr != MAP_FAILED)
      munmap(buffers[i].addr, buffers[i].length);
  close(camera);
  camera = -1;
}
static int open_camera(const char* path) {
  camera = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (camera < 0) return -1;
  struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
  fmt.fmt.pix.width = 1920;
  fmt.fmt.pix.height = 1080;
  fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
  fmt.fmt.pix.field = V4L2_FIELD_NONE;
  if (xioctl(camera, VIDIOC_S_FMT, &fmt) < 0) return -1;
  if (fmt.fmt.pix.width != 1920 || fmt.fmt.pix.height != 1080 ||
      fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_H264) {
    errno = EINVAL;
    return -1;
  }
  struct v4l2_streamparm parm = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
  parm.parm.capture.timeperframe.numerator = 1;
  parm.parm.capture.timeperframe.denominator = 15;
  if (xioctl(camera, VIDIOC_S_PARM, &parm) < 0) return -1;
  if (parm.parm.capture.timeperframe.denominator != 15 * parm.parm.capture.timeperframe.numerator) {
    errno = EINVAL;
    return -1;
  }
  struct v4l2_requestbuffers rb = {
      .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .count = 2};
  if (xioctl(camera, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 1) return -1;
  count = rb.count > 2 ? 2 : rb.count;
  for (unsigned i = 0; i < count; i++) {
    struct v4l2_buffer b = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = i};
    if (xioctl(camera, VIDIOC_QUERYBUF, &b) < 0) return -1;
    buffers[i].length = b.length;
    buffers[i].addr = mmap(NULL, b.length, PROT_READ, MAP_SHARED, camera, b.m.offset);
    if (buffers[i].addr == MAP_FAILED || xioctl(camera, VIDIOC_QBUF, &b) < 0) return -1;
  }
  enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  return xioctl(camera, VIDIOC_STREAMON, &type);
}
int main(int argc, char** argv) {
  if (argc == 2 && strcmp(argv[1], "--help") == 0) {
    puts(
        "Usage: k2-camera-prototype [V4L2_DEVICE]\n"
        "Single-viewer H264 1920x1080 at 15 FPS; length-prefixed SDP on stdin/stdout.\n"
        "This development harness exits after at most 80 seconds.");
    return 0;
  }
  if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
    fprintf(stderr, "Use --help for usage.\n");
    return 2;
  }

  int output_fd = dup(STDOUT_FILENO);
  if (output_fd < 0) return 1;
  FILE* output = fdopen(output_fd, "w");
  if (!output) {
    close(output_fd);
    return 1;
  }
  if (dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
    fclose(output);
    return 1;
  }
  signal(SIGTERM, stop);
  signal(SIGINT, stop);
  alarm(80);
  atexit(close_camera);
  if (peer_init() != 0) {
    fprintf(stderr, "peer init failed\n");
    return 1;
  }
  PeerConfiguration config = {
      .video_codec = CODEC_H264, .audio_codec = CODEC_NONE, .datachannel = DATA_CHANNEL_NONE};
  PeerConnection* pc = peer_connection_create(&config);
  if (!pc) return 1;
  peer_connection_oniceconnectionstatechange(pc, onstate);
  const char* offer = peer_connection_create_offer(pc);
  if (!offer) return 1;
  fprintf(output, "%zu\n%s", strlen(offer), offer);
  fflush(output);
  char size_line[32];
  if (!fgets(size_line, sizeof(size_line), stdin)) return 1;
  size_t length = strtoul(size_line, NULL, 10);
  if (length < 20 || length > 16000) return 1;
  char* answer = calloc(length + 1, 1);
  if (!answer || fread(answer, 1, length, stdin) != length) return 1;
  // Bound each SDP line before passing it to the prototype library parser.
  const char* start = answer;
  const char* end;
  while ((end = strstr(start, "\r\n"))) {
    if (end - start > 250) {
      fprintf(stderr, "SDP line too long\n");
      return 1;
    }
    start = end + 2;
  }
  peer_connection_set_remote_description(pc, answer, SDP_TYPE_ANSWER);
  free(answer);
  if (open_camera(argc > 1 ? argv[1] : "/dev/video2") < 0) {
    perror("native capture initialization");
    return 1;
  }
  unsigned frames = 0;
  time_t deadline = time(NULL) + 70;
  while (!stopped && time(NULL) < deadline) {
    // Do not poll undrained camera buffers before the transport can consume them.
    int connected = peer_connection_get_state(pc) == PEER_CONNECTION_CONNECTED;
    if (camera_wait(camera, k2_peer_socket_fd(pc), connected, 50) < 0 && errno != EINTR) break;
    peer_connection_loop(pc);
    if (peer_connection_get_state(pc) == PEER_CONNECTION_FAILED) break;
    if (peer_connection_get_state(pc) != PEER_CONNECTION_CONNECTED) continue;
    for (unsigned i = 0; i < count; i++) {
      struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
      if (xioctl(camera, VIDIOC_DQBUF, &b) < 0) {
        if (errno != EAGAIN && errno != EINTR) perror("native dequeue");
        break;
      }
      if (b.index >= count || b.bytesused > buffers[b.index].length) {
        fprintf(stderr, "invalid camera buffer\n");
        stopped = 1;
        break;
      }
      if (b.bytesused) {
        peer_connection_send_video(pc, buffers[b.index].addr, b.bytesused);
        frames++;
      }
      if (xioctl(camera, VIDIOC_QBUF, &b) < 0) {
        perror("native requeue");
        stopped = 1;
        break;
      }
    }
  }
  fprintf(stderr, "native_frames=%u\n", frames);
  close_camera();
  peer_connection_destroy(pc);
  peer_deinit();
  fclose(output);
  return 0;
}

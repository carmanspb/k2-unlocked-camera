// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#if defined(__arm__) && !defined(__aarch64__)
#undef _TIME_BITS
#define _TIME_BITS 32
#endif
#include "source.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#if defined(__arm__) && !defined(__aarch64__)
_Static_assert(sizeof(struct v4l2_buffer) == 68, "ARM time32 capture ABI");
#endif
uint64_t monotonic_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int ctl(int fd, unsigned long op, void* p) {
  int r;
  do {
    r = ioctl(fd, op, p);
  } while (r < 0 && errno == EINTR);
  return r;
}
static int capture_error(const char* stage) {
  int error = errno;
  fprintf(stderr, "Camera capture %s failed: %s (errno=%d)\n", stage, strerror(error), error);
  errno = error;
  return -1;
}
static size_t nal_start(const uint8_t* p, size_t n, size_t at) {
  for (size_t i = at; i + 3 < n; i++)
    if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) return i + 3;
  return n;
}
int h264_has(const uint8_t* p, size_t n, unsigned type) {
  for (size_t i = nal_start(p, n, 0); i < n; i = nal_start(p, n, i))
    if ((p[i] & 31) == type) return 1;
  return 0;
}
void source_close(CameraSource* s) {
  if (s->fd >= 0) {
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ctl(s->fd, VIDIOC_STREAMOFF, &t);
  }
  for (unsigned i = 0; i < s->count; i++)
    if (s->buffers[i].data && s->buffers[i].data != MAP_FAILED)
      munmap(s->buffers[i].data, s->buffers[i].size);
  if (s->fd >= 0) close(s->fd);
  free(s->fixture);
  memset(s, 0, sizeof(*s));
  s->fd = -1;
}
int source_open(CameraSource* s, const char* device, const char* fixture, unsigned w, unsigned h,
                unsigned fps) {
  memset(s, 0, sizeof(*s));
  s->fd = -1;
  s->width = w;
  s->height = h;
  s->fps = fps;
  const char* stage = "fixture load";
  if (fixture && *fixture) {
    FILE* f = fopen(fixture, "rb");
    if (!f) return capture_error(stage);
    if (fseek(f, 0, SEEK_END) || ftell(f) <= 0 || ftell(f) > 64 * 1024 * 1024) {
      fclose(f);
      errno = EINVAL;
      return capture_error(stage);
    }
    s->fixture_size = (size_t)ftell(f);
    rewind(f);
    s->fixture = malloc(s->fixture_size);
    if (!s->fixture || fread(s->fixture, 1, s->fixture_size, f) != s->fixture_size) {
      fclose(f);
      goto fail;
    }
    fclose(f);
    if (!h264_has(s->fixture, s->fixture_size, 9)) {
      errno = EINVAL;
      goto fail;
    }
    s->due_ms = monotonic_ms();
    return 0;
  }
  s->fd = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (s->fd < 0) return capture_error("device open");
  stage = "VIDIOC_S_FMT";
  struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
  fmt.fmt.pix.width = w;
  fmt.fmt.pix.height = h;
  fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
  fmt.fmt.pix.field = V4L2_FIELD_NONE;
  if (ctl(s->fd, VIDIOC_S_FMT, &fmt) < 0) goto fail;
  if (fmt.fmt.pix.width != w || fmt.fmt.pix.height != h ||
      fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_H264) {
    errno = EINVAL;
    goto fail;
  }
  stage = "VIDIOC_S_PARM";
  struct v4l2_streamparm parm = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
  parm.parm.capture.timeperframe.numerator = 1;
  parm.parm.capture.timeperframe.denominator = fps;
  if (ctl(s->fd, VIDIOC_S_PARM, &parm) < 0) goto fail;
  if (!parm.parm.capture.timeperframe.numerator ||
      parm.parm.capture.timeperframe.denominator !=
          fps * parm.parm.capture.timeperframe.numerator) {
    errno = EINVAL;
    goto fail;
  }
  stage = "VIDIOC_REQBUFS";
  struct v4l2_requestbuffers rb = {
      .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .count = 4};
  if (ctl(s->fd, VIDIOC_REQBUFS, &rb) < 0) goto fail;
  if (rb.count < 1) {
    errno = ENOBUFS;
    goto fail;
  }
  s->count = rb.count > 4 ? 4 : rb.count;
  for (unsigned i = 0; i < s->count; i++) {
    struct v4l2_buffer b = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = i};
    stage = "VIDIOC_QUERYBUF";
    if (ctl(s->fd, VIDIOC_QUERYBUF, &b) < 0) goto fail;
    s->buffers[i].size = b.length;
    stage = "buffer mmap";
    s->buffers[i].data = mmap(NULL, b.length, PROT_READ, MAP_SHARED, s->fd, b.m.offset);
    if (s->buffers[i].data == MAP_FAILED) goto fail;
    stage = "initial VIDIOC_QBUF";
    if (ctl(s->fd, VIDIOC_QBUF, &b) < 0) goto fail;
  }
  enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  stage = "VIDIOC_STREAMON";
  if (ctl(s->fd, VIDIOC_STREAMON, &t) < 0) goto fail;
  return 0;
fail: {
  int saved = errno;
  source_close(s);
  errno = saved;
  return capture_error(stage);
}
}
int source_read(CameraSource* s, uint8_t* out, size_t cap, int* bad_buffer) {
  *bad_buffer = 0;
  if (s->fixture) {
    uint64_t now = monotonic_ms();
    if (now < s->due_ms) return 0;
    size_t start = s->offset, end = s->fixture_size;
    for (size_t i = nal_start(s->fixture, s->fixture_size, start); i < s->fixture_size;
         i = nal_start(s->fixture, s->fixture_size, i)) {
      if ((s->fixture[i] & 31) == 9 && i > start + 4) {
        end = i - 3;
        if (end && s->fixture[end - 1] == 0) end--;
        break;
      }
    }
    if (end <= start || end - start > cap) {
      errno = EMSGSIZE;
      return capture_error("fixture frame size");
    }
    memcpy(out, s->fixture + start, end - start);
    s->offset = end == s->fixture_size ? 0 : end;
    s->due_ms = now + 1000 / s->fps;
    return (int)(end - start);
  }
  struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
  if (ctl(s->fd, VIDIOC_DQBUF, &b) < 0) return errno == EAGAIN ? 0 : capture_error("VIDIOC_DQBUF");
  *bad_buffer = (b.flags & V4L2_BUF_FLAG_ERROR) != 0;
  if (b.index >= s->count || b.bytesused > s->buffers[b.index].size || b.bytesused > cap) {
    errno = EMSGSIZE;
    return capture_error("buffer validation");
  }
  if (*bad_buffer && !s->reported_buffer_error) {
    fprintf(stderr, "Camera capture driver flagged a bad buffer: sequence=%u bytes=%u\n",
            b.sequence, b.bytesused);
    s->reported_buffer_error = 1;
  }
  size_t n = b.bytesused;
  memcpy(out, s->buffers[b.index].data, n);
  if (ctl(s->fd, VIDIOC_QBUF, &b) < 0) return capture_error("VIDIOC_QBUF");
  return (int)n;
}

void source_keyframe(CameraSource* s) {
  if (s->fd < 0) return;
  struct v4l2_control control = {.id = V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, .value = 1};
  int result = ctl(s->fd, VIDIOC_S_CTRL, &control);
  (void)result;  // UVC devices may use periodic IDRs instead of this control.
}

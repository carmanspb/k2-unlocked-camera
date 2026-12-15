// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include "snapshot.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "source.h"
extern char** environ;
static int snapshot_jpeg_exec(const char* exe, int native, const uint8_t* h264, size_t size,
                              unsigned frames, int ai, uint8_t** jpeg, size_t* jpeg_size) {
  if (!frames || !size) return -1;
  int input[2], output[2];
  if (pipe2(input, O_CLOEXEC)) return -1;
  if (pipe2(output, O_CLOEXEC)) {
    close(input[0]);
    close(input[1]);
    return -1;
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, input[0], STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addclose(&actions, input[1]);
  posix_spawn_file_actions_addclose(&actions, output[0]);
  char select[128];
  if (ai)
    snprintf(select, sizeof(select), "select=eq(n\\,%u),scale=640:360:flags=fast_bilinear",
             frames - 1);
  else
    snprintf(select, sizeof(select), "select=eq(n\\,%u)", frames - 1);
  char count[32];
  snprintf(count, sizeof(count), "%u", frames);
  char* native_args[] = {(char*)exe, count, ai ? "ai" : NULL, NULL};
  char* args[] = {(char*)exe, "-nostdin", "-hide_banner", "-loglevel", "error",
                  "-threads", "1",        "-probesize",   "2048",      "-analyzeduration",
                  "0",        "-f",       "h264",         "-i",        "pipe:0",
                  "-vf",      select,     "-frames:v",    "1",         "-threads",
                  "1",        "-f",       "image2pipe",   "-vcodec",   "mjpeg",
                  "-q:v",     "3",        "pipe:1",       NULL};
  pid_t pid;
  int spawned = posix_spawnp(&pid, exe, &actions, NULL, native ? native_args : args, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(input[0]);
  close(output[1]);
  if (spawned) {
    close(input[1]);
    close(output[0]);
    return -1;
  }
  fcntl(input[1], F_SETFL, O_NONBLOCK);
  fcntl(output[0], F_SETFL, O_NONBLOCK);
  size_t image_cap = ai ? 1024 * 1024 : K2_FRAME_MAX;
  uint8_t* image = malloc(image_cap);
  size_t sent = 0, received = 0;
  int status = 0, done = 0, ok = 0;
  uint64_t deadline = monotonic_ms() + 10000;
  while (image && monotonic_ms() < deadline) {
    struct pollfd fds[2] = {{.fd = input[1], .events = POLLOUT},
                            {.fd = output[0], .events = POLLIN}};
    if (poll(fds, 2, 50) < 0 && errno != EINTR) break;
    if (input[1] >= 0) {
      ssize_t n = write(input[1], h264 + sent, size - sent);
      if (n > 0)
        sent += (size_t)n;
      else if (n < 0 && errno != EAGAIN && errno != EINTR)
        break;
      if (sent == size) {
        close(input[1]);
        input[1] = -1;
      }
    }
    ssize_t n = read(output[0], image + received, image_cap - received);
    if (n > 0) {
      received += (size_t)n;
      if (received == image_cap) break;
    } else if (n < 0 && errno != EAGAIN && errno != EINTR)
      break;
    if (!done) {
      pid_t result = waitpid(pid, &status, WNOHANG);
      if (result == pid) done = 1;
    }
    if (done && n == 0) {
      ok = WIFEXITED(status) && WEXITSTATUS(status) == 0 && received > 4 && image[0] == 0xff &&
           image[1] == 0xd8;
      break;
    }
  }
  if (input[1] >= 0) close(input[1]);
  close(output[0]);
  if (!done) {
    kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
  }
  if (!ok) {
    free(image);
    return -1;
  }
  *jpeg = image;
  *jpeg_size = received;
  return 0;
}

int snapshot_jpeg(const char* exe, const uint8_t* h264, size_t size, unsigned frames, int ai,
                  uint8_t** jpeg, size_t* jpeg_size) {
  const char* hardware = getenv("K2_CAMERA_SNAPSHOT_HW_HELPER");
  if (hardware && *hardware && access(hardware, X_OK) == 0 &&
      snapshot_jpeg_exec(hardware, 1, h264, size, frames, ai, jpeg, jpeg_size) == 0)
    return 0;
  const char* helper = getenv("K2_CAMERA_SNAPSHOT_HELPER");
  if (helper && *helper && access(helper, X_OK) == 0 &&
      snapshot_jpeg_exec(helper, 1, h264, size, frames, ai, jpeg, jpeg_size) == 0)
    return 0;
  return snapshot_jpeg_exec(exe, 0, h264, size, frames, ai, jpeg, jpeg_size);
}

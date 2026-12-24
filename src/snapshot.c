// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include "snapshot.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "source.h"
extern char** environ;
typedef struct {
  pid_t pid;
  int input;
  int output;
} SnapshotWorker;
static SnapshotWorker ai_worker = {.input = -1, .output = -1};
static pthread_mutex_t ai_worker_mutex = PTHREAD_MUTEX_INITIALIZER;

static void* worker_reap(void* data) {
  pid_t pid = *(pid_t*)data;
  free(data);
  for (;;) {
    struct timespec delay = {.tv_sec = 1};
    nanosleep(&delay, NULL);
    pthread_mutex_lock(&ai_worker_mutex);
    if (ai_worker.pid != pid) {
      pthread_mutex_unlock(&ai_worker_mutex);
      return NULL;
    }
    pid_t result = waitpid(pid, NULL, WNOHANG);
    if (result == pid || (result < 0 && errno == ECHILD)) {
      close(ai_worker.input);
      close(ai_worker.output);
      ai_worker = (SnapshotWorker){.input = -1, .output = -1};
      pthread_mutex_unlock(&ai_worker_mutex);
      return NULL;
    }
    pthread_mutex_unlock(&ai_worker_mutex);
  }
}

static void worker_stop(void) {
  if (ai_worker.input >= 0) close(ai_worker.input);
  if (ai_worker.output >= 0) close(ai_worker.output);
  if (ai_worker.pid > 0) {
    kill(ai_worker.pid, SIGKILL);
    while (waitpid(ai_worker.pid, NULL, 0) < 0 && errno == EINTR) {
    }
  }
  ai_worker = (SnapshotWorker){.input = -1, .output = -1};
}

static int worker_start(const char* exe) {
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
  posix_spawn_file_actions_addclose(&actions, input[1]);
  posix_spawn_file_actions_addclose(&actions, output[0]);
  char* args[] = {(char*)exe, "--server", NULL};
  pid_t pid;
  int spawned = posix_spawnp(&pid, exe, &actions, NULL, args, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(input[0]);
  close(output[1]);
  if (spawned) {
    fprintf(stderr, "Camera snapshot helper spawn failed: %s\n", strerror(spawned));
    close(input[1]);
    close(output[0]);
    return -1;
  }
  fcntl(input[1], F_SETFL, O_NONBLOCK);
  fcntl(output[0], F_SETFL, O_NONBLOCK);
  ai_worker = (SnapshotWorker){.pid = pid, .input = input[1], .output = output[0]};
  pid_t* reaper_pid = malloc(sizeof(*reaper_pid));
  pthread_t reaper;
  if (!reaper_pid) {
    worker_stop();
    return -1;
  }
  *reaper_pid = pid;
  if (pthread_create(&reaper, NULL, worker_reap, reaper_pid)) {
    free(reaper_pid);
    worker_stop();
    return -1;
  }
  pthread_detach(reaper);
  return 0;
}

static int worker_transfer(int fd, uint8_t* bytes, size_t size, int writing, uint64_t deadline) {
  const char* failure = "deadline exceeded";
  while (size && monotonic_ms() < deadline) {
    struct pollfd p = {.fd = fd, .events = writing ? POLLOUT : POLLIN};
    int timeout = (int)(deadline - monotonic_ms());
    if (timeout < 0) break;
    int ready = poll(&p, 1, timeout);
    if (ready < 0) {
      if (errno == EINTR) continue;
      failure = strerror(errno);
      break;
    }
    if (!ready) break;
    if (p.revents & (POLLERR | POLLNVAL)) {
      failure = "pipe error";
      break;
    }
    ssize_t n = writing ? write(fd, bytes, size) : read(fd, bytes, size);
    if (n > 0) {
      bytes += n;
      size -= (size_t)n;
    } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
      failure = n == 0 ? "unexpected EOF" : strerror(errno);
      break;
    }
  }
  if (!size) return 0;
  fprintf(stderr, "Camera snapshot helper %s failed: %s (%zu bytes remaining)\n",
          writing ? "input" : "output", failure, size);
  return -1;
}

static int snapshot_server(const char* exe, const uint8_t* h264, size_t size, unsigned frames,
                           unsigned mode, uint8_t** output, size_t* output_size) {
  if (!size || size > 2 * 1024 * 1024 || !frames || frames > 600) return -1;
  pthread_mutex_lock(&ai_worker_mutex);
  if (ai_worker.pid > 0 && waitpid(ai_worker.pid, NULL, WNOHANG) == ai_worker.pid) {
    close(ai_worker.input);
    close(ai_worker.output);
    ai_worker = (SnapshotWorker){.input = -1, .output = -1};
  }
  int result = -1;
  if (ai_worker.pid > 0 || worker_start(exe) == 0) {
    uint32_t header[3] = {(uint32_t)size, frames, mode};
    uint32_t length = 0;
    uint64_t deadline = monotonic_ms() + 10000;
    if (!worker_transfer(ai_worker.input, (uint8_t*)header, sizeof(header), 1, deadline) &&
        !worker_transfer(ai_worker.input, (uint8_t*)h264, size, 1, deadline) &&
        !worker_transfer(ai_worker.output, (uint8_t*)&length, sizeof(length), 0, deadline) &&
        length > 4 && length <= 1024 * 1024 && (mode != 2 || length == 640 * 360 * 3 / 2)) {
      uint8_t* image = malloc(length);
      if (image && !worker_transfer(ai_worker.output, image, length, 0, deadline) &&
          (mode >= 2 || (image[0] == 0xff && image[1] == 0xd8))) {
        *output = image;
        *output_size = length;
        result = 0;
      } else
        free(image);
    }
  }
  if (result) worker_stop();
  pthread_mutex_unlock(&ai_worker_mutex);
  return result;
}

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
      snapshot_server(hardware, h264, size, frames, ai ? 1 : 0, jpeg, jpeg_size) == 0)
    return 0;
  if (hardware && *hardware && access(hardware, X_OK) == 0 &&
      snapshot_jpeg_exec(hardware, 1, h264, size, frames, ai, jpeg, jpeg_size) == 0)
    return 0;
  const char* helper = getenv("K2_CAMERA_SNAPSHOT_HELPER");
  if (helper && *helper && access(helper, X_OK) == 0 &&
      snapshot_jpeg_exec(helper, 1, h264, size, frames, ai, jpeg, jpeg_size) == 0)
    return 0;
  return snapshot_jpeg_exec(exe, 0, h264, size, frames, ai, jpeg, jpeg_size);
}

int snapshot_nv12(const uint8_t* h264, size_t size, unsigned frames, uint8_t** output,
                  size_t* output_size) {
  const char* hardware = getenv("K2_CAMERA_SNAPSHOT_HW_HELPER");
  if (!hardware || !*hardware || access(hardware, X_OK) != 0) return -1;
  return snapshot_server(hardware, h264, size, frames, 2, output, output_size);
}

int snapshot_pair(const uint8_t* h264, size_t size, unsigned frames, SnapshotAIReady on_ai,
                  void* data, uint8_t** jpeg, size_t* jpeg_size) {
  const char* hardware = getenv("K2_CAMERA_SNAPSHOT_HW_HELPER");
  if (!hardware || !*hardware || access(hardware, X_OK) != 0 || !on_ai || !size ||
      size > 2 * 1024 * 1024 || !frames || frames > 600)
    return -1;
  pthread_mutex_lock(&ai_worker_mutex);
  if (ai_worker.pid > 0 && waitpid(ai_worker.pid, NULL, WNOHANG) == ai_worker.pid) {
    close(ai_worker.input);
    close(ai_worker.output);
    ai_worker = (SnapshotWorker){.input = -1, .output = -1};
  }
  int result = -1;
  uint8_t *ai = NULL, *full = NULL;
  if (ai_worker.pid > 0 || worker_start(hardware) == 0) {
    uint32_t header[3] = {(uint32_t)size, frames, 3};
    uint32_t ai_size = 0, full_size = 0;
    uint64_t deadline = monotonic_ms() + 10000;
    if (!worker_transfer(ai_worker.input, (uint8_t*)header, sizeof(header), 1, deadline) &&
        !worker_transfer(ai_worker.input, (uint8_t*)h264, size, 1, deadline) &&
        !worker_transfer(ai_worker.output, (uint8_t*)&ai_size, sizeof(ai_size), 0, deadline) &&
        ai_size == 640 * 360 * 3 / 2 && (ai = malloc(ai_size)) &&
        !worker_transfer(ai_worker.output, ai, ai_size, 0, deadline)) {
      on_ai(ai, ai_size, data);
      if (!worker_transfer(ai_worker.output, (uint8_t*)&full_size, sizeof(full_size), 0,
                           deadline) &&
          full_size > 4 && full_size <= 1024 * 1024 && (full = malloc(full_size)) &&
          !worker_transfer(ai_worker.output, full, full_size, 0, deadline) && full[0] == 0xff &&
          full[1] == 0xd8) {
        *jpeg = full;
        *jpeg_size = full_size;
        full = NULL;
        result = 0;
      }
    }
  }
  free(ai);
  free(full);
  if (result) worker_stop();
  pthread_mutex_unlock(&ai_worker_mutex);
  return result;
}

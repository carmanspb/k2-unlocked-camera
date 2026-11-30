// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include "rtsp_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "source.h"
static void drop(RtspClient* c) {
  if (c->fd >= 0) close(c->fd);
  free(c->output);
  memset(c, 0, sizeof(*c));
  c->fd = -1;
}
static int queue(RtspClient* c, const void* data, size_t size) {
  if (c->fd < 0 || c->drop_pending) return -1;
  if (c->output_offset) {
    memmove(c->output, c->output + c->output_offset, c->output_size - c->output_offset);
    c->output_size -= c->output_offset;
    c->output_offset = 0;
  }
  if (size > K2_RTSP_QUEUE - c->output_size) {
    if (c->packetizing)
      c->drop_pending = 1;
    else
      drop(c);
    return -1;
  }
  memcpy(c->output + c->output_size, data, size);
  c->output_size += size;
  return 0;
}
static void flush(RtspClient* c) {
  while (c->fd >= 0 && c->output_offset < c->output_size) {
    ssize_t n = send(c->fd, c->output + c->output_offset, c->output_size - c->output_offset,
                     MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n > 0) {
      c->output_offset += (size_t)n;
      c->touched = monotonic_ms();
    } else if (n < 0 && (errno == EAGAIN || errno == EINTR))
      return;
    else {
      drop(c);
      return;
    }
  }
  if (c->fd >= 0 && c->output_offset == c->output_size) {
    c->output_size = c->output_offset = 0;
    if (c->playing < 0) drop(c);
  }
}
static void packet(uint8_t* data, size_t size, void* ctx) {
  RtspClient* c = ctx;
  uint8_t header[] = {'$', (uint8_t)c->channel, (uint8_t)(size >> 8), (uint8_t)size};
  if (!queue(c, header, sizeof(header))) queue(c, data, size);
}
int rtsp_start(RtspServer* s, const char* endpoint, unsigned fps) {
  memset(s, 0, sizeof(*s));
  s->listener = -1;
  s->fps = fps;
  for (int i = 0; i < K2_RTSP_CLIENTS; i++) s->clients[i].fd = -1;
  if (!*endpoint) return 0;
  char ip[64], tail;
  unsigned port;
  if (sscanf(endpoint, "%63[^:]:%u%c", ip, &port, &tail) != 2 || !port || port > 65535) return -1;
  struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
  if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) return -1;
  s->listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (s->listener < 0) return -1;
  int reuse = 1;
  setsockopt(s->listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  if (bind(s->listener, (void*)&addr, sizeof(addr)) || listen(s->listener, 8)) {
    rtsp_stop(s);
    return -1;
  }
  return 0;
}
void rtsp_stop(RtspServer* s) {
  if (s->listener >= 0) close(s->listener);
  s->listener = -1;
  for (int i = 0; i < K2_RTSP_CLIENTS; i++) drop(&s->clients[i]);
}
unsigned rtsp_viewers(const RtspServer* s) {
  unsigned n = 0;
  for (int i = 0; i < K2_RTSP_CLIENTS; i++)
    if (s->clients[i].fd >= 0 && s->clients[i].playing > 0) n++;
  return n;
}
unsigned rtsp_pollfds(RtspServer* s, struct pollfd* fds, unsigned cap) {
  unsigned n = 0;
  if (s->listener >= 0 && n < cap) fds[n++] = (struct pollfd){.fd = s->listener, .events = POLLIN};
  for (int i = 0; i < K2_RTSP_CLIENTS && n < cap; i++)
    if (s->clients[i].fd >= 0)
      fds[n++] = (struct pollfd){.fd = s->clients[i].fd,
                                 .events = POLLIN | (s->clients[i].output_size ? POLLOUT : 0)};
  return n;
}
static const char* header(const char* request, const char* key, char* out, size_t cap) {
  size_t k = strlen(key);
  const char* line = strstr(request, "\r\n");
  while (line && line[2]) {
    line += 2;
    const char* end = strstr(line, "\r\n");
    if (!end) break;
    if ((size_t)(end - line) > k && !strncasecmp(line, key, k) && line[k] == ':') {
      const char* v = line + k + 1;
      while (v < end && *v == ' ') v++;
      size_t n = (size_t)(end - v);
      if (n >= cap) return NULL;
      memcpy(out, v, n);
      out[n] = 0;
      return out;
    }
    line = end;
  }
  return NULL;
}
static void reply(RtspClient* c, unsigned cseq, int status, const char* extra, const char* body) {
  char out[4096];
  size_t length = body ? strlen(body) : 0;
  int n = snprintf(
      out, sizeof(out),
      "RTSP/1.0 %d %s\r\nCSeq: %u\r\nSession: k2-%d;timeout=60\r\n%sContent-Length: %zu\r\n\r\n%s",
      status,
      status == 200   ? "OK"
      : status == 404 ? "Not Found"
      : status == 461 ? "Unsupported Transport"
      : status == 453 ? "Not Enough Bandwidth"
                      : "Bad Request",
      cseq, c->fd, extra ? extra : "", length, body ? body : "");
  if (n > 0 && (size_t)n < sizeof(out))
    queue(c, out, (size_t)n);
  else
    drop(c);
}
static void command(RtspServer* s, RtspClient* c, char* request, unsigned slots) {
  char method[32], url[1024], protocol[16], value[256];
  unsigned cseq = 0;
  if (sscanf(request, "%31s %1023s %15s", method, url, protocol) != 3 ||
      strcmp(protocol, "RTSP/1.0") || !header(request, "CSeq", value, sizeof(value))) {
    drop(c);
    return;
  }
  char* end;
  unsigned long sequence = strtoul(value, &end, 10);
  if (!sequence || *end || sequence > 2147483647UL) {
    drop(c);
    return;
  }
  cseq = (unsigned)sequence;
  const char* path = strstr(url, "://");
  path = path ? strchr(path + 3, '/') : url;
  if (strcmp(method, "OPTIONS") &&
      (!path || (strcmp(path, "/chamber") && strcmp(path, "/chamber/trackID=0")))) {
    reply(c, cseq, 404, NULL, NULL);
    return;
  }
  if (header(request, "Content-Length", value, sizeof(value)) && strcmp(value, "0")) {
    reply(c, cseq, 400, NULL, NULL);
    c->playing = -1;
    return;
  }
  if (!strcmp(method, "OPTIONS"))
    reply(c, cseq, 200, "Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER, TEARDOWN\r\n",
          NULL);
  else if (!strcmp(method, "DESCRIBE")) {
    const char* sdp =
        "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=K2 Camera\r\nt=0 0\r\na=control:*\r\nm=video 0 "
        "RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 "
        "packetization-mode=1\r\na=control:trackID=0\r\n";
    reply(c, cseq, 200, "Content-Type: application/sdp\r\n", sdp);
  } else if (!strcmp(method, "SETUP")) {
    unsigned a, b;
    char transport[256];
    const char* t = header(request, "Transport", transport, sizeof(transport));
    const char* interleaved = t ? strstr(t, "interleaved=") : NULL;
    if (!t || !strstr(t, "RTP/AVP/TCP") || !interleaved ||
        sscanf(interleaved, "interleaved=%u-%u", &a, &b) != 2 || a > 254 || b != a + 1) {
      reply(c, cseq, 461, NULL, NULL);
      return;
    }
    c->channel = (int)a;
    c->setup = 1;
    snprintf(value, sizeof(value), "Transport: RTP/AVP/TCP;unicast;interleaved=%u-%u\r\n", a, b);
    reply(c, cseq, 200, value, NULL);
  } else if (!strcmp(method, "PLAY")) {
    if (!c->setup) {
      reply(c, cseq, 400, NULL, NULL);
      return;
    }
    if (c->playing <= 0 && rtsp_viewers(s) >= slots) {
      reply(c, cseq, 453, NULL, NULL);
      return;
    }
    c->playing = 1;
    c->waiting = 1;
    rtp_encoder_init(&c->encoder, CODEC_H264, packet, c);
    c->encoder.timestamp_increment = 90000 / s->fps;
    reply(c, cseq, 200, NULL, NULL);
  } else if (!strcmp(method, "GET_PARAMETER"))
    reply(c, cseq, 200, NULL, NULL);
  else if (!strcmp(method, "TEARDOWN")) {
    reply(c, cseq, 200, NULL, NULL);
    c->playing = -1;
  } else
    reply(c, cseq, 400, NULL, NULL);
}
void rtsp_step(RtspServer* s, unsigned slots) {
  if (s->listener >= 0) {
    for (int i = 0; i < 8; i++) {
      int fd = accept4(s->listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
      if (fd < 0) break;
      RtspClient* c = NULL;
      for (int j = 0; j < K2_RTSP_CLIENTS; j++)
        if (s->clients[j].fd < 0) {
          c = &s->clients[j];
          break;
        }
      if (!c) {
        close(fd);
        continue;
      }
      memset(c, 0, sizeof(*c));
      c->fd = fd;
      c->touched = monotonic_ms();
      c->output = malloc(K2_RTSP_QUEUE);
      if (!c->output) drop(c);
    }
  }
  for (int i = 0; i < K2_RTSP_CLIENTS; i++) {
    RtspClient* c = &s->clients[i];
    if (c->fd < 0) continue;
    flush(c);
    if (c->fd < 0) continue;
    ssize_t n =
        recv(c->fd, c->input + c->input_size, sizeof(c->input) - 1 - c->input_size, MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
      drop(c);
      continue;
    }
    if (n > 0) {
      c->input_size += (size_t)n;
      c->input[c->input_size] = 0;
      c->touched = monotonic_ms();
    }
    while (c->fd >= 0 && c->input_size) {
      size_t consumed = 0;
      if (c->input[0] == '$') {
        if (c->input_size < 4) break;
        consumed = 4 + ((unsigned char)c->input[2] << 8) + (unsigned char)c->input[3];
        if (consumed > 8192) {
          drop(c);
          break;
        }
        if (consumed > c->input_size) break;
      } else {
        char* end = strstr(c->input, "\r\n\r\n");
        if (!end) break;
        consumed = (size_t)(end - c->input) + 4;
        char saved = c->input[consumed];
        c->input[consumed] = 0;
        command(s, c, c->input, slots);
        c->input[consumed] = saved;
      }
      if (c->fd < 0) break;
      memmove(c->input, c->input + consumed, c->input_size - consumed);
      c->input_size -= consumed;
      c->input[c->input_size] = 0;
    }
    if (c->fd >= 0 &&
        (c->input_size == sizeof(c->input) - 1 || monotonic_ms() - c->touched > 60000))
      drop(c);
    if (c->fd >= 0) flush(c);
  }
}
void rtsp_publish(RtspServer* s, const uint8_t* frame, size_t size, int idr) {
  for (int i = 0; i < K2_RTSP_CLIENTS; i++) {
    RtspClient* c = &s->clients[i];
    if (c->fd < 0 || c->playing <= 0 || (c->waiting && !idr)) continue;
    c->waiting = 0;
    // Packet callbacks can overflow the queue; preserve the encoder until it returns.
    c->packetizing = 1;
    rtp_encoder_encode(&c->encoder, frame, size);
    c->packetizing = 0;
    if (c->drop_pending) drop(c);
  }
}

// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include "signaling.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
extern const char* k2_peer_answer_transport(PeerConnection*, const char*, int, const char*, int,
                                            int, int);
typedef struct {
  char kind[16], protocol[32], formats[256], mid[32];
  unsigned h264[128], mode1[128];
  char fmtp[128][256];
} Media;
static int add(char* out, size_t cap, const char* format, ...) {
  size_t n = strlen(out);
  if (n >= cap) return -1;
  va_list args;
  va_start(args, format);
  int r = vsnprintf(out + n, cap - n, format, args);
  va_end(args);
  return r < 0 || (size_t)r >= cap - n ? -1 : 0;
}
static int token(const char* s, size_t max) {
  if (!*s || strlen(s) >= max) return 0;
  for (; *s; s++)
    if (!isalnum((unsigned char)*s) && *s != '_' && *s != '-' && *s != '+' && *s != '/') return 0;
  return 1;
}
static int decimal(const char* value, unsigned long long maximum) {
  if (!*value) return 0;
  unsigned long long n = 0;
  for (const char* p = value; *p; p++) {
    if (*p < '0' || *p > '9' || n > maximum / 10) return 0;
    n = n * 10 + (unsigned)(*p - '0');
    if (n > maximum) return 0;
  }
  return n != 0;
}
int signaling_candidate(const char* candidate) {
  // End-of-candidates is represented by an empty string.
  if (!*candidate) return 0;
  size_t n = strlen(candidate);
  if (n > 1024 || strncmp(candidate, "candidate:", 10)) return -1;
  for (size_t i = 0; i < n; i++)
    if ((unsigned char)candidate[i] < 32 || (unsigned char)candidate[i] > 126) return -1;
  char copy[1025];
  memcpy(copy, candidate, n + 1);
  char* fields[8];
  char* save = NULL;
  for (unsigned i = 0; i < 8; i++) {
    fields[i] = strtok_r(i ? NULL : copy + 10, " ", &save);
    if (!fields[i]) return -1;
  }
  if (strlen(fields[0]) > 32 || strcmp(fields[1], "1") ||
#ifdef K2_ICE_NICE
      (strcasecmp(fields[2], "udp") && strcasecmp(fields[2], "tcp")) ||
#else
      strcasecmp(fields[2], "udp") ||
#endif
      !decimal(fields[3], UINT32_MAX) || strlen(fields[4]) > 255 || !decimal(fields[5], 65535) ||
      strcmp(fields[6], "typ") ||
      (strcmp(fields[7], "host") && strcmp(fields[7], "srflx") && strcmp(fields[7], "prflx") &&
       strcmp(fields[7], "relay")))
    return -1;
#ifdef K2_ICE_NICE
  if (!strcasecmp(fields[2], "tcp")) {
    int found = 0;
    for (char* key = strtok_r(NULL, " ", &save); key; key = strtok_r(NULL, " ", &save)) {
      char* value = strtok_r(NULL, " ", &save);
      if (!value) return -1;
      if (!strcmp(key, "tcptype")) {
        if (found || (strcmp(value, "active") && strcmp(value, "passive") && strcmp(value, "so")))
          return -1;
        found = 1;
      }
    }
    if (!found) return -1;
  }
#endif
  return 0;
}
int signaling_answer(PeerConnection* pc, const char* offer, size_t n, const char* ip, unsigned port,
                     unsigned fps, char* out, size_t cap) {
  if (!n || n > K2_SDP_MAX || memchr(offer, 0, n)) return -1;
  char* copy = malloc(n + 1);
  if (!copy) return -1;
  memcpy(copy, offer, n);
  copy[n] = 0;
  Media media[4] = {0};
  int count = 0, video = -1, pt = -1, server = 1;
  char ufrag[65] = "", pwd[129] = "", fingerprint[96] = "", setup[16] = "actpass";
  char* save = NULL;
  for (char* line = strtok_r(copy, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
    if (strlen(line) > 1024) goto fail;
    if (!strncmp(line, "m=", 2)) {
      if (count == 4) goto fail;
      unsigned offered_port;
      Media* m = &media[count++];
      if (sscanf(line, "m=%15s %u %31s %255[^\r\n]", m->kind, &offered_port, m->protocol,
                 m->formats) != 4 ||
          offered_port > 65535)
        goto fail;
      if (!strcmp(m->kind, "video") && offered_port && video < 0) video = count - 1;
    } else if (!strncmp(line, "a=mid:", 6)) {
      if (!count || !token(line + 6, sizeof(media[0].mid))) goto fail;
      strcpy(media[count - 1].mid, line + 6);
    } else if (!strncmp(line, "a=ice-ufrag:", 12)) {
      if (!token(line + 12, sizeof(ufrag))) goto fail;
      if (count == 0 || count - 1 == video) strcpy(ufrag, line + 12);
    } else if (!strncmp(line, "a=ice-pwd:", 10)) {
      if (!token(line + 10, sizeof(pwd))) goto fail;
      if (count == 0 || count - 1 == video) strcpy(pwd, line + 10);
    } else if (!strncmp(line, "a=fingerprint:", 14)) {
      if (strncmp(line + 14, "sha-256 ", 8) || strlen(line + 22) != 95) goto fail;
      for (int i = 0; i < 95; i++)
        if ((i % 3 == 2 && line[22 + i] != ':') ||
            (i % 3 != 2 && !isxdigit((unsigned char)line[22 + i])))
          goto fail;
      if (count == 0 || count - 1 == video) {
        for (int i = 0; i < 95; i++) fingerprint[i] = (char)toupper((unsigned char)line[22 + i]);
      }
    } else if (!strncmp(line, "a=setup:", 8)) {
      if (strlen(line + 8) >= sizeof(setup)) goto fail;
      if (count == 0 || count - 1 == video) strcpy(setup, line + 8);
    } else if (count) {
      unsigned p;
      char codec[32];
      Media* m = &media[count - 1];
      if (sscanf(line, "a=rtpmap:%u %31s", &p, codec) == 2 && p < 128 &&
          !strcmp(codec, "H264/90000"))
        m->h264[p] = 1;
      if (!strncmp(line, "a=fmtp:", 7) && sscanf(line + 7, "%u", &p) == 1 && p < 128) {
        char* params = strchr(line, ' ');
        if (params && strlen(params + 1) < 256) {
          strcpy(m->fmtp[p], params + 1);
          m->mode1[p] = strstr(params, "packetization-mode=1") != NULL;
        }
      }
    }
  }
  if (video < 0 || !ufrag[0] || !pwd[0] || !fingerprint[0]) goto fail;
  if (!strcmp(setup, "passive"))
    server = 0;
  else if (strcmp(setup, "actpass") && strcmp(setup, "active"))
    goto fail;
  for (int i = 0; i < count; i++)
    if (!token(media[i].mid, sizeof(media[i].mid))) goto fail;
  char* formats = strdup(media[video].formats);
  if (!formats) goto fail;
  char* fsave = NULL;
  for (char* f = strtok_r(formats, " ", &fsave); f; f = strtok_r(NULL, " ", &fsave)) {
    char* end;
    long p = strtol(f, &end, 10);
    if (!*f || *end || p < 0 || p >= 128) {
      free(formats);
      goto fail;
    }
    if (media[video].h264[p] && media[video].mode1[p]) {
      if (pt < 0) pt = (int)p;
      if (strstr(media[video].fmtp[p], "profile-level-id=42")) {
        pt = (int)p;
        break;
      }
    }
  }
  free(formats);
  if (pt < 0) goto fail;
  char remote[512];
  snprintf(remote, sizeof(remote),
           "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF "
           "%d\r\na=ice-ufrag:%s\r\na=ice-pwd:%s\r\na=fingerprint:sha-256 %s\r\na=setup:%s\r\n",
           pt, ufrag, pwd, fingerprint, setup);
  const char* transport = k2_peer_answer_transport(pc, remote, server, ip, (int)port, pt, (int)fps);
  if (!transport) goto fail;
  char* local = strdup(transport);
  if (!local) goto fail;
  char ice[2048] = "", *lsave = NULL;
  for (char* line = strtok_r(local, "\r\n", &lsave); line; line = strtok_r(NULL, "\r\n", &lsave)) {
    if (!strncmp(line, "a=ice-", 6) || !strncmp(line, "a=fingerprint:", 14) ||
        !strncmp(line, "a=candidate:", 12)) {
      if (add(ice, sizeof(ice), "%s\r\n", line)) {
        free(local);
        goto fail;
      }
    }
  }
  free(local);
  out[0] = 0;
  if (add(out, cap,
          "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=K2 Camera\r\nt=0 0\r\na=group:BUNDLE %s\r\n",
          media[video].mid))
    goto fail;
  for (int i = 0; i < count; i++) {
    Media* m = &media[i];
    if (i == video) {
      if (add(out, cap,
              "m=video 9 UDP/TLS/RTP/SAVPF %d\r\nc=IN IP4 "
              "0.0.0.0\r\na=mid:%s\r\na=sendonly\r\na=rtcp-mux\r\na=setup:%s\r\n%sa=rtpmap:%d "
              "H264/90000\r\na=fmtp:%d %s\r\na=rtcp-fb:%d nack pli\r\na=ssrc:1 "
              "cname:k2-camera\r\na=ssrc:1 msid:camera video\r\na=msid:camera video\r\n",
              pt, m->mid, server ? "passive" : "active", ice, pt, pt, m->fmtp[pt], pt))
        goto fail;
    } else {
      if (strspn(m->kind, "abcdefghijklmnopqrstuvwxyz") != strlen(m->kind) ||
          strspn(m->protocol, "ABCDEFGHIJKLMNOPQRSTUVWXYZ/0123456789") != strlen(m->protocol) ||
          strspn(m->formats, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -") !=
              strlen(m->formats))
        goto fail;
      if (add(out, cap, "m=%s 0 %s %s\r\na=mid:%s\r\na=inactive\r\n", m->kind, m->protocol,
              m->formats, m->mid))
        goto fail;
    }
  }
  free(copy);
  return 0;
fail:
  free(copy);
  return -1;
}

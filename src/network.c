// SPDX-License-Identifier: GPL-3.0-only
#define _DEFAULT_SOURCE
#include "network.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>

int network_addresses(char out[K2_NETWORK_ADDRESSES][16], int include_loopback) {
  struct ifaddrs* interfaces = NULL;
  if (getifaddrs(&interfaces)) return -1;
  unsigned count = 0;
  for (struct ifaddrs* p = interfaces; p && count < K2_NETWORK_ADDRESSES - 1; p = p->ifa_next) {
    if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !(p->ifa_flags & IFF_UP) ||
        !(p->ifa_flags & IFF_RUNNING) || (p->ifa_flags & IFF_LOOPBACK))
      continue;
    struct in_addr address = ((struct sockaddr_in*)p->ifa_addr)->sin_addr;
    uint32_t value = ntohl(address.s_addr);
    if (!value || value >> 24 == 127 || value >= 0xe0000000U) continue;
    char text[16];
    if (!inet_ntop(AF_INET, &address, text, sizeof(text))) continue;
    unsigned i;
    for (i = 0; i < count && strcmp(out[i], text); i++) {
    }
    if (i == count) strcpy(out[count++], text);
  }
  freeifaddrs(interfaces);
  if (include_loopback) strcpy(out[count++], "127.0.0.1");
  return (int)count;
}
int network_candidates(char* sdp, size_t cap, const char addresses[][16], unsigned count,
                       unsigned port) {
  if (!count || count > K2_NETWORK_ADDRESSES || !port || port > 65535) return -1;
  char* first = strstr(sdp, "a=candidate:");
  if (!first) return -1;
  char* end = strstr(first, "\r\n");
  if (!end) return -1;
  char candidates[K2_NETWORK_ADDRESSES * 128];
  size_t length = 0;
  for (unsigned i = 0; i < count; i++) {
    int n = snprintf(candidates + length, sizeof(candidates) - length,
                     "a=candidate:%u 1 UDP %u %s %u typ host\r\n", i + 1, 2130706431U - i,
                     addresses[i], port);
    if (n < 0 || (size_t)n >= sizeof(candidates) - length) return -1;
    length += (size_t)n;
  }
  end += 2;
  size_t prefix = (size_t)(first - sdp), tail = strlen(end);
  if (prefix + length + tail >= cap) return -1;
  memmove(first + length, end, tail + 1);
  memcpy(first, candidates, length);
  return 0;
}

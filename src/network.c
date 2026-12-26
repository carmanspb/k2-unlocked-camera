// SPDX-License-Identifier: GPL-3.0-only
#define _DEFAULT_SOURCE
#include "network.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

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
static int usable_address(const char* text, struct in_addr* address) {
  if (!text || inet_pton(AF_INET, text, address) != 1) return 0;
  uint32_t value = ntohl(address->s_addr);
  return value && value < 0xe0000000U;
}
static int loopback_address(const char* text) {
  struct in_addr address;
  return usable_address(text, &address) && ntohl(address.s_addr) >> 24 == 127;
}
static int host_address(const char* host, char out[16]) {
  if (!host) return 0;
  size_t n = strcspn(host, ":");
  if (!n || n >= 16) return 0;
  if (host[n]) {
    unsigned port = 0;
    for (const char* p = host + n + 1; *p; p++) {
      if (*p < '0' || *p > '9' || port > 6553) return 0;
      port = port * 10 + (unsigned)(*p - '0');
    }
    if (!port || port > 65535) return 0;
  }
  memcpy(out, host, n);
  out[n] = 0;
  struct in_addr address;
  return usable_address(out, &address) && !loopback_address(out);
}
// UDP connect asks the kernel for a route/source address without sending data.
// It neither changes interface state nor restricts the actual media socket.
static int route_source(const char* remote, char out[16]) {
  struct sockaddr_in peer = {.sin_family = AF_INET, .sin_port = htons(9)};
  if (!usable_address(remote, &peer.sin_addr)) return 0;
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return 0;
  struct sockaddr_in local = {0};
  socklen_t size = sizeof(local);
  int found = !connect(fd, (struct sockaddr*)&peer, sizeof(peer)) &&
              !getsockname(fd, (struct sockaddr*)&local, &size) && local.sin_family == AF_INET &&
              inet_ntop(AF_INET, &local.sin_addr, out, 16);
  close(fd);
  return found;
}
int network_local_addresses(char out[K2_NETWORK_ADDRESSES][16], const char* remote,
                            const char* server, const char* host, const char* forwarded) {
  int loopback = loopback_address(remote);
  const char* peer = remote;
  const char* destination = server;
  char proxied[16];
  // The packaged reverse proxy overwrites X-Real-IP. Ignore client-supplied
  // forwarding headers on all non-loopback connections.
  struct in_addr address;
  if (loopback && loopback_address(server) && usable_address(forwarded, &address) &&
      !loopback_address(forwarded)) {
    peer = forwarded;
    loopback = 0;
    destination = host_address(host, proxied) ? proxied : NULL;
  } else if (loopback) {
    destination = NULL;  // Unknown proxy or same-host viewer may need other interfaces.
  }
  int count = network_addresses(out, loopback);
  if (count <= 1 || !destination) return count;
  char preferred[16];
  if (!route_source(peer, preferred) || strcmp(destination, preferred)) return count;
  for (int i = 0; i < count; i++) {
    if (!strcmp(out[i], preferred)) {
      // The viewer already used this IP to reach signaling and the UDP route
      // selects it too. Other interfaces need not be disclosed.
      if (i) strcpy(out[0], out[i]);
      return 1;
    }
  }
  return count;  // Never substitute a route source absent from the active snapshot.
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

// SPDX-License-Identifier: GPL-3.0-only
#define _DEFAULT_SOURCE
#include "network.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x)                                               \
  do {                                                         \
    if (!(x)) {                                                \
      fprintf(stderr, "network check failed: %d\n", __LINE__); \
      return 1;                                                \
    }                                                          \
  } while (0)
static struct ifaddrs interfaces[20];
static struct sockaddr_in addresses[20];
static int failure;
int __wrap_getifaddrs(struct ifaddrs** out) {
  *out = failure ? NULL : interfaces;
  return failure ? -1 : 0;
}
void __wrap_freeifaddrs(struct ifaddrs* out) { (void)out; }
static void set(unsigned i, const char* address, unsigned flags) {
  inet_pton(AF_INET, address, &addresses[i].sin_addr);
  addresses[i].sin_family = AF_INET;
  interfaces[i].ifa_addr = (struct sockaddr*)&addresses[i];
  interfaces[i].ifa_flags = flags;
}
int main(void) {
  const unsigned up = IFF_UP | IFF_RUNNING;
  for (unsigned i = 0; i < 19; i++) interfaces[i].ifa_next = &interfaces[i + 1];
  set(0, "127.0.0.1", up | IFF_LOOPBACK);
  set(1, "192.0.2.10", up);
  set(2, "198.51.100.20", up);
  set(3, "192.0.2.10", up);        // Duplicate alias.
  set(4, "203.0.113.30", IFF_UP);  // Link down.
  set(5, "0.0.0.0", up);
  set(6, "239.0.0.1", up);
  char found[K2_NETWORK_ADDRESSES][16];
  CHECK(network_addresses(found, 0) == 2);
  CHECK(!strcmp(found[0], "192.0.2.10") && !strcmp(found[1], "198.51.100.20"));
  CHECK(network_addresses(found, 1) == 3 && !strcmp(found[2], "127.0.0.1"));
  char sdp[4096] =
      "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=candidate:old 1 UDP 1 192.0.2.1 8555 typ "
      "host\r\na=sendonly\r\nm=audio 0 UDP/TLS/RTP/SAVPF 0\r\n";
  CHECK(!network_candidates(sdp, sizeof(sdp), found, 3, 8555));
  CHECK(!strstr(sdp, "candidate:old") && strstr(sdp, "192.0.2.10 8555"));
  CHECK(strstr(sdp, "127.0.0.1 8555") < strstr(sdp, "m=audio"));
  // Simulate DHCP replacement and removal of the other interface between offers.
  set(1, "192.0.2.99", up);
  interfaces[2].ifa_flags = interfaces[3].ifa_flags = 0;
  CHECK(network_addresses(found, 0) == 1 && !strcmp(found[0], "192.0.2.99"));
  strcpy(sdp,
         "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=candidate:old 1 UDP 1 192.0.2.1 8555 typ host\r\n");
  CHECK(!network_candidates(sdp, sizeof(sdp), found, 1, 8555));
  CHECK(strstr(sdp, "192.0.2.99 8555") && !strstr(sdp, "192.0.2.10"));
  CHECK(network_candidates(sdp, 12, found, 1, 8555) < 0);
  memset(interfaces, 0, sizeof(interfaces));
  CHECK(network_addresses(found, 0) == 0);
  CHECK(network_addresses(found, 1) == 1 && !strcmp(found[0], "127.0.0.1"));
  failure = 1;
  CHECK(network_addresses(found, 1) < 0);
  return 0;
}

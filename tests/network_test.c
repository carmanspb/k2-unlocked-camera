// SPDX-License-Identifier: GPL-3.0-only
#define _DEFAULT_SOURCE
#include "network.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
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
static const char* preferred_source;
static char routed_peer[16];
int __wrap_socket(int domain, int type, int protocol) {
  (void)domain;
  (void)type;
  (void)protocol;
  return 9;
}
int __wrap_connect(int fd, const struct sockaddr* address, socklen_t size) {
  (void)fd;
  (void)size;
  const struct sockaddr_in* peer = (const struct sockaddr_in*)address;
  inet_ntop(AF_INET, &peer->sin_addr, routed_peer, sizeof(routed_peer));
  return preferred_source ? 0 : -1;
}
int __wrap_getsockname(int fd, struct sockaddr* address, socklen_t* size) {
  (void)fd;
  (void)size;
  struct sockaddr_in* local = (struct sockaddr_in*)address;
  local->sin_family = AF_INET;
  return inet_pton(AF_INET, preferred_source, &local->sin_addr) == 1 ? 0 : -1;
}
int __wrap_close(int fd) {
  (void)fd;
  return 0;
}
static void set(unsigned i, const char* address, unsigned flags) {
  inet_pton(AF_INET, address, &addresses[i].sin_addr);
  addresses[i].sin_family = AF_INET;
  interfaces[i].ifa_addr = (struct sockaddr*)&addresses[i];
  interfaces[i].ifa_flags = flags;
}
static int local_selection(void) {
  char found[K2_NETWORK_ADDRESSES][16];
  preferred_source = "192.0.2.10";
  // Direct Ethernet: remote-supplied proxy headers must not redirect selection.
  CHECK(network_local_addresses(found, "192.0.2.100", "192.0.2.10", "198.51.100.20",
                                "198.51.100.100") == 1);
  CHECK(!strcmp(found[0], preferred_source) && !strcmp(routed_peer, "192.0.2.100"));
  // Direct Wi-Fi: second matching interface is preferred over the first.
  preferred_source = "198.51.100.20";
  CHECK(network_local_addresses(found, "198.51.100.100", preferred_source, NULL, NULL) == 1);
  CHECK(!strcmp(found[0], preferred_source));
  // VPN on a routed subnet, proxied via nginx; exclude both the other interface
  // and loopback. Do not limit by RFC1918, interface name, or same-subnet routes.
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "198.51.100.20:81", "10.8.0.2") ==
        1);
  CHECK(!strcmp(found[0], preferred_source) && !strcmp(routed_peer, "10.8.0.2"));
  char sdp[4096] = "a=candidate:old 1 UDP 1 192.0.2.1 8555 typ host\r\n";
  CHECK(!network_candidates(sdp, sizeof(sdp), found, 1, 8555));
  CHECK(strstr(sdp, "198.51.100.20 8555") && !strstr(sdp, "192.0.2.10"));
  CHECK(!strstr(sdp, "127.0.0.1"));
  // Multi-interface, asymmetric or unknown/hostname routes keep all usable
  // non-loopback addresses rather than guessing which media route will work.
  CHECK(network_local_addresses(found, "192.0.2.100", "192.0.2.10", NULL, NULL) == 2);
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "printer.local", "10.8.0.2") == 2);
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "198.51.100.20:65536",
                                "10.8.0.2") == 2);
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "198.51.100.20:bad", "10.8.0.2") ==
        2);
  preferred_source = "10.8.0.1";  // Inactive/unlisted address never substituted.
  CHECK(network_local_addresses(found, "10.8.0.2", preferred_source, NULL, NULL) == 2);
  preferred_source = NULL;
  CHECK(network_local_addresses(found, "192.0.2.100", "192.0.2.10", NULL, NULL) == 2);
  // Unknown proxy, malformed forwarded header, or localhost keeps old fallback.
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "localhost", NULL) == 3);
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "198.51.100.20",
                                "10.8.0.2, 192.0.2.100") == 3);
  CHECK(network_local_addresses(found, "127.0.0.1", "127.0.0.1", "localhost", "127.0.0.1") == 3);
  CHECK(!strcmp(found[2], "127.0.0.1"));
  return 0;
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
  CHECK(!local_selection());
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

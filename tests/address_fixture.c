// SPDX-License-Identifier: GPL-3.0-only
#define _DEFAULT_SOURCE
// Synthetic interface list for the isolated DHCP regression process only.
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int getifaddrs(struct ifaddrs** out) {
  *out = NULL;
  const char* path = getenv("K2_TEST_ADDRESS_FILE");
  FILE* file = path ? fopen(path, "r") : NULL;
  if (!file) return -1;
  char address[16];
  int read = fscanf(file, "%15s", address);
  fclose(file);
  struct ifaddrs* entry = calloc(1, sizeof(*entry));
  struct sockaddr_in* socket_address = calloc(1, sizeof(*socket_address));
  if (!entry || !socket_address || read != 1 ||
      inet_pton(AF_INET, address, &socket_address->sin_addr) != 1) {
    free(entry);
    free(socket_address);
    return -1;
  }
  socket_address->sin_family = AF_INET;
  entry->ifa_name = strdup("eth0");
  if (!entry->ifa_name) {
    free(entry);
    free(socket_address);
    return -1;
  }
  entry->ifa_addr = (struct sockaddr*)socket_address;
  entry->ifa_flags = IFF_UP | IFF_RUNNING;
  *out = entry;
  return 0;
}
void freeifaddrs(struct ifaddrs* entry) {
  if (entry) {
    free(entry->ifa_addr);
    free(entry->ifa_name);
    free(entry);
  }
}

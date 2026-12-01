// SPDX-License-Identifier: GPL-3.0-only
#ifndef K2_NETWORK_H
#define K2_NETWORK_H
#include <stddef.h>
#define K2_NETWORK_ADDRESSES 16
// Fresh snapshot: active IPv4 interfaces, with loopback last when requested.
int network_addresses(char out[K2_NETWORK_ADDRESSES][16], int include_loopback);
int network_candidates(char* sdp, size_t cap, const char addresses[][16], unsigned count,
                       unsigned port);
#endif

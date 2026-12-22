// SPDX-License-Identifier: GPL-3.0-only
#ifndef K2_SIGNALING_H
#define K2_SIGNALING_H
#include <stddef.h>
#include <stdint.h>

#include "peer.h"
#define K2_SDP_MAX 32768
// Validates the offer and creates a bounded H264-only answer. Caller serializes SDK access.
int signaling_answer(PeerConnection*, const char*, size_t, const char*, unsigned, unsigned, char*,
                     size_t);
// Checks trickled candidate syntax; authenticated inbound ICE selects the media endpoint.
int signaling_candidate(const char*);
void k2_peer_external_transport(PeerConnection*, void*, int, int (*)(void*, const uint8_t*, int),
                                int (*)(void*, uint8_t*, int), int (*)(void*));
int k2_peer_ice_ready(PeerConnection*);
void k2_peer_on_rtcp(PeerConnection*, void (*)(void*));
extern int k2_peer_socket_fd(PeerConnection*);
#endif

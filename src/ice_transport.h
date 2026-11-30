// SPDX-License-Identifier: MIT
#ifndef K2_ICE_TRANSPORT_H
#define K2_ICE_TRANSPORT_H
#include <stdint.h>

#include "cJSON.h"
typedef struct {
  char host[256], username[513], password[513];
  unsigned port, transport;  // 0: UDP, 1: TCP, 2: TLS to the TURN server.
} K2TurnServer;
typedef struct {
  int relay_only;
  char stun_host[256];
  unsigned stun_port, turn_count;
  K2TurnServer turn[4];
} K2IceConfig;
typedef struct K2Ice K2Ice;
int k2_ice_config(K2IceConfig*, const cJSON*);
K2Ice* k2_ice_create(void);
int k2_ice_start(K2Ice*, const K2IceConfig*, const char*, unsigned, const char*, const char*);
void k2_ice_destroy(K2Ice*);
int k2_ice_fd(K2Ice*);
void k2_ice_tick(K2Ice*);
int k2_ice_send(void*, const uint8_t*, int);
int k2_ice_recv(void*, uint8_t*, int);
int k2_ice_ready(void*);
int k2_ice_candidate(K2Ice*, const char*);
int k2_ice_local_candidate(K2Ice*, char*, unsigned);
const char* k2_ice_error(K2Ice*);
cJSON* k2_ice_status(K2Ice*);
int k2_ice_answer(K2Ice*, char*, unsigned);
#endif

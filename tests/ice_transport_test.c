// SPDX-License-Identifier: GPL-3.0-only
#define _POSIX_C_SOURCE 200809L
#include "ice_transport.h"

#include <juice/juice.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static K2Ice* camera;
static _Atomic unsigned replies, refreshes;
static void fixture_log(juice_log_level_t level, const char* text) {
  (void)level;
  // Count an observed response without printing credential-bearing library logs.
  if (strstr(text, "TURN refresh successful")) atomic_fetch_add(&refreshes, 1);
}
static void viewer_candidate(juice_agent_t* agent, const char* line, void* data) {
  (void)agent;
  (void)data;
  if (!strncmp(line, "a=", 2)) line += 2;
  if (camera) k2_ice_candidate(camera, line);
}
static void viewer_recv(juice_agent_t* agent, const char* bytes, size_t size, void* data) {
  (void)agent;
  (void)data;
  if (size == 7 && !memcmp(bytes, "fixture", 7)) atomic_fetch_add(&replies, 1);
}
static double seconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec + now.tv_nsec / 1e9;
}
int main(int argc, char** argv) {
  unsigned duration = argc == 2 ? (unsigned)strtoul(argv[1], NULL, 10) : 3;
  if (duration < 1 || duration > 600) return 1;
  camera = k2_ice_create();
  if (!camera) return 1;
  juice_set_log_handler(fixture_log);
  juice_set_log_level(JUICE_LOG_LEVEL_DEBUG);
  juice_server_credentials_t cred = {
      .username = "fixture-user", .password = "fixture-password", .allocations_quota = 2};
  juice_server_config_t sc = {.credentials = &cred,
                              .credentials_count = 1,
                              .bind_address = "127.0.0.1",
                              .external_address = "127.0.0.1",
                              .realm = "fixture",
                              .max_allocations = 4,
                              .max_peers = 4};
  juice_server_t* server = juice_server_create(&sc);
  if (!server) return 1;
  juice_config_t vc = {
      .bind_address = "127.0.0.1", .cb_candidate = viewer_candidate, .cb_recv = viewer_recv};
  juice_agent_t* viewer = juice_create(&vc);
  if (!viewer) return 1;
  char offer[JUICE_MAX_SDP_STRING_LEN];
  juice_get_local_description(viewer, offer, sizeof(offer));
  const char* answer = "a=ice-ufrag:cam1\r\na=ice-pwd:fixtureCameraPassword123456\r\n";
  K2IceConfig config = {.relay_only = 1, .turn_count = 1};
  strcpy(config.turn[0].host, "127.0.0.1");
  strcpy(config.turn[0].username, "fixture-user");
  strcpy(config.turn[0].password, "fixture-password");
  config.turn[0].port = juice_server_get_port(server);
  if (k2_ice_start(camera, &config, "127.0.0.1", 0, answer, offer) ||
      juice_set_remote_description(viewer, answer) || juice_gather_candidates(viewer))
    return 1;
  double deadline = seconds() + 15, start = 0, last = 0;
  int result = 1;
  while (seconds() < deadline) {
    k2_ice_tick(camera);
    char candidate[256];
    while (k2_ice_local_candidate(camera, candidate, sizeof(candidate))) {
      if (*candidate) {
        char line[258];
        snprintf(line, sizeof(line), "a=%s", candidate);
        juice_add_remote_candidate(viewer, line);
      } else
        juice_set_remote_gathering_done(viewer);
    }
    if (k2_ice_ready(camera) > 0) {
      if (!start) {
        start = seconds();
        deadline = start + duration + 2;
      }
      if (seconds() - last >= .5) {
        juice_send(viewer, "fixture", 7);
        last = seconds();
      }
      uint8_t bytes[2048];
      int n;
      while ((n = k2_ice_recv(camera, bytes, sizeof(bytes))) > 0)
        if (n == 7 && !memcmp(bytes, "fixture", 7)) k2_ice_send(camera, bytes, n);
      if (seconds() - start >= duration) {
        cJSON* status = k2_ice_status(camera);
        const cJSON* type = cJSON_GetObjectItemCaseSensitive(status, "local_candidate_type");
        result =
            !(cJSON_IsString(type) && !strcmp(type->valuestring, "relay") &&
              atomic_load(&replies) >= duration && (duration < 545 || atomic_load(&refreshes) > 0));
        cJSON_Delete(status);
        break;
      }
    }
    if (k2_ice_ready(camera) < 0) break;
    struct timespec delay = {.tv_nsec = 10000000};
    nanosleep(&delay, NULL);
  }
  printf("relay_transport=%s duration=%u replies=%u refresh_successes=%u\n",
         result ? "failed" : "passed", duration, atomic_load(&replies), atomic_load(&refreshes));
  juice_destroy(viewer);
  k2_ice_destroy(camera);
  camera = NULL;
  juice_server_destroy(server);
  return result;
}

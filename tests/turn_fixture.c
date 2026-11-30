// SPDX-License-Identifier: GPL-3.0-only
// Private loopback-only TURN server for generated-video integration tests.
#include <juice/juice.h>
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  juice_set_log_level(getenv("K2_TURN_FIXTURE_VERBOSE") ? JUICE_LOG_LEVEL_DEBUG
                                                        : JUICE_LOG_LEVEL_NONE);
  juice_server_credentials_t credential = {
      .username = "fixture-user", .password = "fixture-password", .allocations_quota = 8};
  juice_server_config_t config = {.credentials = &credential,
                                  .credentials_count = 1,
                                  .bind_address = "127.0.0.1",
                                  .external_address = "127.0.0.1",
                                  .max_allocations = 16,
                                  .max_peers = 16,
                                  .realm = "fixture"};
  juice_server_t* server = juice_server_create(&config);
  if (!server) return 1;
  printf("%u\n", juice_server_get_port(server));
  fflush(stdout);
  (void)getchar();
  juice_server_destroy(server);
  return 0;
}

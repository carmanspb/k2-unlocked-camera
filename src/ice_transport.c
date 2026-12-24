// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include "ice_transport.h"

#include <errno.h>
#include <juice/juice.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>
#define PACKETS 32
#define DATAGRAM 2048
#define CANDIDATES 32
struct K2Ice {
  juice_agent_t* agent;
  int fd;
  pthread_mutex_t mutex;
  _Atomic int state, done;
  _Atomic unsigned dropped, send_errors, remote_candidates, relay_candidates;
  unsigned read, count, candidate_read, candidate_count, host_port;
  int end_sent, relay_only, remote_done;
  struct {
    unsigned size;
    uint8_t bytes[DATAGRAM];
  } packets[PACKETS];
  char candidates[CANDIDATES][JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
};
static pthread_once_t logging_once = PTHREAD_ONCE_INIT;
static void private_logging(void) { juice_set_log_level(JUICE_LOG_LEVEL_NONE); }
static void notify(K2Ice* ice) {
  uint64_t one = 1;
  ssize_t ignored = write(ice->fd, &one, sizeof(one));
  (void)ignored;
}
static int copy_string(char* out, size_t cap, const cJSON* value, int required) {
  if (!value && !required) {
    out[0] = 0;
    return 0;
  }
  if (!cJSON_IsString(value) || (!value->valuestring[0] && required) ||
      strlen(value->valuestring) >= cap)
    return -1;
  strcpy(out, value->valuestring);
  return 0;
}
static int server_url(K2IceConfig* config, const char* url, const char* user,
                      const char* password) {
  int turn = !strncmp(url, "turn:", 5);
  if (!turn && strncmp(url, "stun:", 5)) return -2;
  if (strlen(url) > 320) return -1;
  char copy[321];
  strcpy(copy, url + 5);
  char* query = strchr(copy, '?');
  if (query) {
    *query++ = 0;
    if (strcmp(query, "transport=udp")) return -2;
  }
  unsigned port = 3478;
  char* colon = strchr(copy, ':');
  if (colon) {
    *colon++ = 0;
    if (!*colon) return -1;
    port = 0;
    for (char* p = colon; *p; p++) {
      if (*p < '0' || *p > '9' || port > 6553) return -1;
      port = port * 10 + (unsigned)(*p - '0');
    }
    if (!port || port > 65535) return -1;
  }
  if (!*copy || strlen(copy) >= 256 ||
      strspn(copy, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") !=
          strlen(copy))
    return -1;
  if (!turn) {
    if (!config->stun_host[0]) {
      strcpy(config->stun_host, copy);
      config->stun_port = port;
    }
  } else {
    if (!*user || !*password || config->turn_count == 4) return -1;
    K2TurnServer* server = &config->turn[config->turn_count++];
    strcpy(server->host, copy);
    strcpy(server->username, user);
    strcpy(server->password, password);
    server->port = port;
  }
  return 0;
}
int k2_ice_config(K2IceConfig* config, const cJSON* value) {
  memset(config, 0, sizeof(*config));
  if (!cJSON_IsObject(value)) return -1;
  const cJSON* field;
  cJSON_ArrayForEach(field, value) {
    if (strcmp(field->string, "iceServers") && strcmp(field->string, "iceTransportPolicy"))
      return -1;
    for (const cJSON* prev = value->child; prev != field; prev = prev->next)
      if (!strcmp(prev->string, field->string)) return -1;
  }
  const cJSON* policy = cJSON_GetObjectItemCaseSensitive(value, "iceTransportPolicy");
  if (policy) {
    if (!cJSON_IsString(policy) ||
        (strcmp(policy->valuestring, "all") && strcmp(policy->valuestring, "relay")))
      return -1;
    config->relay_only = !strcmp(policy->valuestring, "relay");
  }
  const cJSON* servers = cJSON_GetObjectItemCaseSensitive(value, "iceServers");
  if (!cJSON_IsArray(servers) || cJSON_GetArraySize(servers) > 8) return -1;
  unsigned accepted = 0;
  const cJSON* server;
  cJSON_ArrayForEach(server, servers) {
    if (!cJSON_IsObject(server)) return -1;
    const cJSON* field;
    cJSON_ArrayForEach(field, server) {
      if (strcmp(field->string, "urls") && strcmp(field->string, "username") &&
          strcmp(field->string, "credential") && strcmp(field->string, "credentialType"))
        return -1;
      for (const cJSON* prev = server->child; prev != field; prev = prev->next)
        if (!strcmp(prev->string, field->string)) return -1;
    }
    char user[513], password[513];
    if (copy_string(user, sizeof(user), cJSON_GetObjectItemCaseSensitive(server, "username"), 0) ||
        copy_string(password, sizeof(password),
                    cJSON_GetObjectItemCaseSensitive(server, "credential"), 0))
      return -1;
    const cJSON* credential_type = cJSON_GetObjectItemCaseSensitive(server, "credentialType");
    if (credential_type &&
        (!cJSON_IsString(credential_type) || strcmp(credential_type->valuestring, "password")))
      return -1;
    const cJSON* urls = cJSON_GetObjectItemCaseSensitive(server, "urls");
    int count = cJSON_IsString(urls) ? 1 : cJSON_IsArray(urls) ? cJSON_GetArraySize(urls) : 0;
    if (count < 1 || count > 8) return -1;
    for (int i = 0; i < count; i++) {
      const cJSON* url = cJSON_IsString(urls) ? urls : cJSON_GetArrayItem(urls, i);
      if (!cJSON_IsString(url)) return -1;
      int result = server_url(config, url->valuestring, user, password);
      if (result == -1) return -1;
      if (!result) accepted++;
    }
    explicit_bzero(password, sizeof(password));
  }
  return (cJSON_GetArraySize(servers) && !accepted) || (config->relay_only && !config->turn_count)
             ? -1
             : 0;
}
static void changed(juice_agent_t* agent, juice_state_t state, void* data) {
  (void)agent;
  K2Ice* ice = data;
  atomic_store(&ice->state, state);
  notify(ice);
}
static void candidate(juice_agent_t* agent, const char* value, void* data) {
  (void)agent;
  K2Ice* ice = data;
  if (ice->relay_only && !strstr(value, " typ relay")) return;
  if (!strncmp(value, "a=", 2)) value += 2;
  if (strstr(value, " typ relay")) atomic_fetch_add(&ice->relay_candidates, 1);
  pthread_mutex_lock(&ice->mutex);
  if (!ice->host_port && strstr(value, " typ host")) {
    unsigned port;
    if (sscanf(value, "%*s %*u %*s %*u %*s %u", &port) == 1 && port && port <= UINT16_MAX)
      ice->host_port = port;
  }
  if (ice->candidate_count < CANDIDATES && strlen(value) < sizeof(ice->candidates[0])) {
    unsigned slot = (ice->candidate_read + ice->candidate_count++) % CANDIDATES;
    strcpy(ice->candidates[slot], value);
  } else
    atomic_fetch_add(&ice->dropped, 1);
  pthread_mutex_unlock(&ice->mutex);
  notify(ice);
}
static void gathered(juice_agent_t* agent, void* data) {
  (void)agent;
  K2Ice* ice = data;
  atomic_store(&ice->done, 1);
  notify(ice);
}
static void received(juice_agent_t* agent, const char* bytes, size_t size, void* data) {
  (void)agent;
  K2Ice* ice = data;
  pthread_mutex_lock(&ice->mutex);
  if (size <= DATAGRAM && ice->count < PACKETS) {
    unsigned slot = (ice->read + ice->count++) % PACKETS;
    ice->packets[slot].size = (unsigned)size;
    memcpy(ice->packets[slot].bytes, bytes, size);
  } else
    atomic_fetch_add(&ice->dropped, 1);
  pthread_mutex_unlock(&ice->mutex);
  notify(ice);
}
K2Ice* k2_ice_create(void) {
  pthread_once(&logging_once, private_logging);
  K2Ice* ice = calloc(1, sizeof(*ice));
  if (!ice) return NULL;
  ice->fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (ice->fd < 0) {
    free(ice);
    return NULL;
  }
  pthread_mutex_init(&ice->mutex, NULL);
  return ice;
}
static int attribute(const char* sdp, const char* key, char* out, size_t cap) {
  const char* p = strstr(sdp, key);
  if (!p) return -1;
  p += strlen(key);
  size_t n = strcspn(p, "\r\n");
  if (!n || n >= cap) return -1;
  memcpy(out, p, n);
  out[n] = 0;
  return 0;
}
int k2_ice_start(K2Ice* ice, const K2IceConfig* servers, const char* bind, unsigned port,
                 const char* local, const char* remote) {
  juice_turn_server_t turns[4] = {0};
  for (unsigned i = 0; i < servers->turn_count; i++)
    turns[i] = (juice_turn_server_t){.host = servers->turn[i].host,
                                     .username = servers->turn[i].username,
                                     .password = servers->turn[i].password,
                                     .port = servers->turn[i].port};
  ice->relay_only = servers->relay_only;
  juice_config_t config = {.relay_only = servers->relay_only,
                           .concurrency_mode = JUICE_CONCURRENCY_MODE_POLL,
                           .bind_address = bind,
                           .local_port_range_begin = port,
                           .local_port_range_end = port,
                           .stun_server_host = servers->stun_host[0] ? servers->stun_host : NULL,
                           .stun_server_port = servers->stun_port,
                           .turn_servers = turns,
                           .turn_servers_count = (int)servers->turn_count,
                           .cb_state_changed = changed,
                           .cb_candidate = candidate,
                           .cb_gathering_done = gathered,
                           .cb_recv = received,
                           .user_ptr = ice};
  // Upstream diagnostics can contain SDP, credentials and endpoint addresses.
  ice->agent = juice_create(&config);
  if (!ice->agent) return -1;
  char ufrag[65], pwd[129];
  if (attribute(local, "a=ice-ufrag:", ufrag, sizeof(ufrag)) ||
      attribute(local, "a=ice-pwd:", pwd, sizeof(pwd)))
    return -1;
  int result = juice_set_local_ice_attributes(ice->agent, ufrag, pwd);
  explicit_bzero(pwd, sizeof(pwd));
  if (result || juice_set_remote_description(ice->agent, remote) ||
      juice_gather_candidates(ice->agent))
    return -1;
  ice->remote_done = strstr(remote, "a=end-of-candidates") != NULL;
  return 0;
}
void k2_ice_destroy(K2Ice* ice) {
  if (!ice) return;
  if (ice->agent) juice_destroy(ice->agent);
  close(ice->fd);
  pthread_mutex_destroy(&ice->mutex);
  explicit_bzero(ice, sizeof(*ice));
  free(ice);
}
int k2_ice_fd(K2Ice* ice) { return ice->fd; }
void k2_ice_tick(K2Ice* ice) {
  uint64_t n;
  while (read(ice->fd, &n, sizeof(n)) > 0) {
  }
}
int k2_ice_send(void* data, const uint8_t* bytes, int size) {
  K2Ice* ice = data;
  int result = juice_send(ice->agent, (const char*)bytes, (size_t)size);
  if (result) atomic_fetch_add(&ice->send_errors, 1);
  return result ? -1 : size;
}
int k2_ice_recv(void* data, uint8_t* bytes, int cap) {
  K2Ice* ice = data;
  int size = -1;
  pthread_mutex_lock(&ice->mutex);
  if (ice->count) {
    unsigned slot = ice->read;
    ice->read = (slot + 1) % PACKETS;
    ice->count--;
    if (ice->packets[slot].size <= (unsigned)cap) {
      size = (int)ice->packets[slot].size;
      memcpy(bytes, ice->packets[slot].bytes, (size_t)size);
    }
    if (ice->count) notify(ice);
  }
  pthread_mutex_unlock(&ice->mutex);
  return size;
}
int k2_ice_ready(void* data) {
  K2Ice* ice = data;
  int state = atomic_load(&ice->state);
  if (ice->relay_only && atomic_load(&ice->done) && !atomic_load(&ice->relay_candidates)) return -1;
  return state == JUICE_STATE_CONNECTED || state == JUICE_STATE_COMPLETED ? 1
         : state == JUICE_STATE_FAILED                                    ? -1
                                                                          : 0;
}
int k2_ice_candidate(K2Ice* ice, const char* value) {
  if (ice->remote_done) return 0;
  if (!*value) {
    ice->remote_done = 1;
    // Unresolved mDNS offers can still nominate a peer-reflexive LAN path.
    return atomic_load(&ice->remote_candidates) || k2_ice_ready(ice) > 0
               ? juice_set_remote_gathering_done(ice->agent)
               : 0;
  }
  char line[1027];
  if (snprintf(line, sizeof(line), "a=%s", value) >= (int)sizeof(line)) return -1;
  int result = juice_add_remote_candidate(ice->agent, line);
  if (result == 0) atomic_fetch_add(&ice->remote_candidates, 1);
  return result == JUICE_ERR_IGNORED ? 0 : result < 0 ? -1 : 0;
}
unsigned k2_ice_host_port(K2Ice* ice) {
  pthread_mutex_lock(&ice->mutex);
  unsigned port = ice->host_port;
  pthread_mutex_unlock(&ice->mutex);
  return port;
}
int k2_ice_local_candidate(K2Ice* ice, char* out, unsigned cap) {
  int present = 0;
  pthread_mutex_lock(&ice->mutex);
  if (ice->candidate_count && cap >= sizeof(ice->candidates[0])) {
    strcpy(out, ice->candidates[ice->candidate_read]);
    ice->candidate_read = (ice->candidate_read + 1) % CANDIDATES;
    ice->candidate_count--;
    present = 1;
  } else if (!ice->candidate_count && atomic_load(&ice->done) && !ice->end_sent) {
    out[0] = 0;
    ice->end_sent = 1;
    present = 1;
  }
  pthread_mutex_unlock(&ice->mutex);
  return present;
}
static const char* kind(const char* candidate) {
  if (strstr(candidate, " typ relay")) return "relay";
  if (strstr(candidate, " typ srflx")) return "srflx";
  if (strstr(candidate, " typ prflx")) return "prflx";
  if (strstr(candidate, " typ host")) return "host";
  return "none";
}
const char* k2_ice_error(K2Ice* ice) {
  if (ice->relay_only && atomic_load(&ice->done) && !atomic_load(&ice->relay_candidates))
    return "relay_unavailable";
  return atomic_load(&ice->state) == JUICE_STATE_FAILED ? "ice_failed" : "none";
}
cJSON* k2_ice_status(K2Ice* ice) {
  cJSON* status = cJSON_CreateObject();
  char local[256] = "", remote[256] = "";
  if (k2_ice_ready(ice) > 0)
    juice_get_selected_candidates(ice->agent, local, sizeof(local), remote, sizeof(remote));
  cJSON_AddStringToObject(status, "state", juice_state_to_string(atomic_load(&ice->state)));
  cJSON_AddStringToObject(status, "local_candidate_type", kind(local));
  cJSON_AddStringToObject(status, "remote_candidate_type", kind(remote));
  cJSON_AddBoolToObject(status, "gathering_done", atomic_load(&ice->done));
  cJSON_AddNumberToObject(status, "queue_drops", atomic_load(&ice->dropped));
  cJSON_AddNumberToObject(status, "send_errors", atomic_load(&ice->send_errors));
  cJSON_AddNumberToObject(status, "remote_candidates", atomic_load(&ice->remote_candidates));
  cJSON_AddNumberToObject(status, "relay_candidates", atomic_load(&ice->relay_candidates));
  cJSON_AddStringToObject(status, "error", k2_ice_error(ice));
  return status;
}

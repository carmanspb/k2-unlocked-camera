// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include <netdb.h>
#include <nice/agent.h>
#include <nice/debug.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "ice_transport.h"
#define PACKETS 32
#define DATAGRAM 2048
#define CANDIDATES 32
struct K2Ice {
  NiceAgent* agent;
  guint stream;
  GMainContext* context;
  GMainLoop* loop;
  pthread_t thread;
  int fd, threaded;
  pthread_mutex_t mutex;
  _Atomic int state, done, local_type, remote_type, transport;
  _Atomic unsigned dropped, send_errors, remote_candidates, relay_candidates;
  unsigned read, count, candidate_read, candidate_count;
  int end_sent, relay_only, remote_done;
  struct {
    unsigned size;
    uint8_t bytes[DATAGRAM];
  } packets[PACKETS];
  char candidates[CANDIDATES][256];
};
static void notify(K2Ice* ice) {
  uint64_t one = 1;
  ssize_t ignored = write(ice->fd, &one, sizeof(one));
  (void)ignored;
}
static void changed(NiceAgent* agent, guint stream, guint component, guint state, void* data) {
  (void)agent;
  (void)stream;
  (void)component;
  K2Ice* ice = data;
  atomic_store(&ice->state, state);
  notify(ice);
}
static void candidate(NiceAgent* agent, NiceCandidate* candidate, void* data) {
  K2Ice* ice = data;
  if (ice->relay_only && candidate->type != NICE_CANDIDATE_TYPE_RELAYED) return;
  char* value = nice_agent_generate_local_candidate_sdp(agent, candidate);
  if (!value) return;
  const char* text = !strncmp(value, "a=", 2) ? value + 2 : value;
  if (candidate->type == NICE_CANDIDATE_TYPE_RELAYED) atomic_fetch_add(&ice->relay_candidates, 1);
  pthread_mutex_lock(&ice->mutex);
  if (ice->candidate_count < CANDIDATES && strlen(text) < sizeof(ice->candidates[0])) {
    unsigned slot = (ice->candidate_read + ice->candidate_count++) % CANDIDATES;
    strcpy(ice->candidates[slot], text);
  } else
    atomic_fetch_add(&ice->dropped, 1);
  pthread_mutex_unlock(&ice->mutex);
  g_free(value);
  notify(ice);
}
static void selected(NiceAgent* agent, guint stream, guint component, NiceCandidate* local,
                     NiceCandidate* remote, void* data) {
  (void)agent;
  (void)stream;
  (void)component;
  K2Ice* ice = data;
  atomic_store(&ice->local_type, local->type + 1);
  atomic_store(&ice->remote_type, remote->type + 1);
  atomic_store(&ice->transport, local->transport + 1);
  notify(ice);
}
static void gathered(NiceAgent* agent, guint stream, void* data) {
  (void)agent;
  (void)stream;
  K2Ice* ice = data;
  atomic_store(&ice->done, 1);
  notify(ice);
}
static void received(NiceAgent* agent, guint stream, guint component, guint size, gchar* bytes,
                     gpointer data) {
  (void)agent;
  (void)stream;
  (void)component;
  K2Ice* ice = data;
  pthread_mutex_lock(&ice->mutex);
  if (size <= DATAGRAM && ice->count < PACKETS) {
    unsigned slot = (ice->read + ice->count++) % PACKETS;
    ice->packets[slot].size = size;
    memcpy(ice->packets[slot].bytes, bytes, size);
  } else
    atomic_fetch_add(&ice->dropped, 1);
  pthread_mutex_unlock(&ice->mutex);
  notify(ice);
}
static void* run(void* data) {
  K2Ice* ice = data;
  g_main_context_push_thread_default(ice->context);
  g_main_loop_run(ice->loop);
  g_main_context_pop_thread_default(ice->context);
  return NULL;
}
K2Ice* k2_ice_create(void) {
  nice_debug_disable(TRUE);
  K2Ice* ice = calloc(1, sizeof(*ice));
  if (!ice) return NULL;
  ice->fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (ice->fd < 0) {
    free(ice);
    return NULL;
  }
  pthread_mutex_init(&ice->mutex, NULL);
  ice->context = g_main_context_new();
  ice->loop = g_main_loop_new(ice->context, FALSE);
  ice->agent =
      nice_agent_new_full(ice->context, NICE_COMPATIBILITY_RFC5245,
                          NICE_AGENT_OPTION_ICE_TRICKLE | NICE_AGENT_OPTION_CONSENT_FRESHNESS);
  if (!ice->agent) {
    k2_ice_destroy(ice);
    return NULL;
  }
  g_object_set(ice->agent, "controlling-mode", FALSE, "upnp", FALSE, "ice-tcp", TRUE, "ice-udp",
               TRUE, NULL);
  g_signal_connect(ice->agent, "component-state-changed", G_CALLBACK(changed), ice);
  g_signal_connect(ice->agent, "new-candidate-full", G_CALLBACK(candidate), ice);
  g_signal_connect(ice->agent, "new-selected-pair-full", G_CALLBACK(selected), ice);
  g_signal_connect(ice->agent, "candidate-gathering-done", G_CALLBACK(gathered), ice);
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
int k2_ice_candidate(K2Ice* ice, const char* value) {
  if (ice->remote_done) return 0;
  if (!*value) {
    ice->remote_done = 1;
    if (atomic_load(&ice->remote_candidates))
      nice_agent_peer_candidate_gathering_done(ice->agent, ice->stream);
    return 0;
  }
  char line[1027];
  if (snprintf(line, sizeof(line), "a=%s", value) >= (int)sizeof(line)) return -1;
  NiceCandidate* candidate = nice_agent_parse_remote_candidate_sdp(ice->agent, ice->stream, line);
  // Browser mDNS candidates cannot be resolved by libnice; authenticated prflx checks still work.
  if (!candidate) return strstr(value, ".local ") ? 0 : -1;
  GSList item = {.data = candidate};
  int result = nice_agent_set_remote_candidates(ice->agent, ice->stream, 1, &item);
  nice_candidate_free(candidate);
  if (result > 0) atomic_fetch_add(&ice->remote_candidates, 1);
  return result < 0 ? -1 : 0;
}
int k2_ice_start(K2Ice* ice, const K2IceConfig* config, const char* bind, unsigned port,
                 const char* local, const char* remote) {
  ice->relay_only = config->relay_only;
  g_object_set(ice->agent, "force-relay", config->relay_only, NULL);
  if (config->stun_host[0])
    g_object_set(ice->agent, "stun-server", config->stun_host, "stun-server-port",
                 config->stun_port, NULL);
  NiceAddress address;
  nice_address_init(&address);
  if (!nice_address_set_from_string(&address, bind) ||
      !nice_agent_add_local_address(ice->agent, &address))
    return -1;
  ice->stream = nice_agent_add_stream(ice->agent, 1);
  if (!ice->stream) return -1;
  nice_agent_set_stream_name(ice->agent, ice->stream, "video");
  (void)port;  // POC: gather fresh TCP/UDP ports; advertise their actual values in SDP.
  char ufrag[65], pwd[129];
  if (attribute(local, "a=ice-ufrag:", ufrag, sizeof(ufrag)) ||
      attribute(local, "a=ice-pwd:", pwd, sizeof(pwd)))
    return -1;
  int ok = nice_agent_set_local_credentials(ice->agent, ice->stream, ufrag, pwd);
  explicit_bzero(pwd, sizeof(pwd));
  if (!ok || attribute(remote, "a=ice-ufrag:", ufrag, sizeof(ufrag)) ||
      attribute(remote, "a=ice-pwd:", pwd, sizeof(pwd)))
    return -1;
  ok = nice_agent_set_remote_credentials(ice->agent, ice->stream, ufrag, pwd);
  explicit_bzero(pwd, sizeof(pwd));
  if (!ok) return -1;
  for (unsigned i = 0; i < config->turn_count; i++) {
    const K2TurnServer* server = &config->turn[i];
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *resolved = NULL;
    if (getaddrinfo(server->host, NULL, &hints, &resolved)) return -1;
    char host[64];
    int error = getnameinfo(resolved->ai_addr, resolved->ai_addrlen, host, sizeof(host), NULL, 0,
                            NI_NUMERICHOST);
    freeaddrinfo(resolved);
    NiceRelayType type = server->transport == 2   ? NICE_RELAY_TYPE_TURN_TLS
                         : server->transport == 1 ? NICE_RELAY_TYPE_TURN_TCP
                                                  : NICE_RELAY_TYPE_TURN_UDP;
    if (error || !nice_agent_set_relay_info(ice->agent, ice->stream, 1, host, server->port,
                                            server->username, server->password, type))
      return -1;
  }
  if (!nice_agent_attach_recv(ice->agent, ice->stream, 1, ice->context, received, ice) ||
      !nice_agent_gather_candidates(ice->agent, ice->stream))
    return -1;
  const char* p = remote;
  while ((p = strstr(p, "a=candidate:"))) {
    char value[1025];
    size_t n = strcspn(p + 2, "\r\n");
    if (n >= sizeof(value)) return -1;
    memcpy(value, p + 2, n);
    value[n] = 0;
    if (k2_ice_candidate(ice, value)) return -1;
    p += n + 2;
  }
  if (strstr(remote, "a=end-of-candidates")) k2_ice_candidate(ice, "");
  if (pthread_create(&ice->thread, NULL, run, ice)) return -1;
  ice->threaded = 1;
  return 0;
}
static void closed(GObject* object, GAsyncResult* result, gpointer data) {
  (void)object;
  (void)result;
  K2Ice* ice = data;
  ice->stream = 0;
  g_main_loop_quit(ice->loop);
}
static gboolean stop_loop(gpointer data) {
  K2Ice* ice = data;
  nice_agent_close_async(ice->agent, closed, ice);
  return G_SOURCE_REMOVE;
}
void k2_ice_destroy(K2Ice* ice) {
  if (!ice) return;
  if (ice->threaded) {
    GSource* stop = g_idle_source_new();
    g_source_set_callback(stop, stop_loop, ice, NULL);
    g_source_attach(stop, ice->context);
    g_source_unref(stop);
    pthread_join(ice->thread, NULL);
  }
  if (ice->agent) {
    if (ice->stream) nice_agent_remove_stream(ice->agent, ice->stream);
    g_object_unref(ice->agent);
  }
  if (ice->loop) g_main_loop_unref(ice->loop);
  if (ice->context) g_main_context_unref(ice->context);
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
  int n = nice_agent_send(ice->agent, ice->stream, 1, (guint)size, (const char*)bytes);
  if (n != size) atomic_fetch_add(&ice->send_errors, 1);
  return n == size ? n : -1;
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
  return state == NICE_COMPONENT_STATE_CONNECTED || state == NICE_COMPONENT_STATE_READY ? 1
         : state == NICE_COMPONENT_STATE_FAILED                                         ? -1
                                                                                        : 0;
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
    ice->end_sent = present = 1;
  }
  pthread_mutex_unlock(&ice->mutex);
  return present;
}
const char* k2_ice_error(K2Ice* ice) {
  if (ice->relay_only && atomic_load(&ice->done) && !atomic_load(&ice->relay_candidates))
    return "relay_unavailable";
  return atomic_load(&ice->state) == NICE_COMPONENT_STATE_FAILED ? "ice_failed" : "none";
}
static const char* kind(NiceCandidateType type) {
  switch (type) {
    case NICE_CANDIDATE_TYPE_HOST:
      return "host";
    case NICE_CANDIDATE_TYPE_SERVER_REFLEXIVE:
      return "srflx";
    case NICE_CANDIDATE_TYPE_PEER_REFLEXIVE:
      return "prflx";
    case NICE_CANDIDATE_TYPE_RELAYED:
      return "relay";
    default:
      return "none";
  }
}
cJSON* k2_ice_status(K2Ice* ice) {
  cJSON* status = cJSON_CreateObject();
  int local = atomic_load(&ice->local_type), remote = atomic_load(&ice->remote_type);
  static const char* states[] = {"disconnected", "gathering", "connecting",
                                 "connected",    "completed", "failed"};
  int state = atomic_load(&ice->state);
  cJSON_AddStringToObject(status, "state", state >= 0 && state < 6 ? states[state] : "failed");
  cJSON_AddStringToObject(status, "local_candidate_type", local ? kind(local - 1) : "none");
  cJSON_AddStringToObject(status, "remote_candidate_type", remote ? kind(remote - 1) : "none");
  cJSON_AddStringToObject(
      status, "transport",
      local ? (atomic_load(&ice->transport) == NICE_CANDIDATE_TRANSPORT_UDP + 1 ? "udp" : "tcp")
            : "none");
  cJSON_AddBoolToObject(status, "gathering_done", atomic_load(&ice->done));
  cJSON_AddNumberToObject(status, "queue_drops", atomic_load(&ice->dropped));
  cJSON_AddNumberToObject(status, "send_errors", atomic_load(&ice->send_errors));
  cJSON_AddNumberToObject(status, "remote_candidates", atomic_load(&ice->remote_candidates));
  cJSON_AddNumberToObject(status, "relay_candidates", atomic_load(&ice->relay_candidates));
  cJSON_AddStringToObject(status, "error", k2_ice_error(ice));
  return status;
}
int k2_ice_answer(K2Ice* ice, char* answer, unsigned cap) {
  // Keep gathered candidates in the accepted video media section, before rejected media.
  char* insert = strstr(answer, "a=candidate:");
  if (!insert) return -1;
  char* end = strstr(insert, "\r\n");
  if (!end) return -1;
  memmove(insert, end + 2, strlen(end + 2) + 1);
  GSList* candidates = nice_agent_get_local_candidates(ice->agent, ice->stream, 1);
  int result = 0;
  for (GSList* p = candidates; p; p = p->next) {
    NiceCandidate* c = p->data;
    if (ice->relay_only && c->type != NICE_CANDIDATE_TYPE_RELAYED) continue;
    char* line = nice_agent_generate_local_candidate_sdp(ice->agent, c);
    size_t n = line ? strlen(line) : 0;
    if (n && strlen(answer) + n + 3 < cap) {
      memmove(insert + n + 2, insert, strlen(insert) + 1);
      memcpy(insert, line, n);
      memcpy(insert + n, "\r\n", 2);
      insert += n + 2;
    } else
      result = -1;
    g_free(line);
  }
  g_slist_free_full(candidates, (GDestroyNotify)nice_candidate_free);
  return result;
}

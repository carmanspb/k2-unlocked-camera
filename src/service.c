// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "cJSON.h"
#include "civetweb.h"
#include "h264_cache.h"
#include "ice_transport.h"
#include "network.h"
#include "rtsp_server.h"
#include "service_config.h"
#include "signaling.h"
#include "snapshot.h"
#include "source.h"
#ifndef K2_REVISION
#define K2_REVISION "development"
#endif
#ifndef K2_SRTP_BACKEND
#define K2_SRTP_BACKEND "portable"
#endif
extern void k2_http_shutdown(const struct mg_connection*);
#define MAX_PEERS 6
typedef enum { VIEWER_LOCAL, VIEWER_CLOUD, VIEWER_PRINT, VIEWER_ROLES } ViewerRole;
static ViewerRole cloud_role = VIEWER_CLOUD, print_role = VIEWER_PRINT;

typedef struct {
  PeerConnection* pc;
  K2Ice* ice;
  K2IceConfig ice_config;
  int configured, answer_sent, ice_connected;
  ViewerRole role;
  char video_mid[32];
  unsigned video_mline, early_count;
  char early_candidates[16][1025];
  unsigned id;
  int waiting;
  uint64_t created, connected_at, transport_ended_at, last_rtcp_at;
  const struct mg_connection* ws;
} Viewer;
typedef struct {
  unsigned id;
  size_t size;
  unsigned candidates;
  int requested_close;
  char data[65537];
} WsSession;
static struct {
  ServiceConfig config;
  pthread_mutex_t mutex;
  pthread_cond_t frame;
  Viewer peers[MAX_PEERS];
  unsigned bridge_viewer_leases[VIEWER_ROLES];
  unsigned next_id, snapshot_jobs, pending_full, pending_ai, queued_full;
  CameraSource source;
  H264Cache cache;
  int keyframe_pending;
  uint8_t* keyframe;
  size_t keyframe_size;
  RtspServer rtsp;
  int capturing, wakeup[2];
  uint64_t generation, errors, retry, last_keyframe_request, bad_buffers;
  uint64_t next_snapshot_log[3];
  unsigned suppressed_snapshot_logs[3];
} g;
static struct {
  pthread_mutex_t mutex;
  pthread_cond_t ready;
  uint64_t generation;
  int busy, failed;
  uint8_t *ai, *jpeg;
  size_t ai_size, jpeg_size;
} snapshot_result = {.mutex = PTHREAD_MUTEX_INITIALIZER, .ready = PTHREAD_COND_INITIALIZER};
static _Atomic int stopped;
static void wake_loop(void) {
  char byte = 1;
  int saved = errno;
  ssize_t sent = write(g.wakeup[1], &byte, 1);
  (void)sent;
  errno = saved;
}
static void signal_stop(int sig) {
  (void)sig;
  stopped = 1;
  wake_loop();
}
static unsigned peer_count(void) {
  unsigned n = 0;
  for (int i = 0; i < MAX_PEERS; i++)
    if (g.peers[i].id) n++;
  return n;
}
static unsigned role_peer_count(ViewerRole role) {
  unsigned n = 0;
  for (int i = 0; i < MAX_PEERS; i++)
    if (g.peers[i].id && g.peers[i].role == role) n++;
  return n;
}
static unsigned reserved_slots(ViewerRole role) { return g.bridge_viewer_leases[role] != 0; }
static unsigned viewer_limit(void) {
  return g.config.max_viewers + reserved_slots(VIEWER_CLOUD) + reserved_slots(VIEWER_PRINT);
}
static unsigned shared_peer_count(void) {
  unsigned used = role_peer_count(VIEWER_LOCAL);
  for (ViewerRole role = VIEWER_CLOUD; role < VIEWER_ROLES; role++) {
    unsigned count = role_peer_count(role), reserved = reserved_slots(role);
    if (count > reserved) used += count - reserved;
  }
  return used;
}
static unsigned rtsp_slot_limit(void) {
  unsigned peers = shared_peer_count();
  return peers < g.config.max_viewers ? g.config.max_viewers - peers : 0;
}
static unsigned connected_count(void) {
  unsigned n = 0;
  for (int i = 0; i < MAX_PEERS; i++)
    if (g.peers[i].pc && peer_connection_get_state(g.peers[i].pc) == PEER_CONNECTION_CONNECTED) n++;
  return n;
}
static Viewer* find_peer(unsigned id) {
  for (int i = 0; i < MAX_PEERS; i++)
    if (id && g.peers[i].id == id) return &g.peers[i];
  return NULL;
}
static int64_t elapsed_ms(uint64_t now, uint64_t start) {
  return start ? (int64_t)(now - start) : -1;
}
static void release_peer(Viewer* v, const char* reason) {
  if (!v->id) return;
  if (v->pc) peer_connection_destroy(v->pc);
  k2_ice_destroy(v->ice);
  uint64_t now = monotonic_ms();
  unsigned id = v->id;
  int64_t age = elapsed_ms(now, v->created);
  int64_t connected = elapsed_ms(now, v->connected_at);
  int64_t last_rtcp = elapsed_ms(now, v->last_rtcp_at);
  int64_t release_delay = elapsed_ms(now, v->transport_ended_at);
  memset(v, 0, sizeof(*v));
  fprintf(
      stderr,
      "Viewer %u: released (%s) age_ms=%" PRId64 " since_connected_ms=%" PRId64
      " last_rtcp_age_ms=%" PRId64 " transport_end_to_release_ms=%" PRId64 " viewers_in_use=%u\n",
      id, reason, age, connected, last_rtcp, release_delay, peer_count() + rtsp_viewers(&g.rtsp));
  wake_loop();
}
static void state_changed(PeerConnectionState state, void* data) {
  Viewer* v = data;
  uint64_t now = monotonic_ms();
  fprintf(stderr, "Viewer %u: %s age_ms=%" PRId64 "\n", v->id,
          peer_connection_state_to_string(state), elapsed_ms(now, v->created));
  if (state == PEER_CONNECTION_CONNECTED) {
    if (!v->connected_at) v->connected_at = now;
    v->waiting = 1;
  }
  if (state == PEER_CONNECTION_FAILED || state == PEER_CONNECTION_CLOSED)
    v->transport_ended_at = now;
}
static void received_rtcp(void* data) {
  Viewer* v = data;
  v->last_rtcp_at = monotonic_ms();
}
static void request_keyframe(void* data) {
  Viewer* v = data;
  v->waiting = 1;
  uint64_t now = monotonic_ms();
  if (g.capturing && now - g.last_keyframe_request >= 500) {
    source_keyframe(&g.source);
    g.last_keyframe_request = now;
  }
}
static Viewer* reserve_peer(const struct mg_connection* ws, ViewerRole role) {
  unsigned reserved = reserved_slots(role);
  if (role != VIEWER_LOCAL && !reserved) return NULL;
  if (role_peer_count(role) >= reserved &&
      shared_peer_count() + rtsp_viewers(&g.rtsp) >= g.config.max_viewers)
    return NULL;
  for (int i = 0; i < MAX_PEERS; i++)
    if (!g.peers[i].id) {
      Viewer* v = &g.peers[i];
      *v = (Viewer){.id = ++g.next_id, .created = monotonic_ms(), .ws = ws, .role = role};
      if (!v->id) v->id = ++g.next_id;
      return v;
    }
  return NULL;
}
static int answer_peer(Viewer* v, const struct mg_connection* connection, const char* offer,
                       size_t size, char* answer, size_t cap) {
  if (v->pc) return -1;
  const struct mg_request_info* request = mg_get_request_info(connection);
  const char* remote = request->remote_addr;
  struct in_addr remote_address;
  int loopback = inet_pton(AF_INET, remote, &remote_address) == 1 &&
                 (ntohl(remote_address.s_addr) >> 24) == 127;
  char addresses[K2_NETWORK_ADDRESSES][16];
  int count = v->role == VIEWER_LOCAL && !v->configured
                  ? network_local_addresses(addresses, remote, request->server_addr,
                                            mg_get_header(connection, "Host"),
                                            mg_get_header(connection, "X-Real-IP"))
                  : network_addresses(addresses, loopback);
  if (count <= 0) return -1;
  PeerConfiguration config = {.video_codec = CODEC_H264,
                              .audio_codec = CODEC_NONE,
                              .datachannel = DATA_CHANNEL_NONE,
                              .user_data = v,
                              .on_request_keyframe = request_keyframe};
  v->pc = peer_connection_create(&config);
  if (!v->pc) return -1;
  peer_connection_oniceconnectionstatechange(v->pc, state_changed);
  k2_peer_on_rtcp(v->pc, received_rtcp);
  unsigned slot = (unsigned)(v - g.peers);
  // A relay can retain an allocation for a port after the previous viewer closes.
  unsigned port = v->configured && v->ice_config.turn_count ? 0 : g.config.ice_port + slot;
  if (signaling_answer(v->pc, offer, size, addresses[0], port, g.config.fps, answer, cap))
    return -1;
  const char* video = strstr(answer, "m=video 9 ");
  if (video) {
    for (const char* line = answer; line < video; line++)
      if ((line == answer || line[-1] == '\n') && !strncmp(line, "m=", 2)) v->video_mline++;
    const char* mid = strstr(video, "a=mid:");
    if (mid) {
      mid += 6;
      size_t n = strcspn(mid, "\r\n");
      if (n < sizeof(v->video_mid)) {
        memcpy(v->video_mid, mid, n);
        v->video_mid[n] = 0;
      }
    }
  }
  if (v->configured) {
    v->ice = k2_ice_create();
    if (!v->ice) return -1;
    k2_peer_external_transport(v->pc, v->ice, k2_ice_fd(v->ice), k2_ice_send, k2_ice_recv,
                               k2_ice_ready);
    if (k2_ice_start(v->ice, &v->ice_config, NULL, port, answer, offer)) return -1;
    if (v->ice_config.relay_only)
      port = 0;
    else if (!port)
      port = k2_ice_host_port(v->ice);
    for (unsigned i = 0; i < v->early_count; i++)
      if (k2_ice_candidate(v->ice, v->early_candidates[i])) return -1;
    explicit_bzero(v->early_candidates, sizeof(v->early_candidates));
    v->early_count = 0;
    explicit_bzero(&v->ice_config, sizeof(v->ice_config));
  }
  if (port) {
    if (network_candidates(answer, cap, addresses, (unsigned)count, port)) return -1;
  } else {
    char* candidate;
    while ((candidate = strstr(answer, "a=candidate:"))) {
      char* end = strstr(candidate, "\r\n");
      if (!end) return -1;
      memmove(candidate, end + 2, strlen(end + 2) + 1);
    }
  }
  fprintf(stderr, "Viewer %u: offer accepted (%s ICE)\n", v->id, v->ice ? "full" : "passive");
  wake_loop();
  return 0;
}
static int response(struct mg_connection* c, int status, const char* type, const void* data,
                    size_t size, const char* extra) {
  const char* reason = status == 200   ? "OK"
                       : status == 201 ? "Created"
                       : status == 204 ? "No Content"
                       : status == 400 ? "Bad Request"
                       : status == 404 ? "Not Found"
                       : status == 405 ? "Method Not Allowed"
                       : status == 413 ? "Content Too Large"
                       : status == 503 ? "Service Unavailable"
                                       : "Error";
  mg_printf(c,
            "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: "
            "no-store\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, "
            "POST, DELETE, OPTIONS\r\nAccess-Control-Allow-Headers: "
            "Content-Type\r\nAccess-Control-Expose-Headers: Location\r\n%s\r\n",
            status, reason, type, size, extra ? extra : "");
  if (size) mg_write(c, data, size);
  return status;
}
static int error_response(struct mg_connection* c, int status, const char* message) {
  return response(c, status, "text/plain", message, strlen(message), NULL);
}
static int source_query(const struct mg_connection* c) {
  const struct mg_request_info* r = mg_get_request_info(c);
  char src[64];
  if (!r->query_string) return 1;
  int n = mg_get_var(r->query_string, strlen(r->query_string), "src", src, sizeof(src));
  return n == -1 || (n > 0 && !strcmp(src, "chamber"));
}
static int read_body(struct mg_connection* c, char* out, size_t cap) {
  const struct mg_request_info* r = mg_get_request_info(c);
  if (r->content_length <= 0 || (unsigned long long)r->content_length >= cap) return -1;
  size_t length = (size_t)r->content_length, at = 0;
  while (at < length) {
    int n = mg_read(c, out + at, length - at);
    if (n <= 0) return -1;
    at += (size_t)n;
  }
  out[length] = 0;
  return (int)length;
}
static const char player[] =
    "<!doctype html><html><head><meta name='viewport' "
    "content='width=device-width,initial-scale=1'><title>K2 Camera</title>"
    "<style>body{margin:0;background:#111;color:#eee;font:16px "
    "sans-serif}video{width:100%;max-height:100vh}p{padding:12px}</style></head><body>"
    "<video id='video' autoplay muted playsinline></video><p id='status'>Connecting to "
    "camera…</p><script>"
    "let pc,ws,retry;const "
    "video=document.getElementById('video'),status=document.getElementById('status');"
    "async function "
    "start(){clearTimeout(retry);pc?.close();ws?.close();status.textContent='Connecting to "
    "camera…';"
    "pc=new RTCPeerConnection({iceServers:[]});pc.addTransceiver('video',{direction:'recvonly'});"
    "pc.ontrack=e=>{video.srcObject=new MediaStream([e.track]);video.play().catch(()=>{});};"
    "pc.onicecandidate=e=>{if(e.candidate&&ws.readyState===1)ws.send(JSON.stringify({type:'webrtc/"
    "candidate',value:e.candidate.candidate}));};"
    "pc.onconnectionstatechange=()=>{if(pc.connectionState==='connected')status.textContent='';"
    "else if(pc.connectionState==='failed'||pc.connectionState==='disconnected')ws?.close();};"
    "ws=new "
    "WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/api/"
    "ws'+location.search);"
    "ws.onopen=async()=>{try{const offer=await pc.createOffer();await "
    "pc.setLocalDescription(offer);ws.send(JSON.stringify({type:'webrtc/"
    "offer',value:offer.sdp}));}catch(e){status.textContent='Camera connection failed';}};"
    "ws.onmessage=async e=>{const m=JSON.parse(e.data);if(m.type==='webrtc/answer'){try{await "
    "pc.setRemoteDescription({type:'answer',sdp:m.value});}catch(e){status.textContent='Camera "
    "connection failed';}}else if(m.type==='error')status.textContent=m.value;};"
    "ws.onclose=()=>{status.textContent='Camera disconnected. "
    "Reconnecting…';retry=setTimeout(start,2000);};}"
    "start();window.addEventListener('pagehide',()=>{ws.onclose=null;ws.close();pc.close();});</"
    "script></body></html>";
typedef struct {
  uint64_t generation;
  uint8_t* h264;
  size_t size;
  unsigned frames;
} PairTask;

static void publish_ai(const uint8_t* frame, size_t size, void* data) {
  uint64_t generation = *(const uint64_t*)data;
  pthread_mutex_lock(&snapshot_result.mutex);
  if (snapshot_result.generation == generation && snapshot_result.busy) {
    snapshot_result.ai = malloc(size);
    if (snapshot_result.ai) {
      memcpy(snapshot_result.ai, frame, size);
      snapshot_result.ai_size = size;
    } else
      snapshot_result.failed = 1;
    pthread_cond_broadcast(&snapshot_result.ready);
  }
  pthread_mutex_unlock(&snapshot_result.mutex);
}

static void* process_pair(void* data) {
  PairTask* task = data;
  uint8_t* jpeg = NULL;
  size_t jpeg_size = 0;
  int result = snapshot_pair(task->h264, task->size, task->frames, publish_ai, &task->generation,
                             &jpeg, &jpeg_size);
  pthread_mutex_lock(&snapshot_result.mutex);
  if (snapshot_result.generation == task->generation) {
    snapshot_result.jpeg = jpeg;
    snapshot_result.jpeg_size = jpeg_size;
    snapshot_result.failed |= result != 0;
    snapshot_result.busy = 0;
    pthread_cond_broadcast(&snapshot_result.ready);
  } else
    free(jpeg);
  pthread_mutex_unlock(&snapshot_result.mutex);
  free(task->h264);
  free(task);
  return NULL;
}

static int shared_snapshot(uint64_t generation, const uint8_t* h264, size_t size, unsigned frames,
                           int mode, int pair, uint8_t** image, size_t* image_size) {
  for (;;) {
    pthread_mutex_lock(&snapshot_result.mutex);
    uint8_t* cached = mode == 2 ? snapshot_result.ai : snapshot_result.jpeg;
    size_t cached_size = mode == 2 ? snapshot_result.ai_size : snapshot_result.jpeg_size;
    if (snapshot_result.generation == generation && cached) {
      *image = malloc(cached_size);
      if (*image) {
        memcpy(*image, cached, cached_size);
        *image_size = cached_size;
      }
      pthread_mutex_unlock(&snapshot_result.mutex);
      return *image ? 0 : -1;
    }
    if (snapshot_result.busy) {
      pthread_cond_wait(&snapshot_result.ready, &snapshot_result.mutex);
      pthread_mutex_unlock(&snapshot_result.mutex);
      continue;
    }
    if (snapshot_result.generation == generation && snapshot_result.failed) {
      pthread_mutex_unlock(&snapshot_result.mutex);
      return mode == 2 ? snapshot_nv12(h264, size, frames, image, image_size)
                       : snapshot_jpeg(g.config.ffmpeg, h264, size, frames, 0, image, image_size);
    }
    free(snapshot_result.ai);
    free(snapshot_result.jpeg);
    snapshot_result.ai = snapshot_result.jpeg = NULL;
    snapshot_result.ai_size = snapshot_result.jpeg_size = 0;
    snapshot_result.generation = generation;
    snapshot_result.busy = 1;
    snapshot_result.failed = 0;
    pthread_mutex_unlock(&snapshot_result.mutex);
    if (pair) {
      PairTask* task = malloc(sizeof(*task));
      if (task) {
        task->h264 = malloc(size);
        if (task->h264) {
          memcpy(task->h264, h264, size);
          task->generation = generation;
          task->size = size;
          task->frames = frames;
          pthread_t thread;
          if (!pthread_create(&thread, NULL, process_pair, task)) {
            pthread_detach(thread);
            continue;
          }
          free(task->h264);
        }
        free(task);
      }
    } else {
      uint8_t* result = NULL;
      size_t result_size = 0;
      int status =
          mode == 2 ? snapshot_nv12(h264, size, frames, &result, &result_size)
                    : snapshot_jpeg(g.config.ffmpeg, h264, size, frames, 0, &result, &result_size);
      pthread_mutex_lock(&snapshot_result.mutex);
      if (!status) {
        if (mode == 2) {
          snapshot_result.ai = result;
          snapshot_result.ai_size = result_size;
        } else {
          snapshot_result.jpeg = result;
          snapshot_result.jpeg_size = result_size;
        }
      } else
        snapshot_result.failed = 1;
      snapshot_result.busy = 0;
      pthread_cond_broadcast(&snapshot_result.ready);
      pthread_mutex_unlock(&snapshot_result.mutex);
      if (status) return -1;
      continue;
    }
    pthread_mutex_lock(&snapshot_result.mutex);
    snapshot_result.failed = 1;
    snapshot_result.busy = 0;
    pthread_cond_broadcast(&snapshot_result.ready);
    pthread_mutex_unlock(&snapshot_result.mutex);
  }
}

static int snapshot_request(struct mg_connection* c, int mode) {
  const char* format = mode == 2 ? "ai-nv12" : mode == 1 ? "ai-jpeg" : "jpeg";
  uint64_t start = monotonic_ms();
  pthread_mutex_lock(&g.mutex);
  if (mode == 0 && g.pending_full) {
    if (g.queued_full) {
      pthread_mutex_unlock(&g.mutex);
      fprintf(stderr, "Camera snapshot %s failed: queue full\n", format);
      return error_response(c, 503, "Regular snapshot queue full");
    }
    g.queued_full++;
    struct timespec queue_until;
    clock_gettime(CLOCK_MONOTONIC, &queue_until);
    queue_until.tv_sec += 3;
    int queued = 0;
    while (!stopped && g.pending_full && !queued)
      queued = pthread_cond_timedwait(&g.frame, &g.mutex, &queue_until);
    g.queued_full--;
    if (stopped || queued) {
      pthread_mutex_unlock(&g.mutex);
      fprintf(stderr, "Camera snapshot %s failed: queue %s\n", format,
              queued ? strerror(queued) : "stopping");
      return error_response(c, 503, "Regular snapshot queue timed out");
    }
  }
  if (g.snapshot_jobs >= 2) {
    pthread_mutex_unlock(&g.mutex);
    fprintf(stderr, "Camera snapshot %s failed: workers busy\n", format);
    return error_response(c, 503, "Snapshot workers busy");
  }
  g.snapshot_jobs++;
  if (mode == 0) g.pending_full++;
  if (mode == 2) g.pending_ai++;
  uint64_t generation = g.generation, errors = g.errors;
  int was_capturing = g.capturing;
  uint64_t bad_buffers_at_start = g.bad_buffers;
  wake_loop();
  struct timespec until;
  clock_gettime(CLOCK_MONOTONIC, &until);
  until.tv_sec += 10;
  int wait = 0;
  while (!stopped && g.errors == errors && (g.generation <= generation || !g.cache.frames) && !wait)
    wait = pthread_cond_timedwait(&g.frame, &g.mutex, &until);
  uint8_t* h264 = NULL;
  size_t size = 0;
  unsigned frames = 0;
  uint64_t ready_generation = 0;
  int pair = 0;
  const char* stage = "decoder";
  if (!stopped && g.errors == errors && g.generation > generation && g.cache.frames) {
    ready_generation = g.generation;
    size = g.cache.size;
    frames = g.cache.frames;
    h264 = malloc(size);
    if (h264)
      memcpy(h264, g.cache.data, size);
    else
      stage = "frame allocation";
    pair = g.pending_full && g.pending_ai;
  } else {
    stage = stopped              ? "service stopping"
            : g.errors != errors ? "capture error"
            : wait == ETIMEDOUT  ? "fresh frame timed out"
            : wait               ? strerror(wait)
                                 : "no fresh frame";
  }
  uint64_t bad_buffers = g.bad_buffers - bad_buffers_at_start;
  pthread_mutex_unlock(&g.mutex);
  uint64_t frame_ready = monotonic_ms();
  uint8_t* image = NULL;
  size_t image_size = 0;
  int success =
      h264 &&
      (mode == 0 || mode == 2
           ? shared_snapshot(ready_generation, h264, size, frames, mode, pair, &image, &image_size)
           : snapshot_jpeg(g.config.ffmpeg, h264, size, frames, mode, &image, &image_size)) == 0;
  free(h264);
  uint64_t complete = monotonic_ms();
  // Print Watch normally cancels at 2 s. Log slow successes too, since the
  // snapshot can finish after the downstream client has already closed.
  pthread_mutex_lock(&g.mutex);
  int log_snapshot = !success || (mode == 2 && complete - start >= 2000);
  unsigned suppressed = 0;
  if (log_snapshot && complete >= g.next_snapshot_log[mode]) {
    // Count suppressed diagnostics for the next logged request.
    g.next_snapshot_log[mode] = complete + 10000;
    suppressed = g.suppressed_snapshot_logs[mode];
    g.suppressed_snapshot_logs[mode] = 0;
  } else if (log_snapshot) {
    g.suppressed_snapshot_logs[mode]++;
    log_snapshot = 0;
  }
  g.snapshot_jobs--;
  if (mode == 0) g.pending_full--;
  if (mode == 2) g.pending_ai--;
  pthread_cond_broadcast(&g.frame);
  pthread_mutex_unlock(&g.mutex);
  if (log_snapshot) {
    fprintf(stderr,
            "Camera snapshot %s %s: capture=%s wait_ms=%" PRIu64 " decode_ms=%" PRIu64
            " input_frames=%u h264_bytes=%zu capture_wait_bad_buffers=%" PRIu64 " suppressed=%u\n",
            format, success ? "slow" : stage, was_capturing ? "active" : "idle",
            frame_ready - start, complete - frame_ready, frames, size, bad_buffers, suppressed);
  }
  wake_loop();
  int status = success ? response(c, 200, mode == 2 ? "application/octet-stream" : "image/jpeg",
                                  image, image_size, NULL)
                       : error_response(c, 503, "Snapshot unavailable");
  free(image);
  return status;
}
static int request(struct mg_connection* c, void* data) {
  (void)data;
  const struct mg_request_info* r = mg_get_request_info(c);
  const char* uri = r->local_uri;
  if (!uri) return error_response(c, 400, "Invalid path");
  if (!strcmp(r->request_method, "OPTIONS")) return response(c, 204, "text/plain", NULL, 0, NULL);
  if (!source_query(c)) return error_response(c, 404, "Unknown camera");
  if (!strcmp(r->request_method, "GET")) {
    if (!strcmp(uri, "/") || !strcmp(uri, "/stream.html") || !strcmp(uri, "/webrtc.html"))
      return response(c, 200, "text/html; charset=utf-8", player, strlen(player), NULL);
    if (!strcmp(uri, "/api/frame.jpeg")) return snapshot_request(c, 0);
    if (!strcmp(uri, "/api/ai/frame.jpeg")) return snapshot_request(c, 1);
    if (!strcmp(uri, "/api/ai/frame.nv12")) return snapshot_request(c, 2);
    if (!strcmp(uri, "/api/capabilities")) {
      char json[512];
      snprintf(
          json, sizeof(json),
          "{\"version\":1,\"stream\":\"chamber\",\"signaling\":\"/api/ws\","
          "\"offerer\":false,\"answerer\":true,\"codec\":\"H264\","
          "\"packetization_mode\":1,\"ice\":\"passive-or-full-ipv4\","
          "\"local_candidates\":\"host-srflx-relay\",\"local_turn\":true,\"ice_config_version\":1,"
          "\"turn_udp\":true,\"turn_tcp\":false,"
          "\"session_lifetime\":\"websocket\",\"bridge_viewer_port\":%u}",
          g.config.cloud_viewer_port);
      return response(c, 200, "application/json", json, strlen(json), NULL);
    }
    if (!strcmp(uri, "/api/streams") || !strcmp(uri, "/api/status")) {
      pthread_mutex_lock(&g.mutex);
      unsigned viewers = peer_count() + rtsp_viewers(&g.rtsp);
      unsigned max_viewers = viewer_limit();
      unsigned cloud_viewers = role_peer_count(VIEWER_CLOUD);
      unsigned print_viewers = role_peer_count(VIEWER_PRINT);
      unsigned cloud_slots = reserved_slots(VIEWER_CLOUD);
      unsigned print_slots = reserved_slots(VIEWER_PRINT);
      int capture = g.capturing;
      uint64_t frames = g.generation;
      pthread_mutex_unlock(&g.mutex);
      char json[2048];
      if (!strcmp(uri, "/api/status")) {
        unsigned cloud_in_use = cloud_slots && cloud_viewers;
        unsigned print_in_use = print_slots && print_viewers;
        unsigned regular_viewers = viewers - cloud_viewers - print_viewers;
        unsigned shared_in_use = viewers - cloud_in_use - print_in_use;
        unsigned shared_available =
            shared_in_use < g.config.max_viewers ? g.config.max_viewers - shared_in_use : 0;
        unsigned cloud_available = cloud_slots - cloud_in_use;
        unsigned print_available = print_slots - print_in_use;
        snprintf(
            json, sizeof(json),
            "{\"implementation\":\"native\",\"revision\":\"%s\",\"srtp_backend\":\"%s\","
            "\"viewers\":%u,\"max_viewers\":%u,\"total_max_viewers\":%u,\"available_viewers\":%u,"
            "\"capture_active\":%s,\"frames\":%llu,\"width\":%u,\"height\":%u,\"fps\":%u,"
            "\"cloud_viewers\":%u,\"print_viewers\":%u,\"local_max_viewers\":%u,"
            "\"cloud_slots\":%u,\"print_slots\":%u,\"viewer_slots\":{"
            "\"regular\":{\"viewers\":%u,\"in_use\":%u,\"max_viewers\":%u,\"available\":%u},"
            "\"creality_cloud\":{\"viewers\":%u,\"in_use\":%u,\"max_viewers\":%u,\"available\":%u},"
            "\"creality_print\":{\"viewers\":%u,\"in_use\":%u,\"max_viewers\":%u,\"available\":%u}}"
            "}",
            K2_REVISION, K2_SRTP_BACKEND, viewers, g.config.max_viewers, max_viewers,
            shared_available + cloud_available + print_available, capture ? "true" : "false",
            (unsigned long long)frames, g.config.width, g.config.height, g.config.fps,
            cloud_viewers, print_viewers, g.config.max_viewers, cloud_slots, print_slots,
            regular_viewers, shared_in_use, g.config.max_viewers, shared_available, cloud_viewers,
            cloud_in_use, cloud_slots, cloud_available, print_viewers, print_in_use, print_slots,
            print_available);
      } else {
        snprintf(json, sizeof(json), "{\"chamber\":{\"producers\":[%s],\"consumers\":[",
                 capture ? "{\"type\":\"native-h264\"}" : "");
        for (unsigned i = 0; i < viewers; i++) strcat(json, i ? ",{}" : "{}");
        strcat(json, "]}}");
      }
      return response(c, 200, "application/json", json, strlen(json), NULL);
    }
    return error_response(c, 404, "Not found");
  }
  if (!strcmp(uri, "/api/webrtc") && !strcmp(r->request_method, "POST")) {
    char *offer = malloc(K2_SDP_MAX + 1), *answer = malloc(K2_SDP_MAX + 1);
    if (!offer || !answer) {
      free(offer);
      free(answer);
      return error_response(c, 503, "Out of resources");
    }
    int size = read_body(c, offer, K2_SDP_MAX + 1);
    if (size < 0) {
      free(offer);
      free(answer);
      return error_response(c, 400, "Invalid SDP body");
    }
    pthread_mutex_lock(&g.mutex);
    Viewer* v = reserve_peer(NULL, VIEWER_LOCAL);
    int status = 503;
    unsigned id = 0;
    if (v) {
      if (!answer_peer(v, c, offer, (size_t)size, answer, K2_SDP_MAX + 1)) {
        status = 201;
        id = v->id;
      } else {
        release_peer(v, "offer_rejected");
        status = 400;
      }
    }
    pthread_mutex_unlock(&g.mutex);
    free(offer);
    char location[128];
    snprintf(location, sizeof(location), "Location: /api/webrtc/%u\r\n", id);
    int result = status == 201
                     ? response(c, 201, "application/sdp", answer, strlen(answer), location)
                     : error_response(
                           c, status,
                           status == 400 ? "Unsupported SDP offer" : "Camera viewer limit reached");
    free(answer);
    return result;
  }
  if (!strncmp(uri, "/api/webrtc/", 12) && !strcmp(r->request_method, "DELETE")) {
    char* end;
    unsigned long id = strtoul(uri + 12, &end, 10);
    if (!id || *end || id > UINT32_MAX) return error_response(c, 400, "Invalid session");
    pthread_mutex_lock(&g.mutex);
    Viewer* v = find_peer((unsigned)id);
    if (v && !v->ws) release_peer(v, "client_close");
    pthread_mutex_unlock(&g.mutex);
    return response(c, 204, "text/plain", NULL, 0, NULL);
  }
  return error_response(c, 405, "Method not allowed");
}
static int websocket_connect(const struct mg_connection* c, void* data) {
  (void)data;
  (void)c;
  return 0;
}
static void websocket_reject(struct mg_connection* c, const char* reason) {
  char json[192];
  snprintf(json, sizeof(json), "{\"type\":\"error\",\"value\":\"%s\"}", reason);
  mg_websocket_write(c, 1, json, strlen(json));
  k2_http_shutdown(c);
}
static void websocket_ready(struct mg_connection* c, void* data) {
  ViewerRole role = data ? *(const ViewerRole*)data : VIEWER_LOCAL;
  if (!source_query(c)) {
    websocket_reject(c, "Unknown camera stream");
    return;
  }
  WsSession* s = calloc(1, sizeof(*s));
  if (!s) {
    websocket_reject(c, "Camera signaling resources unavailable");
    return;
  }
  pthread_mutex_lock(&g.mutex);
  Viewer* v = reserve_peer(c, role);
  unsigned used = peer_count() + rtsp_viewers(&g.rtsp);
  unsigned limit = viewer_limit();
  if (used < limit) {
    used = shared_peer_count() + rtsp_viewers(&g.rtsp);
    limit = g.config.max_viewers;
  }
  int disabled = role != VIEWER_LOCAL && !reserved_slots(role);
  if (v) s->id = v->id;
  pthread_mutex_unlock(&g.mutex);
  if (!s->id) {
    free(s);
    if (disabled) {
      websocket_reject(c, "Creality viewer slot is disabled");
      return;
    }
    char reason[128];
    snprintf(reason, sizeof(reason),
             "Camera viewer limit reached: %u of %u slots in use. Close another camera stream and "
             "retry.",
             used, limit);
    websocket_reject(c, reason);
    return;
  }
  mg_set_user_connection_data(c, s);
  wake_loop();
}
// The private listener holds one reservation per active Bridge mode. Multiple
// control sockets for a mode still add only one slot.
static void bridge_slot_ready(struct mg_connection* c, void* data) {
  ViewerRole role = *(const ViewerRole*)data;
  pthread_mutex_lock(&g.mutex);
  g.bridge_viewer_leases[role]++;
  pthread_mutex_unlock(&g.mutex);
  mg_set_user_connection_data(c, data);
}
static int bridge_slot_data(struct mg_connection* c, int bits, char* bytes, size_t n, void* data) {
  (void)c;
  (void)bytes;
  (void)n;
  (void)data;
  int opcode = bits & 15;
  return opcode == 9 || opcode == 10;
}
static void bridge_slot_close(const struct mg_connection* c, void* data) {
  if (!mg_get_user_connection_data(c)) return;
  ViewerRole role = *(const ViewerRole*)data;
  pthread_mutex_lock(&g.mutex);
  g.bridge_viewer_leases[role]--;
  pthread_mutex_unlock(&g.mutex);
  mg_set_user_connection_data(c, NULL);
}
// Called with the transport mutex held; never includes SDP, addresses or credentials.
static char* session_json(Viewer* v, unsigned id, const char* override, const char* error) {
  cJSON* reply = cJSON_CreateObject();
  cJSON* session = cJSON_CreateObject();
  cJSON_AddStringToObject(reply, "type", "webrtc/session");
  cJSON_AddItemToObject(reply, "value", session);
  const char* state = override ? override
                      : v && v->pc
                          ? peer_connection_state_to_string(peer_connection_get_state(v->pc))
                      : v ? "new"
                          : "closed";
  cJSON_AddNumberToObject(session, "version", 1);
  cJSON_AddNumberToObject(session, "id", id);
  cJSON_AddStringToObject(session, "state", state);
  cJSON_AddStringToObject(session, "error", error);
  cJSON_AddBoolToObject(session, "answer_sent", v && v->answer_sent);
  cJSON_AddBoolToObject(session, "ice_connected", v && v->pc && k2_peer_ice_ready(v->pc));
  if (v && v->ice) cJSON_AddItemToObject(session, "ice", k2_ice_status(v->ice));
  char* json = cJSON_PrintUnformatted(reply);
  cJSON_Delete(reply);
  return json;
}
static void wipe_signal(cJSON* node) {
  for (; node; node = node->next) {
    if (node->valuestring) explicit_bzero(node->valuestring, strlen(node->valuestring));
    wipe_signal(node->child);
  }
}
static int websocket_data(struct mg_connection* c, int bits, char* bytes, size_t n, void* data) {
  (void)data;
  WsSession* s = mg_get_user_connection_data(c);
  if (!s) return 0;
  int opcode = bits & 15;
  if (opcode == 8) {
    s->requested_close = 1;
    return 0;
  }
  if (opcode == 9 || opcode == 10) return 1;
  if (opcode != 0 && opcode != 1) return 0;
  if (n > 65536 - s->size) return 0;
  memcpy(s->data + s->size, bytes, n);
  s->size += n;
  if (!(bits & 128)) return 1;
  s->data[s->size] = 0;
  const char* parse_end = NULL;
  cJSON* o = cJSON_ParseWithLengthOpts(s->data, s->size + 1, &parse_end, 1);
  if (memchr(s->data, 0, s->size)) {
    wipe_signal(o);
    cJSON_Delete(o);
    return 0;
  }
  explicit_bzero(s->data, s->size);
  s->size = 0;
  const cJSON *type = cJSON_GetObjectItemCaseSensitive(o, "type"),
              *value = cJSON_GetObjectItemCaseSensitive(o, "value");
  if (!cJSON_IsString(type) ||
      (!cJSON_IsString(value) && strcmp(type->valuestring, "webrtc/config"))) {
    wipe_signal(o);
    cJSON_Delete(o);
    return 0;
  }
  int fields = 0;
  for (const cJSON* field = o ? o->child : NULL; field; field = field->next) {
    if (!field->string || (strcmp(field->string, "type") && strcmp(field->string, "value"))) {
      wipe_signal(o);
      cJSON_Delete(o);
      return 0;
    }
    fields++;
  }
  if (fields != 2) {
    wipe_signal(o);
    cJSON_Delete(o);
    return 0;
  }
  int ok = 1;
  if (!strcmp(type->valuestring, "webrtc/config")) {
    K2IceConfig config;
    int valid = k2_ice_config(&config, value) == 0;
    pthread_mutex_lock(&g.mutex);
    Viewer* v = find_peer(s->id);
    valid = valid && v && !v->pc && !v->configured;
    if (valid) {
      v->ice_config = config;
      v->configured = 1;
    }
    pthread_mutex_unlock(&g.mutex);
    explicit_bzero(&config, sizeof(config));
    if (valid) {
      const char* reply = "{\"type\":\"webrtc/config\",\"value\":{\"version\":1}}";
      mg_websocket_write(c, 1, reply, strlen(reply));
    } else
      ok = 0;
  } else if (!strcmp(type->valuestring, "webrtc/session") && !value->valuestring[0]) {
    pthread_mutex_lock(&g.mutex);
    Viewer* v = find_peer(s->id);
    char* json = session_json(v, s->id, NULL, "none");
    pthread_mutex_unlock(&g.mutex);
    if (json) {
      mg_websocket_write(c, 1, json, strlen(json));
      free(json);
    } else
      ok = 0;

  } else if (!strcmp(type->valuestring, "webrtc/close") && !value->valuestring[0]) {
    s->requested_close = 1;
    ok = 0;
  } else if (!strcmp(type->valuestring, "webrtc/offer")) {
    char* answer = malloc(K2_SDP_MAX + 1);
    if (!answer) {
      wipe_signal(o);
      cJSON_Delete(o);
      return 0;
    }
    pthread_mutex_lock(&g.mutex);
    Viewer* v = find_peer(s->id);
    int success = v && answer_peer(v, c, value->valuestring, strlen(value->valuestring), answer,
                                   K2_SDP_MAX + 1) == 0;
    if (!success && v) release_peer(v, "offer_rejected");
    pthread_mutex_unlock(&g.mutex);
    cJSON* reply = cJSON_CreateObject();
    cJSON_AddStringToObject(reply, "type", success ? "webrtc/answer" : "error");
    cJSON_AddStringToObject(reply, "value", success ? answer : "Unsupported camera offer");
    char* json = cJSON_PrintUnformatted(reply);
    if (json) {
      int written = mg_websocket_write(c, 1, json, strlen(json));
      pthread_mutex_lock(&g.mutex);
      Viewer* v = find_peer(s->id);
      if (v && success && written > 0) {
        v->answer_sent = 1;
        fprintf(stderr, "Viewer %u: answer sent\n", v->id);
      }
      pthread_mutex_unlock(&g.mutex);
      if (written <= 0) ok = 0;
      free(json);
    } else
      ok = 0;
    cJSON_Delete(reply);
    free(answer);
    if (!success) ok = 0;
  } else if (!strcmp(type->valuestring, "webrtc/candidate")) {
    ok = ++s->candidates <= 128 && signaling_candidate(value->valuestring) == 0;
    if (ok) {
      pthread_mutex_lock(&g.mutex);
      Viewer* v = find_peer(s->id);
      ok = v != NULL;
      if (v && v->ice)
        ok = k2_ice_candidate(v->ice, value->valuestring) == 0;
      else if (v && v->configured && !v->pc) {
        if (v->early_count == 16)
          ok = 0;
        else
          strcpy(v->early_candidates[v->early_count++], value->valuestring);
      }
      pthread_mutex_unlock(&g.mutex);
      wake_loop();
    }
  } else
    ok = 0;
  // Incoming authenticated ICE checks discover peer-reflexive endpoints, including mDNS peers.
  wipe_signal(o);
  cJSON_Delete(o);
  return ok;
}
static void websocket_close(const struct mg_connection* c, void* data) {
  (void)data;
  WsSession* s = mg_get_user_connection_data(c);
  if (!s) return;
  pthread_mutex_lock(&g.mutex);
  Viewer* v = find_peer(s->id);
  if (v && v->ws == c) release_peer(v, s->requested_close ? "client_close" : "signaling_closed");
  pthread_mutex_unlock(&g.mutex);
  explicit_bzero(s, sizeof(*s));
  free(s);
  mg_set_user_connection_data(c, NULL);
}
// The recorder connects once per selected layer. Copy one fresh access unit
// under the capture lock, then do all potentially blocking writes outside it.
static void send_keyframe(int client) {
  struct timespec until;
  clock_gettime(CLOCK_MONOTONIC, &until);
  until.tv_sec += 5;
  pthread_mutex_lock(&g.mutex);
  uint64_t errors = g.errors;
  g.keyframe_pending = 1;
  wake_loop();
  while (!stopped && errors == g.errors && !g.keyframe) {
    if (pthread_cond_timedwait(&g.frame, &g.mutex, &until)) break;
  }
  uint8_t* frame = g.keyframe;
  size_t size = g.keyframe_size;
  g.keyframe = NULL;
  g.keyframe_pending = 0;
  pthread_mutex_unlock(&g.mutex);
  wake_loop();
  if (!frame) return;
  struct timeval timeout = {.tv_sec = 2};
  uint32_t length = htonl(size);
  if (!setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) &&
      send(client, &length, sizeof(length), MSG_NOSIGNAL) == sizeof(length)) {
    for (size_t offset = 0; offset < size;) {
      ssize_t n = send(client, frame + offset, size - offset, MSG_NOSIGNAL);
      if (n <= 0) break;
      offset += (size_t)n;
    }
  }
  free(frame);
}

static void* keyframe_server(void* arg) {
  int fd = *(int*)arg;
  while (!stopped) {
    int client = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    if (client < 0) {
      if (errno == EINTR) continue;
      break;
    }
    send_keyframe(client);
    close(client);
  }
  return NULL;
}

static int listen_keyframes(const char* path) {
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  if (strlen(path) >= sizeof(addr.sun_path)) return -1;
  strcpy(addr.sun_path, path);
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  struct stat st;
  if (!lstat(path, &st) && S_ISSOCK(st.st_mode)) unlink(path);
  if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) || chmod(path, 0660) || listen(fd, 1)) {
    close(fd);
    return -1;
  }
  return fd;
}

static void publish_frame(const uint8_t* data, size_t size) {
  int idr = h264_has(data, size, 5);
  h264_cache_push(&g.cache, data, size);
  if (g.keyframe_pending && !g.keyframe && idr && g.cache.frames == 1 &&
      h264_has(g.cache.data, g.cache.size, 7) && h264_has(g.cache.data, g.cache.size, 8)) {
    g.keyframe = malloc(g.cache.size);
    if (g.keyframe) {
      memcpy(g.keyframe, g.cache.data, g.cache.size);
      g.keyframe_size = g.cache.size;
    }
  }
  if (h264_has(data, size, 1) || idr) {
    g.generation++;
    pthread_cond_broadcast(&g.frame);
  }
  const uint8_t* frame = idr && g.cache.frames == 1 ? g.cache.data : data;
  size_t n = idr && g.cache.frames == 1 ? g.cache.size : size;
  for (int i = 0; i < MAX_PEERS; i++) {
    Viewer* v = &g.peers[i];
    if (!v->pc || peer_connection_get_state(v->pc) != PEER_CONNECTION_CONNECTED) continue;
    if (v->waiting && !idr) continue;
    v->waiting = 0;
    peer_connection_send_video(v->pc, frame, n);
  }
  rtsp_publish(&g.rtsp, frame, n, idr);
}
int main(int argc, char** argv) {
  int cfg = config_load(&g.config, argc, argv);
  if (cfg > 0) return 0;
  if (cfg < 0) {
    fprintf(stderr, "Invalid camera configuration\n");
    return 2;
  }
  pthread_mutex_init(&g.mutex, NULL);
  pthread_condattr_t attr;
  pthread_condattr_init(&attr);
  pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
  pthread_cond_init(&g.frame, &attr);
  pthread_condattr_destroy(&attr);
  if (pipe2(g.wakeup, O_CLOEXEC | O_NONBLOCK) || h264_cache_init(&g.cache) || peer_init()) {
    fprintf(stderr, "Native service initialization failed\n");
    return 1;
  }
  g.source.fd = -1;
  g.rtsp.listener = -1;
  signal(SIGPIPE, SIG_IGN);
  signal(SIGINT, signal_stop);
  signal(SIGTERM, signal_stop);
  if (rtsp_start(&g.rtsp, g.config.rtsp_listen, g.config.fps)) {
    fprintf(stderr, "RTSP listener failed\n");
    return 1;
  }
  mg_init_library(0);
  const char* options[] = {"listening_ports",
                           g.config.listen,
                           "num_threads",
                           "16",
                           "enable_keep_alive",
                           "yes",
                           "request_timeout_ms",
                           "10000",
                           "websocket_timeout_ms",
                           "15000",
                           "enable_websocket_ping_pong",
                           "yes",
                           "max_request_size",
                           "32768",
                           NULL};
  struct mg_context* http = mg_start(NULL, NULL, options);
  if (!http) {
    rtsp_stop(&g.rtsp);
    fprintf(stderr, "HTTP listener failed\n");
    return 1;
  }
  mg_set_request_handler(http, "/", request, NULL);
  mg_set_websocket_handler(http, "/api/ws", websocket_connect, websocket_ready, websocket_data,
                           websocket_close, NULL);
  struct mg_context* cloud_http = NULL;
  if (g.config.cloud_viewer_port) {
    char listen[32];
    snprintf(listen, sizeof(listen), "127.0.0.1:%u", g.config.cloud_viewer_port);
    options[1] = listen;
    options[3] = "10";
    cloud_http = mg_start(NULL, NULL, options);
    if (!cloud_http) {
      mg_stop(http);
      rtsp_stop(&g.rtsp);
      fprintf(stderr, "Cloud camera listener failed\n");
      return 1;
    }
    mg_set_request_handler(cloud_http, "/", request, NULL);
    mg_set_websocket_handler(cloud_http, "/api/ws", websocket_connect, websocket_ready,
                             websocket_data, websocket_close, &cloud_role);
    mg_set_websocket_handler(cloud_http, "/api/print/ws", websocket_connect, websocket_ready,
                             websocket_data, websocket_close, &print_role);
    mg_set_websocket_handler(cloud_http, "/api/bridge/cloud", websocket_connect, bridge_slot_ready,
                             bridge_slot_data, bridge_slot_close, &cloud_role);
    mg_set_websocket_handler(cloud_http, "/api/bridge/print", websocket_connect, bridge_slot_ready,
                             bridge_slot_data, bridge_slot_close, &print_role);
  }
  uint8_t* frame = malloc(K2_FRAME_MAX);
  if (!frame) stopped = 1;
  const char* socket_path = getenv("K2_CAMERA_KEYFRAME_SOCKET");
  int listener = -1;
  pthread_t recorder;
  if (socket_path && *socket_path) {
    listener = listen_keyframes(socket_path);
    if (listener < 0 || pthread_create(&recorder, NULL, keyframe_server, &listener)) {
      if (listener >= 0) close(listener);
      listener = -1;
      fprintf(stderr, "Timelapse socket unavailable\n");
    }
  }
  fprintf(stderr, "Native camera service started (%s)\n", K2_REVISION);
  while (!stopped) {
    struct pollfd fds[16] = {{.fd = g.wakeup[0], .events = POLLIN}};
    unsigned nfds = 1;
    int timeout = 1000;
    pthread_mutex_lock(&g.mutex);
    uint64_t now = monotonic_ms();
    for (int i = 0; i < MAX_PEERS; i++)
      if (g.peers[i].id) {
        Viewer* v = &g.peers[i];
        PeerConnectionState state = v->pc ? peer_connection_get_state(v->pc) : PEER_CONNECTION_NEW;
        if (state == PEER_CONNECTION_CLOSED || state == PEER_CONNECTION_FAILED ||
            ((!v->pc || state != PEER_CONNECTION_CONNECTED) &&
             now - v->created > (v->configured ? 60000U : 20000U))) {
          const char* reason =
              state == PEER_CONNECTION_CLOSED ? "connection_closed"
              : state == PEER_CONNECTION_FAILED
                  ? (v->ice && strcmp(k2_ice_error(v->ice), "none") ? k2_ice_error(v->ice)
                                                                    : "transport_failed")
              : !v->pc                   ? "offer_timeout"
              : k2_peer_ice_ready(v->pc) ? "dtls_timeout"
                                         : "ice_timeout";
          if (v->ws) {
            char* report = session_json(
                v, v->id, state == PEER_CONNECTION_CLOSED ? "closed" : "failed", reason);
            if (report) {
              mg_websocket_write((struct mg_connection*)v->ws, 1, report, strlen(report));
              free(report);
            }
            k2_http_shutdown(v->ws);
          }
          release_peer(v, reason);
          continue;
        }
        if (v->ice) {
          k2_ice_tick(v->ice);
          char candidate[256];
          while (v->answer_sent && k2_ice_local_candidate(v->ice, candidate, sizeof(candidate))) {
            cJSON* message = cJSON_CreateObject();
            cJSON_AddStringToObject(message, "type", "webrtc/candidate");
            cJSON_AddStringToObject(message, "value", candidate);
            cJSON_AddStringToObject(message, "sdpMid", v->video_mid);
            cJSON_AddNumberToObject(message, "sdpMLineIndex", v->video_mline);
            char* json = cJSON_PrintUnformatted(message);
            if (json) {
              mg_websocket_write((struct mg_connection*)v->ws, 1, json, strlen(json));
              free(json);
            }
            cJSON_Delete(message);
          }
        }
        if (v->pc && k2_peer_ice_ready(v->pc) && !v->ice_connected) {
          v->ice_connected = 1;
          fprintf(stderr, "Viewer %u: ICE connected; DTLS negotiating\n", v->id);
        }
        if (v->pc) {
          fds[nfds++] = (struct pollfd){.fd = k2_peer_socket_fd(v->pc), .events = POLLIN};
          if (state != PEER_CONNECTION_CONNECTED && (!v->ice || k2_ice_ready(v->ice) > 0))
            timeout = 20;
        }
      }
    unsigned rtsp = rtsp_viewers(&g.rtsp);
    int need = connected_count() || g.snapshot_jobs || g.keyframe_pending || rtsp;
    if (need && !g.capturing && now >= g.retry) {
      if (source_open(&g.source, g.config.device, g.config.fixture, g.config.width, g.config.height,
                      g.config.fps) == 0) {
        g.capturing = 1;
        h264_cache_clear(&g.cache);
      } else {
        g.errors++;
        g.retry = now + 1000;
        pthread_cond_broadcast(&g.frame);
      }
    }
    if (!need && g.capturing) {
      source_close(&g.source);
      g.capturing = 0;
      h264_cache_clear(&g.cache);
    }
    if (g.capturing) {
      if (g.source.fd >= 0) fds[nfds++] = (struct pollfd){.fd = g.source.fd, .events = POLLIN};
      if (g.source.fixture) {
        uint64_t now_ms = monotonic_ms();
        int until = g.source.due_ms > now_ms ? (int)(g.source.due_ms - now_ms) : 0;
        if (timeout > until) timeout = until;
      }
    }
    nfds += rtsp_pollfds(&g.rtsp, fds + nfds, 16 - nfds);
    pthread_mutex_unlock(&g.mutex);
    if (poll(fds, nfds, timeout) < 0 && errno != EINTR) {
      fprintf(stderr, "Camera event loop poll failed: %s\n", strerror(errno));
      break;
    }
    char bytes[128];
    while (read(g.wakeup[0], bytes, sizeof(bytes)) > 0) {
    }
    pthread_mutex_lock(&g.mutex);
    rtsp_step(&g.rtsp, rtsp_slot_limit());
    for (int i = 0; i < MAX_PEERS; i++)
      if (g.peers[i].pc) peer_connection_loop(g.peers[i].pc);
    if (g.capturing) {
      for (int i = 0; i < 4; i++) {
        int bad_buffer;
        int n = source_read(&g.source, frame, K2_FRAME_MAX, &bad_buffer);
        g.bad_buffers += bad_buffer;
        if (n == 0) break;
        if (n < 0) {
          source_close(&g.source);
          g.capturing = 0;
          h264_cache_clear(&g.cache);
          g.errors++;
          g.retry = monotonic_ms() + 1000;
          pthread_cond_broadcast(&g.frame);
          break;
        }
        publish_frame(frame, (size_t)n);
      }
    }
    pthread_mutex_unlock(&g.mutex);
  }
  stopped = 1;
  pthread_mutex_lock(&g.mutex);
  pthread_cond_broadcast(&g.frame);
  for (int i = 0; i < MAX_PEERS; i++) {
    if (g.peers[i].ws) k2_http_shutdown(g.peers[i].ws);
    release_peer(&g.peers[i], "service_stop");
  }
  source_close(&g.source);
  rtsp_stop(&g.rtsp);
  pthread_mutex_unlock(&g.mutex);
  if (listener >= 0) {
    shutdown(listener, SHUT_RDWR);
    pthread_join(recorder, NULL);
    close(listener);
    unlink(socket_path);
  }
  if (cloud_http) mg_stop(cloud_http);
  mg_stop(http);
  mg_exit_library();
  peer_deinit();
  free(frame);
  free(g.cache.data);
  close(g.wakeup[0]);
  close(g.wakeup[1]);
  return 0;
}

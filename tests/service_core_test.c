// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "h264_cache.h"
#include "ice_transport.h"
#include "rtp.h"
#include "rtsp_server.h"
#include "service_config.h"
#include "signaling.h"
#include "stun.h"
#define CHECK(x)                                             \
  do {                                                       \
    if (!(x)) {                                              \
      fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); \
      return 1;                                              \
    }                                                        \
  } while (0)
static unsigned packets, markers, starts, ends;
static uint32_t expected_timestamp;
static int bad_packet;
static void packet(uint8_t* p, size_t n, void* data) {
  (void)data;
  RtpHeader* h = (RtpHeader*)p;
  packets++;
  if (n < 14 || n > 1400 || ntohl(h->timestamp) != expected_timestamp || rtp_header_type(h) != 96)
    bad_packet = 1;
  if (h->mpt & 128) markers++;
  if ((p[12] & 31) == 28) {
    if (p[13] & 128) starts++;
    if (p[13] & 64) ends++;
    if ((p[13] & 31) != 5) bad_packet = 1;
  }
  // SRTP encrypts the payload in place; subsequent fragments must not reuse its bits.
  memset(p + 12, 0xa5, n - 12);
}
static int test_packets(void) {
  RtpEncoder encoder = {0};
  rtp_encoder_init(&encoder, CODEC_H264, packet, NULL);
  uint8_t data[6000];
  memset(data, 0x55, sizeof(data));
  const uint8_t prefix[] = {0, 0, 0, 1, 9, 0xf0, 0, 0, 0, 1, 0x65};
  memcpy(data, prefix, sizeof(prefix));
  data[4000] = 0;
  data[4001] = 0;
  data[4002] = 1;
  data[4003] = 0x65;
  rtp_encoder_encode(&encoder, data, sizeof(data));
  CHECK(!bad_packet && packets >= 5 && starts == 2 && ends == 2 && markers == 1);
  expected_timestamp = 6000;
  markers = 0;
  rtp_encoder_encode(&encoder, data, sizeof(data));
  CHECK(!bad_packet && markers == 1 && encoder.timestamp == 12000);
  return 0;
}
static int test_stun(void) {
  uint8_t p[160] = {0};
  p[4] = 0x21;
  p[5] = 0x12;
  p[6] = 0xa4;
  p[7] = 0x42;
  CHECK(stun_probe(p, 20) == 0);
  CHECK(stun_msg_is_valid(p, 20, "test") != 0);
  CHECK(stun_probe(p, 19) != 0);
  CHECK(stun_probe(p, 24) != 0);
  p[3] = 8;
  p[20] = 0x80;
  p[21] = 0x28;
  p[23] = 4;
  CHECK(stun_probe(p, 28) == 0);
  p[23] = 20;
  CHECK(stun_probe(p, 28) != 0);
  return 0;
}
static int test_cache(void) {
  H264Cache cache;
  CHECK(!h264_cache_init(&cache));
  uint8_t header[] = {0, 0, 0, 1, 0x67, 0xaa, 0, 0, 0, 1, 0x68, 0xbb};
  uint8_t idr[] = {0, 0, 0, 1, 0x65, 0xcc};
  uint8_t predicted[] = {0, 0, 0, 1, 0x41, 0xdd};
  h264_cache_push(&cache, header, sizeof(header));
  h264_cache_push(&cache, idr, sizeof(idr));
  CHECK(cache.frames == 1 && cache.size == sizeof(header) + sizeof(idr));
  CHECK(h264_has(cache.data, cache.size, 7) && h264_has(cache.data, cache.size, 8));
  h264_cache_push(&cache, predicted, sizeof(predicted));
  CHECK(cache.frames == 2);
  h264_cache_clear(&cache);
  CHECK(cache.frames == 0 && cache.size == 0);
  free(cache.data);
  return 0;
}
static int test_config(void) {
  ServiceConfig c;
  char* args[] = {"camera"};
  CHECK(!config_load(&c, 1, args) && c.fps == 15 && c.width == 1920 && c.max_viewers == 4 &&
        !strcmp(c.device, "/dev/video0"));
  char path[] = "/tmp/k2-camera-config-XXXXXX";
  int fd = mkstemp(path);
  CHECK(fd >= 0);
  const char* cfg =
      "# comment\r\n[camera]\r\nrtsp_listen =\nfps = 30\nwidth = 1280\nheight = 720\nmax_viewers = "
      "3\n";
  CHECK(write(fd, cfg, strlen(cfg)) == (ssize_t)strlen(cfg));
  close(fd);
  char* load[] = {"camera", "-c", path};
  CHECK(!config_load(&c, 3, load) && !c.rtsp_listen[0] && c.fps == 30 && c.height == 720 &&
        c.max_viewers == 3);
  FILE* f = fopen(path, "w");
  CHECK(f);
  fputs("[camera]\nfps = 31\n", f);
  fclose(f);
  CHECK(config_load(&c, 3, load) < 0);
  f = fopen(path, "w");
  CHECK(f);
  fputs("[camera]\nmax_viewers = 5\n", f);
  fclose(f);
  CHECK(config_load(&c, 3, load) < 0);
  f = fopen(path, "w");
  CHECK(f);
  fputs("[camera]\nice_port = 65532\nmax_viewers = 4\n", f);
  fclose(f);
  CHECK(!config_load(&c, 3, load));
  f = fopen(path, "w");
  CHECK(f);
  fputs("[camera]\nice_port = 65533\nmax_viewers = 4\n", f);
  fclose(f);
  CHECK(config_load(&c, 3, load) < 0);
  f = fopen(path, "w");
  CHECK(f);
  fputs("[camera]\nice_address = 192.0.2.123\n", f);
  fclose(f);
  CHECK(config_load(&c, 3, load) < 0);
  f = fopen(path, "w");
  CHECK(f);
  fputs("[camera]\nfps = True\n", f);
  fclose(f);
  CHECK(config_load(&c, 3, load) < 0);
  const char* invalid[] = {"{\"fps\":15}", "fps=15", "[camera]\nfps=15\nfps=16",
                           "[camera]\n[camera]", "[camera]\nfps=15.0"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
    f = fopen(path, "w");
    CHECK(f);
    fputs(invalid[i], f);
    fclose(f);
    CHECK(config_load(&c, 3, load) < 0);
  }
  unlink(path);
  return 0;
}
static int test_candidates(void) {
  CHECK(!signaling_candidate(""));
  CHECK(!signaling_candidate("candidate:1 1 udp 123 127.0.0.1 5000 typ host"));
  CHECK(!signaling_candidate("candidate:abc 1 UDP 123 viewer.local 5000 typ host generation 0"));
  CHECK(
      !signaling_candidate("candidate:2 1 udp 123 127.0.0.1 5000 typ relay raddr 0.0.0.0 rport 0"));
  CHECK(signaling_candidate("candidate:1 1 udp 123 127.0.0.1 65536 typ host") < 0);
  CHECK(signaling_candidate("candidate:1 1 udp 123 127.0.0.1 5000 typ invalid") < 0);
  CHECK(signaling_candidate("candidate:1 1 udp 4294967296 127.0.0.1 5000 typ host") < 0);
  CHECK(signaling_candidate("candidate:1 1 udp 123 127.0.0.1 5000 typ host\r\n") < 0);
  CHECK(signaling_candidate("candidate:1 1 udp 123 127.0.0.1 4294967297 typ host") < 0);
  CHECK(signaling_candidate("candidate:1 1 udp 123 127.0.0.1 -4294967295 typ host") < 0);
  CHECK(signaling_candidate("garbage") < 0);
  return 0;
}
static int test_ice_config(void) {
  K2IceConfig config;
  const char* valid[] = {
      "{\"iceServers\":[]}", "{\"iceServers\":[{\"urls\":\"stun:127.0.0.1:3478\"}]}",
      "{\"iceServers\":[{\"urls\":[\"turn:127.0.0.1:3478?transport=udp\",\"turn:127.0.0.1:3478?"
      "transport=tcp\"],\"username\":\"fixture\",\"credential\":\"fixture\"}]}"};
  for (unsigned i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
    cJSON* value = cJSON_Parse(valid[i]);
    CHECK(value);
    CHECK(!k2_ice_config(&config, value));
    cJSON_Delete(value);
  }
  CHECK(config.turn_count == 1 && config.turn[0].port == 3478);
  const char* invalid[] = {"{}",
                           "{\"iceServers\":{}}",
                           "{\"iceServers\":[],\"jwtToken\":\"fixture\"}",
                           "{\"iceServers\":[{\"urls\":\"turn:127.0.0.1\"}]}",
                           "{\"iceServers\":[{\"urls\":\"stun:127.0.0.1:65536\"}]}",
                           "{\"iceServers\":[{\"urls\":\"stun:127.0.0.1:4294967297\"}]}",
                           "{\"iceServers\":[{\"urls\":\"stun:user@host\"}]}",
                           "{\"iceServers\":[{\"urls\":\"turns:127.0.0.1\",\"username\":"
                           "\"fixture\",\"credential\":\"fixture\"}]}"};
  for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
    cJSON* value = cJSON_Parse(invalid[i]);
    CHECK(value);
    CHECK(k2_ice_config(&config, value) < 0);
    cJSON_Delete(value);
  }
  return 0;
}
static int test_rtsp_overflow(void) {
  RtspServer server;
  CHECK(!rtsp_start(&server, "", 15));
  int peers[2][2];
  for (int i = 0; i < 2; i++) {
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, peers[i]));
    server.clients[i].fd = peers[i][0];
    server.clients[i].output = malloc(K2_RTSP_QUEUE);
    CHECK(server.clients[i].output);
    const char* request =
        "SETUP /chamber/trackID=0 RTSP/1.0\r\nCSeq: 1\r\n"
        "Transport: RTP/AVP/TCP;interleaved=0-1\r\n\r\n"
        "PLAY /chamber RTSP/1.0\r\nCSeq: 2\r\n\r\n";
    CHECK(send(peers[i][1], request, strlen(request), 0) == (ssize_t)strlen(request));
  }
  rtsp_step(&server, 4);
  CHECK(rtsp_viewers(&server) == 2);
  uint8_t frame[6000];
  memset(frame, 0x55, sizeof(frame));
  memcpy(frame, "\0\0\0\1\x65", 5);
  // A nearly full slow-reader queue must not destroy the active packetizer.
  server.clients[0].output_size = K2_RTSP_QUEUE - 100;
  rtsp_publish(&server, frame, sizeof(frame), 1);
  CHECK(server.clients[0].fd == -1 && !server.clients[0].output);
  CHECK(rtsp_viewers(&server) == 1 && server.clients[1].output_size > 6000);
  rtsp_publish(&server, frame, sizeof(frame), 0);
  CHECK(server.clients[1].output_size > 12000);
  // A single oversized frame must release the remaining viewer safely too.
  size_t size = K2_RTSP_QUEUE + 6000;
  uint8_t* large = malloc(size);
  CHECK(large);
  memset(large, 0x55, size);
  memcpy(large, "\0\0\0\1\x65", 5);
  rtsp_publish(&server, large, size, 1);
  free(large);
  CHECK(!rtsp_viewers(&server) && !server.clients[1].output);
  rtsp_stop(&server);
  for (int i = 0; i < 2; i++) close(peers[i][1]);
  return 0;
}
int main(void) {
  CHECK(!test_rtsp_overflow());
  CHECK(!test_ice_config());
  CHECK(!test_candidates());
  CHECK(!test_packets());
  CHECK(!test_stun());
  CHECK(!test_cache());
  CHECK(!test_config());
  return 0;
}

// SPDX-License-Identifier: GPL-3.0-only
#include "service_config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
static int string_value(const cJSON* o, const char* key, char* out, size_t size) {
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
  if (!v) return 0;
  if (!cJSON_IsString(v) || strlen(v->valuestring) >= size || strchr(v->valuestring, '\n') ||
      strchr(v->valuestring, '\r'))
    return -1;
  strcpy(out, v->valuestring);
  return 0;
}
static int number_value(const cJSON* o, const char* key, unsigned* out, unsigned min,
                        unsigned max) {
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
  if (!v) return 0;
  if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < min ||
      v->valuedouble > max || floor(v->valuedouble) != v->valuedouble)
    return -1;
  *out = (unsigned)v->valuedouble;
  return 0;
}
int config_load(ServiceConfig* c, int argc, char** argv) {
  *c = (ServiceConfig){.listen = "127.0.0.1:1984",
                       .rtsp_listen = "127.0.0.1:8554",
                       .ice_address = "127.0.0.1",
                       .device = "/dev/video2",
                       .ffmpeg = "ffmpeg",
                       .width = 1920,
                       .height = 1080,
                       .fps = 15,
                       .ice_port = 8555,
                       .max_viewers = 4};
  const char* file = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--help")) {
      puts(
          "Usage: k2-camera [-c CONFIG.json] [--fixture ANNEXB.h264]\nNative H264 camera service; "
          "defaults to 1080p / 15 FPS.");
      return 1;
    }
    if (i + 1 >= argc) return -1;
    if (!strcmp(argv[i], "-c"))
      file = argv[++i];
    else if (!strcmp(argv[i], "--fixture")) {
      if (strlen(argv[++i]) >= sizeof(c->fixture)) return -1;
      strcpy(c->fixture, argv[i]);
    } else
      return -1;
  }
  if (!file) return 0;
  FILE* f = fopen(file, "rb");
  if (!f) return -1;
  char text[8193];
  size_t n = fread(text, 1, sizeof(text), f);
  fclose(f);
  if (n >= sizeof(text)) return -1;
  text[n] = 0;
  const char* end = NULL;
  cJSON* o = cJSON_ParseWithLengthOpts(text, n + 1, &end, 1);
  if (!cJSON_IsObject(o)) {
    cJSON_Delete(o);
    return -1;
  }
  const cJSON* entry;
  cJSON_ArrayForEach(entry, o) {
    const char* keys[] = {"listen", "rtsp_listen", "ice_address", "device",   "ffmpeg",
                          "width",  "height",      "fps",         "ice_port", "max_viewers"};
    int known = 0;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
      if (entry->string && !strcmp(entry->string, keys[i])) known = 1;
    if (!known || cJSON_GetObjectItemCaseSensitive(o, entry->string) != entry) {
      cJSON_Delete(o);
      return -1;
    }
  }
  int bad = string_value(o, "listen", c->listen, sizeof(c->listen)) ||
            string_value(o, "rtsp_listen", c->rtsp_listen, sizeof(c->rtsp_listen)) ||
            string_value(o, "ice_address", c->ice_address, sizeof(c->ice_address)) ||
            string_value(o, "device", c->device, sizeof(c->device)) ||
            string_value(o, "ffmpeg", c->ffmpeg, sizeof(c->ffmpeg)) ||
            number_value(o, "width", &c->width, 16, 4096) ||
            number_value(o, "height", &c->height, 16, 4096) ||
            number_value(o, "fps", &c->fps, 1, 60) ||
            number_value(o, "ice_port", &c->ice_port, 1024, 65531) ||
            number_value(o, "max_viewers", &c->max_viewers, 1, 4);
  cJSON_Delete(o);
  return bad ? -1 : 0;
}

// SPDX-License-Identifier: GPL-3.0-only
#include "service_config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char* trim(char* s) {
  while (isspace((unsigned char)*s)) ++s;
  size_t n = strlen(s);
  while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
  return s;
}

static int parse_config(ServiceConfig* c, char* text) {
  struct field {
    const char* key;
    char* string;
    size_t capacity;
    unsigned* number;
    unsigned min, max;
  } fields[] = {
      {"listen", c->listen, sizeof(c->listen), NULL, 0, 0},
      {"rtsp_listen", c->rtsp_listen, sizeof(c->rtsp_listen), NULL, 0, 0},
      {"device", c->device, sizeof(c->device), NULL, 0, 0},
      {"ffmpeg", c->ffmpeg, sizeof(c->ffmpeg), NULL, 0, 0},
      {"width", NULL, 0, &c->width, 16, 4096},
      {"height", NULL, 0, &c->height, 16, 4096},
      {"fps", NULL, 0, &c->fps, 1, 30},
      {"ice_port", NULL, 0, &c->ice_port, 1024, 65535},
      {"max_viewers", NULL, 0, &c->max_viewers, 1, 4},
      {"cloud_viewer_port", NULL, 0, &c->cloud_viewer_port, 0, 65535},
  };
  int section = 0;
  char* next;
  for (char* line = text; line; line = next) {
    next = strchr(line, '\n');
    if (next) *next++ = 0;
    line = trim(line);
    if (!*line || *line == '#' || *line == ';') continue;
    if (!section && !strcmp(line, "[camera]")) {
      section = 1;
      continue;
    }
    char* value = strchr(line, '=');
    if (!section || !value || strchr(line, '\r')) return -1;
    *value++ = 0;
    value = trim(value);
    char* key = trim(line);
    struct field* field = NULL;
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
      if (fields[i].key && !strcmp(fields[i].key, key)) {
        field = &fields[i];
        break;
      }
    }
    if (!field) return -1;
    field->key = NULL;  // Reject duplicates.
    if (field->string) {
      if (strlen(value) >= field->capacity) return -1;
      strcpy(field->string, value);
    } else {
      if (!*value || value[strspn(value, "0123456789")]) return -1;
      unsigned long n = strtoul(value, NULL, 10);
      if (n < field->min || n > field->max) return -1;
      *field->number = (unsigned)n;
    }
  }
  if (c->cloud_viewer_port && c->cloud_viewer_port < 1024) return -1;
  unsigned slots = c->max_viewers + (c->cloud_viewer_port ? 2 : 0);
  return section && c->ice_port + slots - 1 <= 65535 ? 0 : -1;
}

int config_load(ServiceConfig* c, int argc, char** argv) {
  *c = (ServiceConfig){.listen = "0.0.0.0:1984",
                       .rtsp_listen = "127.0.0.1:8554",
                       .device = "/dev/video0",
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
          "Usage: k2-camera [-c CONFIG.cfg] [--fixture ANNEXB.h264]\nNative H264 camera service; "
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
  int failed = ferror(f);
  fclose(f);
  if (failed || n >= sizeof(text) || memchr(text, 0, n)) return -1;
  text[n] = 0;
  return parse_config(c, text);
}

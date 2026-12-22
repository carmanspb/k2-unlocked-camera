// SPDX-License-Identifier: GPL-3.0-only
#ifndef K2_SERVICE_CONFIG_H
#define K2_SERVICE_CONFIG_H
typedef struct {
  char listen[80], rtsp_listen[80], device[512], fixture[512], ffmpeg[256];
  unsigned width, height, fps, ice_port, max_viewers, cloud_viewer_port;
} ServiceConfig;
int config_load(ServiceConfig*, int argc, char** argv);
#endif

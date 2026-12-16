// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include <errno.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
// clang-format off
#include <jpeglib.h>
// clang-format on
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct {
  GstBuffer* latest;
  unsigned frames;
  unsigned expected;
  int forwarded;
} SnapshotFrame;

static GstPadProbeReturn keep_newest(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  SnapshotFrame* snapshot = data;
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) {
    gst_buffer_replace(&snapshot->latest, GST_PAD_PROBE_INFO_BUFFER(info));
    snapshot->frames++;
    return GST_PAD_PROBE_DROP;
  }
  if ((GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) &&
      GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS && snapshot->latest &&
      snapshot->frames == snapshot->expected) {
    GstPad* peer = gst_pad_get_peer(pad);
    if (peer) {
      snapshot->forwarded = gst_pad_chain(peer, gst_buffer_ref(snapshot->latest)) == GST_FLOW_OK;
      gst_object_unref(peer);
    }
  }
  return GST_PAD_PROBE_OK;
}

static int transfer(int fd, void* data, size_t size, int writing, int timeout_ms) {
  uint8_t* bytes = data;
  while (size) {
    struct pollfd p = {.fd = fd, .events = writing ? POLLOUT : POLLIN};
    if (poll(&p, 1, timeout_ms) <= 0) return -1;
    ssize_t n = writing ? write(fd, bytes, size) : read(fd, bytes, size);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      return -1;
    }
    bytes += n;
    size -= (size_t)n;
  }
  return 0;
}

static uint8_t expand_sample(uint8_t sample, int offset, int range) {
  int value = ((int)sample - offset) * 255 + range / 2;
  if (value <= 0) return 0;
  value /= range;
  return value >= 255 ? 255 : (uint8_t)value;
}

static void scale_row(uint8_t* output, const uint8_t* input, int input_stride, int input_width,
                      int input_height, int output_width, int output_height, int output_row,
                      int output_stride, int pixel_stride, int component, int limited, int offset,
                      int range) {
  int y0 = (int)((int64_t)output_row * input_height / output_height);
  int y1 = (int)((int64_t)(output_row + 1) * input_height / output_height);
  if (y1 <= y0) y1 = y0 + 1;
  for (int x = 0; x < output_width; x++) {
    int x0 = (int)((int64_t)x * input_width / output_width);
    int x1 = (int)((int64_t)(x + 1) * input_width / output_width);
    if (x1 <= x0) x1 = x0 + 1;
    int sum = 0;
    for (int y = y0; y < y1; y++)
      for (int sx = x0; sx < x1; sx++)
        sum += input[(size_t)y * input_stride + (size_t)sx * pixel_stride + component];
    uint8_t sample = (uint8_t)((sum + (y1 - y0) * (x1 - x0) / 2) / ((y1 - y0) * (x1 - x0)));
    output[x] = limited ? expand_sample(sample, offset, range) : sample;
  }
  for (int x = output_width; x < output_stride; x++) output[x] = output[output_width - 1];
}

static int jpeg_nv12(GstBuffer* buffer, GstCaps* caps, uint8_t** output, size_t* output_size) {
  GstVideoInfo info;
  if (!gst_video_info_from_caps(&info, caps) ||
      GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_NV12)
    return -1;
  GstVideoFrame frame;
  if (!gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ)) return -1;
  const int width = 640, height = 360;
  const int ystride = (width + 15) & ~15, cstride = (width / 2 + 7) & ~7;
  uint8_t* scratch = malloc((size_t)ystride * 16 + (size_t)cstride * 16);
  int ok = 0;
  if (scratch) {
    struct jpeg_compress_struct jpeg;
    struct jpeg_error_mgr error;
    jpeg.err = jpeg_std_error(&error);
    jpeg_create_compress(&jpeg);
    unsigned char* result = NULL;
    unsigned long result_size = 0;
    jpeg_mem_dest(&jpeg, &result, &result_size);
    jpeg.image_width = width;
    jpeg.image_height = height;
    jpeg.input_components = 3;
    jpeg.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&jpeg);
    jpeg.raw_data_in = TRUE;
    jpeg_set_quality(&jpeg, 80, TRUE);
    int limited = info.colorimetry.range != GST_VIDEO_COLOR_RANGE_0_255;
    const uint8_t* yplane = GST_VIDEO_FRAME_PLANE_DATA(&frame, 0);
    const uint8_t* uvplane = GST_VIDEO_FRAME_PLANE_DATA(&frame, 1);
    int ypitch = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
    int uvpitch = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 1);
    int source_width = GST_VIDEO_INFO_WIDTH(&info), source_height = GST_VIDEO_INFO_HEIGHT(&info);
    jpeg_start_compress(&jpeg, TRUE);
    while (jpeg.next_scanline < jpeg.image_height) {
      JSAMPROW yrows[16], urows[8], vrows[8];
      JSAMPARRAY planes[3] = {yrows, urows, vrows};
      for (int i = 0; i < 16; i++) {
        int row = (int)jpeg.next_scanline + i;
        if (row >= height) row = height - 1;
        yrows[i] = scratch + (size_t)i * ystride;
        scale_row(yrows[i], yplane, ypitch, source_width, source_height, width, height, row,
                  ystride, 1, 0, limited, 16, 219);
      }
      for (int i = 0; i < 8; i++) {
        int row = (int)jpeg.next_scanline / 2 + i;
        if (row >= height / 2) row = height / 2 - 1;
        urows[i] = scratch + (size_t)ystride * 16 + (size_t)i * cstride;
        vrows[i] = scratch + (size_t)ystride * 16 + (size_t)cstride * 8 + (size_t)i * cstride;
        scale_row(urows[i], uvplane, uvpitch, source_width / 2, source_height / 2, width / 2,
                  height / 2, row, cstride, 2, 0, limited, 16, 224);
        scale_row(vrows[i], uvplane, uvpitch, source_width / 2, source_height / 2, width / 2,
                  height / 2, row, cstride, 2, 1, limited, 16, 224);
      }
      if (jpeg_write_raw_data(&jpeg, planes, 16) != 16) break;
    }
    if (jpeg.next_scanline >= jpeg.image_height) {
      jpeg_finish_compress(&jpeg);
      if (result_size > 4 && result_size <= 1024 * 1024 && result[0] == 0xff && result[1] == 0xd8) {
        *output = result;
        *output_size = (size_t)result_size;
        ok = 1;
      }
    }
    if (!ok) free(result);
    jpeg_destroy_compress(&jpeg);
    free(scratch);
  }
  gst_video_frame_unmap(&frame);
  return ok ? 0 : -1;
}

static int snapshot_buffer(const uint8_t* input, size_t size, unsigned expected, int ai,
                           uint8_t** output, size_t* output_size) {
  if (!ai) return -1;
  int input_fd = memfd_create("k2-camera-h264", MFD_CLOEXEC);
  if (input_fd < 0 || transfer(input_fd, (void*)input, size, 1, 10000) ||
      lseek(input_fd, 0, SEEK_SET) < 0) {
    if (input_fd >= 0) close(input_fd);
    return -1;
  }
  const char* decoder = getenv("K2_CAMERA_GST_DECODER");
  if (!decoder || !*decoder) decoder = "v4l2slh264dec";
  if (strcmp(decoder, "v4l2slh264dec") && strcmp(decoder, "avdec_h264")) {
    close(input_fd);
    return -1;
  }
  const char* software_conversion = !strcmp(decoder, "avdec_h264") ? "videoconvert ! " : "";
  char pipeline_text[512];
  snprintf(pipeline_text, sizeof(pipeline_text),
           "fdsrc fd=%d blocksize=65536 ! h264parse ! "
           "video/x-h264,stream-format=byte-stream,alignment=au ! %s ! %s"
           "video/x-raw,format=NV12 ! identity name=gate ! fakesink sync=false",
           input_fd, decoder, software_conversion);
  GError* error = NULL;
  GstElement* pipeline = gst_parse_launch(pipeline_text, &error);
  if (error) g_error_free(error);
  if (!pipeline) {
    close(input_fd);
    return -1;
  }
  GstElement* gate = gst_bin_get_by_name(GST_BIN(pipeline), "gate");
  GstPad* pad = gate ? gst_element_get_static_pad(gate, "src") : NULL;
  GstBus* bus = gst_element_get_bus(pipeline);
  SnapshotFrame snapshot = {.expected = expected};
  int ok = 0;
  if (pad &&
      gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
                        keep_newest, &snapshot, NULL) &&
      gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE) {
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && snapshot.forwarded &&
        snapshot.frames == expected) {
      GstCaps* caps = gst_pad_get_current_caps(pad);
      if (caps) ok = jpeg_nv12(snapshot.latest, caps, output, output_size) == 0;
      if (caps) gst_caps_unref(caps);
    }
    if (message) gst_message_unref(message);
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (snapshot.latest) gst_buffer_unref(snapshot.latest);
  if (bus) gst_object_unref(bus);
  if (pad) gst_object_unref(pad);
  if (gate) gst_object_unref(gate);
  gst_object_unref(pipeline);
  close(input_fd);
  return ok ? 0 : -1;
}

static int server(void) {
  gst_init(NULL, NULL);
  for (;;) {
    uint32_t header[3];
    if (transfer(STDIN_FILENO, header, sizeof(header), 0, 10000)) return 0;
    if (!header[0] || header[0] > 2 * 1024 * 1024 || !header[1] || header[1] > 600 || header[2] > 1)
      return 2;
    uint8_t* input = malloc(header[0]);
    if (!input || transfer(STDIN_FILENO, input, header[0], 0, 10000)) {
      free(input);
      return 2;
    }
    uint8_t* output = NULL;
    size_t output_size = 0;
    int ok = snapshot_buffer(input, header[0], header[1], header[2], &output, &output_size) == 0;
    free(input);
    uint32_t length = ok ? (uint32_t)output_size : 0;
    if (transfer(STDOUT_FILENO, &length, sizeof(length), 1, 10000) ||
        (length && transfer(STDOUT_FILENO, output, length, 1, 10000))) {
      free(output);
      return 2;
    }
    free(output);
  }
}

int main(int argc, char** argv) {
  if (argc == 2 && !strcmp(argv[1], "--server")) return server();
  if (argc != 2 && (argc != 3 || strcmp(argv[2], "ai"))) return 2;
  char* end = NULL;
  unsigned long expected = strtoul(argv[1], &end, 10);
  if (!*argv[1] || *end || !expected || expected > 600) return 2;
  const char* decoder = getenv("K2_CAMERA_GST_DECODER");
  if (!decoder || !*decoder) decoder = "v4l2slh264dec";
  if (strcmp(decoder, "v4l2slh264dec") && strcmp(decoder, "avdec_h264")) return 2;
  gst_init(NULL, NULL);
  char pipeline_text[512];
  const int ai = argc == 3;
  const char* output_path = ai ? "video/x-raw,format=NV12 ! videoscale ! "
                                 "video/x-raw,format=NV12,width=640,height=360 ! "
                               : "videoconvert ! video/x-raw,format=I420 ! ";
  const char* software_conversion = ai && !strcmp(decoder, "avdec_h264") ? "videoconvert ! " : "";
  snprintf(pipeline_text, sizeof(pipeline_text),
           "fdsrc fd=0 blocksize=65536 ! h264parse ! "
           "video/x-h264,stream-format=byte-stream,alignment=au ! %s ! identity name=gate ! "
           "%s%sjpegenc quality=80 ! fdsink fd=1 sync=false",
           decoder, software_conversion, output_path);
  GError* error = NULL;
  GstElement* pipeline = gst_parse_launch(pipeline_text, &error);
  if (error) {
    g_printerr("pipeline: %s\n", error->message);
    g_error_free(error);
    if (pipeline) gst_object_unref(pipeline);
    return 2;
  }
  if (!pipeline) return 2;
  GstElement* gate = gst_bin_get_by_name(GST_BIN(pipeline), "gate");
  GstPad* pad = gate ? gst_element_get_static_pad(gate, "src") : NULL;
  SnapshotFrame snapshot = {.expected = (unsigned)expected};
  if (!pad ||
      !gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
                         keep_newest, &snapshot, NULL)) {
    if (pad) gst_object_unref(pad);
    if (gate) gst_object_unref(gate);
    gst_object_unref(pipeline);
    return 2;
  }
  GstBus* bus = gst_element_get_bus(pipeline);
  int ok = 0;
  if (gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE) {
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
    ok = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && snapshot.forwarded;
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      GError* failure = NULL;
      gst_message_parse_error(message, &failure, NULL);
      g_printerr("stream: %s\n", failure ? failure->message : "unknown error");
      if (failure) g_error_free(failure);
    }
    if (!ok)
      g_printerr("snapshot: decoded %u of %u frames, forwarded=%d\n", snapshot.frames,
                 snapshot.expected, snapshot.forwarded);
    if (message) gst_message_unref(message);
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (snapshot.latest) gst_buffer_unref(snapshot.latest);
  gst_object_unref(bus);
  gst_object_unref(pad);
  gst_object_unref(gate);
  gst_object_unref(pipeline);
  return ok ? 0 : 2;
}

// SPDX-License-Identifier: MIT
#include <errno.h>
#include <gst/gst.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static int snapshot_buffer(const uint8_t* input, size_t size, unsigned expected, int ai,
                           uint8_t** output, size_t* output_size) {
  const char* decoder = getenv("K2_CAMERA_GST_DECODER");
  if (!decoder || !*decoder) decoder = "v4l2slh264dec";
  if (strcmp(decoder, "v4l2slh264dec") && strcmp(decoder, "avdec_h264")) return -1;
  const char* output_path = ai ? "video/x-raw,format=NV12 ! videoscale ! "
                                 "video/x-raw,format=NV12,width=640,height=360 ! "
                               : "videoconvert ! video/x-raw,format=I420 ! ";
  const char* software_conversion = ai && !strcmp(decoder, "avdec_h264") ? "videoconvert ! " : "";
  char pipeline_text[512];
  snprintf(pipeline_text, sizeof(pipeline_text),
           "appsrc name=input format=bytes is-live=false ! h264parse ! "
           "video/x-h264,stream-format=byte-stream,alignment=au ! %s ! identity name=gate ! "
           "%s%sjpegenc quality=80 ! appsink name=output sync=false wait-on-eos=false",
           decoder, software_conversion, output_path);
  GError* error = NULL;
  GstElement* pipeline = gst_parse_launch(pipeline_text, &error);
  if (error) g_error_free(error);
  if (!pipeline) return -1;
  GstElement *src = gst_bin_get_by_name(GST_BIN(pipeline), "input"),
             *sink = gst_bin_get_by_name(GST_BIN(pipeline), "output"),
             *gate = gst_bin_get_by_name(GST_BIN(pipeline), "gate");
  GstPad* pad = gate ? gst_element_get_static_pad(gate, "src") : NULL;
  GstBus* bus = gst_element_get_bus(pipeline);
  SnapshotFrame snapshot = {.expected = expected};
  int ok = 0;
  if (src && sink && pad &&
      gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
                        keep_newest, &snapshot, NULL) &&
      gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE) {
    GstBuffer* buffer = gst_buffer_new_allocate(NULL, size, NULL);
    if (buffer) {
      gst_buffer_fill(buffer, 0, input, size);
      GstFlowReturn flow = GST_FLOW_ERROR;
      g_signal_emit_by_name(src, "push-buffer", buffer, &flow);
      gst_buffer_unref(buffer);
      if (flow == GST_FLOW_OK) {
        g_signal_emit_by_name(src, "end-of-stream", &flow);
        GstMessage* message =
            gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
        if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && snapshot.forwarded &&
            snapshot.frames == expected) {
          GstSample* sample = NULL;
          g_signal_emit_by_name(sink, "try-pull-sample", GST_SECOND, &sample);
          if (sample) {
            GstMapInfo map;
            GstBuffer* image = gst_sample_get_buffer(sample);
            if (image && gst_buffer_map(image, &map, GST_MAP_READ)) {
              if (map.size > 4 && map.data[0] == 0xff && map.data[1] == 0xd8) {
                *output = malloc(map.size);
                if (*output) {
                  memcpy(*output, map.data, map.size);
                  *output_size = map.size;
                  ok = 1;
                }
              }
              gst_buffer_unmap(image, &map);
            }
            gst_sample_unref(sample);
          }
        }
        if (message) gst_message_unref(message);
      }
    }
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (snapshot.latest) gst_buffer_unref(snapshot.latest);
  if (bus) gst_object_unref(bus);
  if (pad) gst_object_unref(pad);
  if (gate) gst_object_unref(gate);
  if (src) gst_object_unref(src);
  if (sink) gst_object_unref(sink);
  gst_object_unref(pipeline);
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

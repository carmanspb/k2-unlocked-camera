// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <gst/gst.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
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

static const char* conversion_path(int mode) {
  if (!mode) return "videoconvert ! video/x-raw,format=I420 ! ";
  return "video/x-raw,format=NV12 ! videoscale method=nearest-neighbour ! "
         "video/x-raw,format=NV12,width=640,height=360 ! ";
}

static void log_pipeline_failure(GstMessage* message, const char* stage, unsigned mode) {
  GError* error = NULL;
  if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR)
    gst_message_parse_error(message, &error, NULL);
  if (error) {
    g_printerr("Camera snapshot GStreamer mode=%u %s: %s: %s\n", mode, stage,
               GST_OBJECT_NAME(GST_MESSAGE_SRC(message)), error->message);
    g_error_free(error);
  } else {
    g_printerr("Camera snapshot GStreamer mode=%u %s\n", mode, stage);
  }
}

// The persistent helper handles one request at a time.
static void log_incomplete_sequence(unsigned mode, const SnapshotFrame* snapshot, int output_fd) {
  static gint64 next_log[4];
  static unsigned suppressed[4];
  gint64 now = g_get_monotonic_time();
  if (now < next_log[mode]) {
    suppressed[mode]++;
    return;
  }
  next_log[mode] = now + 10 * G_USEC_PER_SEC;
  g_printerr(
      "Camera snapshot GStreamer mode=%u decoder emitted incomplete frame sequence: "
      "expected_frames=%u decoded_frames=%u forwarded=%d output_bytes=%" G_GINT64_FORMAT
      " suppressed=%u\n",
      mode, snapshot->expected, snapshot->frames, snapshot->forwarded,
      (gint64)lseek(output_fd, 0, SEEK_END), suppressed[mode]);
  suppressed[mode] = 0;
}

static int snapshot_buffer(const uint8_t* input, size_t size, unsigned expected, int mode,
                           uint8_t** output, size_t* output_size) {
  static GstElement* pipeline;
  static int pipeline_mode = -1;
  int input_fd = memfd_create("k2-camera-h264", MFD_CLOEXEC);
  int output_fd = memfd_create("k2-camera-jpeg", MFD_CLOEXEC);
  if (input_fd < 0 || output_fd < 0 || transfer(input_fd, (void*)input, size, 1, 10000) ||
      lseek(input_fd, 0, SEEK_SET) < 0) {
    if (input_fd >= 0) close(input_fd);
    if (output_fd >= 0) close(output_fd);
    return -1;
  }
  const char* decoder = getenv("K2_CAMERA_GST_DECODER");
  if (!decoder || !*decoder) decoder = "v4l2slh264dec";
  if (strcmp(decoder, "v4l2slh264dec") && strcmp(decoder, "avdec_h264")) {
    close(input_fd);
    close(output_fd);
    return -1;
  }
  const char* output_path = conversion_path(mode);
  const char* software_conversion = mode && !strcmp(decoder, "avdec_h264") ? "videoconvert ! " : "";
  const char* encoder = mode == 2 ? "" : "jpegenc quality=80 ! ";
  char pipeline_text[512];
  snprintf(pipeline_text, sizeof(pipeline_text),
           "fdsrc name=input fd=%d blocksize=65536 ! h264parse ! "
           "video/x-h264,stream-format=byte-stream,alignment=au ! %s ! identity name=gate ! "
           "%s%s%sfdsink name=output fd=%d sync=false",
           input_fd, decoder, software_conversion, output_path, encoder, output_fd);
  if (pipeline && pipeline_mode != mode) {
    gst_object_unref(pipeline);
    pipeline = NULL;
  }
  if (!pipeline) {
    GError* error = NULL;
    pipeline = gst_parse_launch(pipeline_text, &error);
    if (error) {
      g_printerr("Camera snapshot GStreamer mode=%u pipeline creation failed: %s\n", mode,
                 error->message);
      g_error_free(error);
    }
    if (pipeline) pipeline_mode = mode;
  }
  if (!pipeline) {
    close(input_fd);
    close(output_fd);
    return -1;
  }
  GstElement* source = gst_bin_get_by_name(GST_BIN(pipeline), "input");
  GstElement* sink = gst_bin_get_by_name(GST_BIN(pipeline), "output");
  if (!source || !sink) {
    if (source) gst_object_unref(source);
    if (sink) gst_object_unref(sink);
    close(input_fd);
    close(output_fd);
    return -1;
  }
  g_object_set(source, "fd", input_fd, NULL);
  g_object_set(sink, "fd", output_fd, NULL);
  gst_object_unref(source);
  gst_object_unref(sink);
  GstElement* gate = gst_bin_get_by_name(GST_BIN(pipeline), "gate");
  GstPad* pad = gate ? gst_element_get_static_pad(gate, "src") : NULL;
  GstBus* bus = gst_element_get_bus(pipeline);
  SnapshotFrame snapshot = {.expected = expected};
  int ok = 0;
  gulong probe =
      pad ? gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
                              keep_newest, &snapshot, NULL)
          : 0;
  if (probe && gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE) {
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && snapshot.forwarded &&
        snapshot.frames == expected) {
      off_t length = lseek(output_fd, 0, SEEK_END);
      if (length > 4 && length <= 1024 * 1024 && (mode != 2 || length == 640 * 360 * 3 / 2) &&
          lseek(output_fd, 0, SEEK_SET) >= 0) {
        *output = malloc((size_t)length);
        if (*output && !transfer(output_fd, *output, (size_t)length, 0, 10000) &&
            (mode == 2 || ((*output)[0] == 0xff && (*output)[1] == 0xd8))) {
          *output_size = (size_t)length;
          ok = 1;
        }
        if (!ok) {
          free(*output);
          *output = NULL;
        }
      }
    }
    if (!ok) {
      const char* stage = !message ? "decoder timed out"
                          : GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR
                              ? "decoder failed"
                              : "output validation or read failed";
      if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS &&
          (snapshot.frames != expected || !snapshot.forwarded))
        log_incomplete_sequence(mode, &snapshot, output_fd);
      else
        log_pipeline_failure(message, stage, mode);
    }
    if (message) gst_message_unref(message);
  } else {
    log_pipeline_failure(NULL, "pipeline start failed", mode);
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (probe) gst_pad_remove_probe(pad, probe);
  if (snapshot.latest) gst_buffer_unref(snapshot.latest);
  if (bus) gst_object_unref(bus);
  if (pad) gst_object_unref(pad);
  if (gate) gst_object_unref(gate);
  close(input_fd);
  close(output_fd);
  return ok ? 0 : -1;
}

static GstPadProbeReturn skip_unrequested(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  (void)pad;
  if ((GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) && !*(const int*)data)
    return GST_PAD_PROBE_DROP;
  return GST_PAD_PROBE_OK;
}

typedef struct {
  int sent;
  int failed;
} EarlyAI;

static GstPadProbeReturn send_ai_early(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  (void)pad;
  EarlyAI* early = data;
  if (!(GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) || early->sent)
    return GST_PAD_PROBE_OK;
  GstMapInfo map;
  if (!gst_buffer_map(GST_PAD_PROBE_INFO_BUFFER(info), &map, GST_MAP_READ)) {
    early->failed = 1;
    return GST_PAD_PROBE_OK;
  }
  uint32_t length = (uint32_t)map.size;
  if (length != 640 * 360 * 3 / 2 || transfer(STDOUT_FILENO, &length, sizeof(length), 1, 10000) ||
      transfer(STDOUT_FILENO, map.data, map.size, 1, 10000))
    early->failed = 1;
  else
    early->sent = 1;
  gst_buffer_unmap(GST_PAD_PROBE_INFO_BUFFER(info), &map);
  return GST_PAD_PROBE_OK;
}

// The decoder stays in one pipeline for full JPEG and AI NV12 requests. The
// branch probes prevent an unrequested JPEG encode or AI resize.
static int snapshot_shared(const uint8_t* input, size_t size, unsigned expected, int mode,
                           uint8_t** output, size_t* output_size, int* ai_sent) {
  static GstElement* pipeline;
  int ok = 0;
  const char* stage = "input buffer setup failed";
  int input_fd = memfd_create("k2-camera-h264", MFD_CLOEXEC);
  int ai_fd = memfd_create("k2-camera-ai", MFD_CLOEXEC);
  int jpeg_fd = memfd_create("k2-camera-jpeg", MFD_CLOEXEC);
  if (input_fd < 0 || ai_fd < 0 || jpeg_fd < 0 ||
      transfer(input_fd, (void*)input, size, 1, 10000) || lseek(input_fd, 0, SEEK_SET) < 0)
    goto fail;
  stage = "decoder configuration invalid";
  const char* decoder = getenv("K2_CAMERA_GST_DECODER");
  if (!decoder || !*decoder) decoder = "v4l2slh264dec";
  if (strcmp(decoder, "v4l2slh264dec") && strcmp(decoder, "avdec_h264")) goto fail;
  stage = "pipeline creation failed";
  if (!pipeline) {
    char description[1024];
    snprintf(description, sizeof(description),
             "fdsrc name=input fd=%d blocksize=65536 ! h264parse ! "
             "video/x-h264,stream-format=byte-stream,alignment=au ! %s ! %s"
             "video/x-raw,format=NV12 ! identity name=gate ! tee name=split "
             "split. ! queue name=ai_branch ! videoscale method=nearest-neighbour ! "
             "video/x-raw,format=NV12,width=640,height=360 ! "
             "fdsink name=ai_output fd=%d sync=false "
             "split. ! queue name=jpeg_branch ! videoconvert ! "
             "video/x-raw,format=I420 ! jpegenc quality=80 ! "
             "fdsink name=jpeg_output fd=%d sync=false",
             input_fd, decoder, !strcmp(decoder, "avdec_h264") ? "videoconvert ! " : "", ai_fd,
             jpeg_fd);
    GError* error = NULL;
    pipeline = gst_parse_launch(description, &error);
    if (error) {
      g_printerr("Camera snapshot GStreamer mode=%u pipeline creation failed: %s\n", mode,
                 error->message);
      g_error_free(error);
    }
    if (!pipeline) goto fail;
  }
  const char* names[] = {"input", "ai_output", "jpeg_output", "gate", "ai_branch", "jpeg_branch"};
  GstElement* elements[6] = {0};
  GstPad* pads[4] = {0};
  GstBus* bus = NULL;
  GstMessage* message = NULL;
  gulong probes[4] = {0};
  SnapshotFrame snapshot = {.expected = expected};
  EarlyAI early = {0};
  int ai_enabled = mode == 2 || mode == 3;
  int jpeg_enabled = mode == 0 || mode == 3;
  stage = "pipeline wiring failed";
  for (unsigned i = 0; i < 6; i++) {
    elements[i] = gst_bin_get_by_name(GST_BIN(pipeline), names[i]);
    if (!elements[i]) goto cleanup;
  }
  g_object_set(elements[0], "fd", input_fd, NULL);
  g_object_set(elements[1], "fd", ai_fd, NULL);
  g_object_set(elements[2], "fd", jpeg_fd, NULL);
  pads[0] = gst_element_get_static_pad(elements[3], "src");
  pads[1] = gst_element_get_static_pad(elements[4], "src");
  pads[2] = gst_element_get_static_pad(elements[5], "src");
  if (mode == 3) pads[3] = gst_element_get_static_pad(elements[1], "sink");
  if (!pads[0] || !pads[1] || !pads[2] || (mode == 3 && !pads[3])) goto cleanup;
  probes[0] =
      gst_pad_add_probe(pads[0], GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
                        keep_newest, &snapshot, NULL);
  probes[1] =
      gst_pad_add_probe(pads[1], GST_PAD_PROBE_TYPE_BUFFER, skip_unrequested, &ai_enabled, NULL);
  probes[2] =
      gst_pad_add_probe(pads[2], GST_PAD_PROBE_TYPE_BUFFER, skip_unrequested, &jpeg_enabled, NULL);
  if (mode == 3)
    probes[3] = gst_pad_add_probe(pads[3], GST_PAD_PROBE_TYPE_BUFFER, send_ai_early, &early, NULL);
  if (!probes[0] || !probes[1] || !probes[2] || (mode == 3 && !probes[3])) goto cleanup;
  bus = gst_element_get_bus(pipeline);
  stage = "pipeline start failed";
  if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) goto cleanup;
  message = gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
  if (!message || GST_MESSAGE_TYPE(message) != GST_MESSAGE_EOS || !snapshot.forwarded ||
      snapshot.frames != expected) {
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
      log_incomplete_sequence(mode, &snapshot, mode == 2 || mode == 3 ? ai_fd : jpeg_fd);
      stage = NULL;
    } else {
      stage = message ? "decoder failed" : "decoder timed out";
    }
    goto cleanup;
  }
  stage = "output validation or read failed";
  off_t ai_size = lseek(ai_fd, 0, SEEK_END);
  off_t jpeg_size = lseek(jpeg_fd, 0, SEEK_END);
  if ((ai_enabled && ai_size != 640 * 360 * 3 / 2) || (!ai_enabled && ai_size != 0) ||
      (jpeg_enabled && (jpeg_size <= 4 || jpeg_size > 1024 * 1024)) ||
      (!jpeg_enabled && jpeg_size != 0) || (mode == 3 && (!early.sent || early.failed)))
    goto cleanup;
  size_t result_size = (size_t)(mode == 2 ? ai_size : jpeg_size);
  *output = malloc(result_size);
  if (!*output) goto cleanup;
  *output_size = result_size;
  {
    int fd = mode == 2 ? ai_fd : jpeg_fd;
    lseek(fd, 0, SEEK_SET);
    if (transfer(fd, *output, result_size, 0, 10000)) goto cleanup;
    ok = mode == 2 || ((*output)[0] == 0xff && (*output)[1] == 0xd8);
  }
cleanup:
  if (ai_sent) *ai_sent = early.sent;
  if (!ok && stage) {
    log_pipeline_failure(message, stage, mode);
    stage = NULL;
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (message) gst_message_unref(message);
  if (bus) gst_object_unref(bus);
  for (unsigned i = 0; i < 4; i++) {
    if (pads[i] && probes[i]) gst_pad_remove_probe(pads[i], probes[i]);
    if (pads[i]) gst_object_unref(pads[i]);
  }
  if (snapshot.latest) gst_buffer_unref(snapshot.latest);
  for (unsigned i = 0; i < 6; i++)
    if (elements[i]) gst_object_unref(elements[i]);
  if (!ok) {
    free(*output);
    *output = NULL;
    *output_size = 0;
  }
fail:
  if (!ok && stage) log_pipeline_failure(NULL, stage, mode);
  if (input_fd >= 0) close(input_fd);
  if (ai_fd >= 0) close(ai_fd);
  if (jpeg_fd >= 0) close(jpeg_fd);
  return ok ? 0 : -1;
}

static int server(void) {
  gst_init(NULL, NULL);
  for (;;) {
    uint32_t header[3];
    if (transfer(STDIN_FILENO, header, sizeof(header), 0, 10000)) return 0;
    if (!header[0] || header[0] > 2 * 1024 * 1024 || !header[1] || header[1] > 600 || header[2] > 3)
      return 2;
    uint8_t* input = malloc(header[0]);
    if (!input || transfer(STDIN_FILENO, input, header[0], 0, 10000)) {
      free(input);
      return 2;
    }
    uint8_t* output = NULL;
    size_t output_size = 0;
    int early_sent = 0;
    int ok =
        (header[2] == 1 ? snapshot_buffer(input, header[0], header[1], 1, &output, &output_size)
                        : snapshot_shared(input, header[0], header[1], header[2], &output,
                                          &output_size, &early_sent)) == 0;
    free(input);
    if (header[2] == 3 && !early_sent) {
      uint32_t missing = 0;
      if (transfer(STDOUT_FILENO, &missing, sizeof(missing), 1, 10000)) return 2;
    }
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
  if (argc != 2 && (argc != 3 || (strcmp(argv[2], "ai") && strcmp(argv[2], "nv12")))) return 2;
  char* end = NULL;
  unsigned long expected = strtoul(argv[1], &end, 10);
  if (!*argv[1] || *end || !expected || expected > 600) return 2;
  const char* decoder = getenv("K2_CAMERA_GST_DECODER");
  if (!decoder || !*decoder) decoder = "v4l2slh264dec";
  if (strcmp(decoder, "v4l2slh264dec") && strcmp(decoder, "avdec_h264")) return 2;
  gst_init(NULL, NULL);
  char pipeline_text[512];
  const int mode = argc == 3 ? (!strcmp(argv[2], "nv12") ? 2 : 1) : 0;
  const char* output_path = conversion_path(mode);
  const char* software_conversion = mode && !strcmp(decoder, "avdec_h264") ? "videoconvert ! " : "";
  const char* encoder = mode == 2 ? "" : "jpegenc quality=80 ! ";
  snprintf(pipeline_text, sizeof(pipeline_text),
           "fdsrc fd=0 blocksize=65536 ! h264parse ! "
           "video/x-h264,stream-format=byte-stream,alignment=au ! %s ! identity name=gate ! "
           "%s%s%sfdsink fd=1 sync=false",
           decoder, software_conversion, output_path, encoder);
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

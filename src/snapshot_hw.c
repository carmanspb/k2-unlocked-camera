// SPDX-License-Identifier: GPL-3.0-only
#include <gst/gst.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int main(int argc, char** argv) {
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

# Camera service boundaries

This component owns capture, streaming, snapshots and camera lifecycle for the Creality K2 family. It forwards camera-provided H.264 to reduce CPU use.

One on-demand capture source serves up to three consumers through browser WebRTC and local RTSP. HTTP and WebSocket signaling support go2rtc camera clients in Fluidd and Mainsail. Snapshot requests decode a fresh frame for previews and Print Watch. Device, resolution, and frame rate are configurable. Packaged profiles use 1080p for K2 Plus and 720p for K2 Pro, both at 15 FPS.

libpeer owns DTLS-SRTP and RTP packetization. Configured bridge sessions use libjuice for active ICE, STUN discovery and UDP TURN; legacy browser sessions retain the passive LAN path. A serialized transport loop shares capture frames, polls the camera and peer sockets, and releases inactive sessions. CivetWeb handles HTTP/WebSocket connections. Snapshot decoding runs outside that loop. Live video has no software encoding or per-packet heap allocation.

## Source and consumer lifecycle

The capture loop in [`src/service.c`](../../src/service.c) opens the source
while a connected WebRTC viewer, playing RTSP viewer, snapshot job, or local
keyframe request needs frames. [`src/source.c`](../../src/source.c) reads H.264
from V4L2 or a file fixture. [`src/h264_cache.c`](../../src/h264_cache.c) keeps
an H.264 group beginning at an instantaneous decoder refresh (IDR) frame with
the sequence and picture parameter sets. New WebRTC viewers wait for an IDR
before receiving video. The capture loop closes the source when demand ends.

## Snapshot pipeline

The service waits for a new H.264 group and passes it to a persistent GStreamer helper. The helper uses `v4l2slh264dec` on the supported platform media runtime, selects the last decoded frame, and exposes full-resolution NV12 to two output branches. The full-resolution branch converts to I420 and encodes JPEG; the AI branch scales the full view to 640 × 360 NV12. Branches without a requester are inactive. When full JPEG and AI requests are both pending for the same newly captured group, they share one decode. The helper sends the AI frame before JPEG encoding finishes. It exits after ten seconds idle.

Regular JPEG requests can queue one deep behind an active regular request so both snapshot slots are not occupied by JPEG work. Snapshot requests do not reserve media viewer slots. The JPEG routes can fall back to the software helper (libavcodec with libjpeg-turbo) or the FFmpeg executable. The NV12 route requires the GStreamer helper. See the [snapshot API](../api/http.md#snapshot) for byte layout, time limits, and error behavior.

## Local keyframe capture

If `K2_CAMERA_KEYFRAME_SOCKET` is set, the service listens on a Unix stream
socket. A recorder connects once per selected layer. The socket thread wakes
the capture loop and waits for a fresh IDR with parameter sets. The capture
loop copies the access unit under the capture mutex, and the socket thread
writes it after releasing the mutex. Each connection receives one
length-prefixed H.264 access unit. The service handles connections serially
and clears pending capture demand when the wait ends. This path uses the
encoded source directly and consumes neither a snapshot worker nor a viewer
slot. See the [local timelapse input contract](../api/README.md#local-timelapse-input)
for the wire format and the [K2 Timelapse developer guide](https://github.com/carmanspb/k2-unlocked-platform-services/blob/develop/docs/k2-timelapse.md)
for sample selection, MP4 finalization, and recorder integration testing.

## Component ownership

The camera service owns every viewer's WebRTC media session, including Creality viewers. The Creality bridge translates LAN and cloud signaling into the [local session API](../api/websocket.md); it does not receive or forward video packets. Direct Fluidd and Mainsail sessions work independently of the bridge. The bridge owns registration and account files. Firmware installation and boot integration belong to K2 Unlocked. See [service configuration](../configuration.md) for the camera-side contract.

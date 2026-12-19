# Running the camera service

Build the service with the [developer guide](development/README.md). Copy a [configuration template](../examples/) to `local/camera.cfg`, select a native H.264 mode, and start:

```sh
./build/release/k2-camera -c local/camera.cfg
```

Defaults are 1080p / 15 FPS and three viewers. See [configuration](configuration.md) for every field and the LAN template.

## Camera URLs

These URLs assume the client and service run on the same host. From another device, replace `localhost` with the service host's current LAN address.

On a K2 Unlocked printer, the camera listens on loopback and nginx exposes it under `/webcam/`. Print Watch uses `http://<printer-ip>/webcam/api/ai/frame.nv12?src=chamber`; other JPEG consumers can use `/webcam/api/ai/frame.jpeg?src=chamber`. The unprefixed `/api/` path belongs to Moonraker.

| Consumer | URL |
| --- | --- |
| Live player / Fluidd or Mainsail stream | `http://localhost:1984/stream.html?src=chamber` |
| Full-resolution JPEG snapshot | `http://localhost:1984/api/frame.jpeg?src=chamber` |
| 640×360 JPEG for AI | `http://localhost:1984/api/ai/frame.jpeg?src=chamber` |
| 640×360 NV12 for Print Watch | `http://localhost:1984/api/ai/frame.nv12?src=chamber` |
| Service status | `http://localhost:1984/api/status` |
| Optional RTSP over TCP | `rtsp://localhost:8554/chamber` |

In Fluidd or Mainsail, select **WebRTC (go2rtc)** and use the stream and snapshot URLs above. Those clients negotiate through `/api/ws?src=chamber`. Camera entries belong to Moonraker/interface configuration; this service does not modify them.

The service exposes one stream, `chamber`. The service opens one shared capture on demand for live viewers, snapshots,
and keyframe requests, and releases the device when demand ends. Snapshots wait for a fresh captured frame and decode its H.264 group outside the live transport loop. The persistent GStreamer helper selects the last decoded full-resolution NV12 frame. It resizes that frame for the NV12 AI route, encodes a full-resolution JPEG for the regular snapshot route, or produces both when both requests are pending for the same capture. The AI frame is returned before JPEG encoding finishes. Unused output branches remain inactive, and the helper exits after ten seconds without work. JPEG routes can fall back to the libavcodec/libjpeg-turbo helper and then FFmpeg; the NV12 route requires GStreamer. Hardware decoding needs a platform media runtime with `v4l2slh264dec`. See [snapshot pipeline design](development/architecture.md#snapshot-pipeline) for branch behavior and queueing.

The AI snapshot route returns a newly captured full camera view at 640×360, preserving the moving bed in both K2 Plus and K2 Pro views.

The Creality Bridge uses the [WebSocket session API](api/websocket.md), while the camera service sends the media. Direct interface viewers work independently of the bridge. RTSP remains available for other consumers.

## K2 Timelapse

[K2 Timelapse](https://github.com/carmanspb/k2-unlocked-platform-services/blob/develop/docs/k2-timelapse.md) requests a fresh H.264 keyframe for each selected
sample through the [local Unix socket](api/README.md#local-timelapse-input).
The recorder stores the samples and packages them into an MP4 after the
print completes.

## Player

The built-in player below uses a generated test pattern.

![Native player with generated video](images/player-preview.png)

## Runtime checks

`GET /api/status` reports configured dimensions/rate, reserved viewers, the configured viewer limit and whether capture is active. A reserved viewer with inactive capture can be a session still negotiating. Use the [API reference](api/README.md) for field definitions, session state and failure codes.

Service installation, firmware startup and release deployment belong to the distribution. Configuration changes require a service restart.

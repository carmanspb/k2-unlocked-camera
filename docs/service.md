# Running the camera service

Build the service with the [developer guide](development/README.md). Copy a [configuration template](../examples/) to `local/camera.json`, select a native H.264 mode, and start:

```sh
./build/release/k2-camera -c local/camera.json
```

Defaults are 1080p / 15 FPS and four viewers. See [configuration](configuration.md) for every field and the LAN template.

## Camera URLs

These URLs assume the client and service run on the same host. From another device, replace `localhost` with the service host's current LAN address.

| Consumer | URL |
| --- | --- |
| Live player / Fluidd or Mainsail stream | `http://localhost:1984/stream.html?src=chamber` |
| JPEG snapshot / timelapse | `http://localhost:1984/api/frame.jpeg?src=chamber` |
| 640×360 JPEG for AI | `http://localhost:1984/api/ai/frame.jpeg?src=chamber` |
| Service status | `http://localhost:1984/api/status` |
| Optional RTSP over TCP | `rtsp://localhost:8554/chamber` |

In Fluidd or Mainsail, select **WebRTC (go2rtc)** and use the stream and snapshot URLs above. Those clients negotiate through `/api/ws?src=chamber`. Camera entries belong to Moonraker/interface configuration; this service does not modify them.

The service exposes one stream, `chamber`. One capture and encoded source serve all viewers. Snapshots wait for a fresh captured frame and decode its H.264 group on request, with two bounded workers outside the live transport loop. The snapshot helper decodes H.264 with libavcodec, expands limited-range YUV when needed, and feeds YUV planes to libjpeg-turbo without RGB conversion. The service falls back to the FFmpeg executable if the helper is unavailable or fails. Snapshots are suitable for layer-triggered timelapses; JPEG output is not reused between requests.

The AI snapshot route returns the full camera view at 640×360. It decodes the latest H.264 keyframe, up to three seconds old, and downsamples YUV directly before JPEG encoding. This preserves the moving bed in both K2 Plus and K2 Pro views while reducing decode work per request. The response reports the selected frame's age in `X-Camera-Frame-Age-Ms`; the full-size snapshot route still waits for a fresh frame.

The Creality Bridge uses the [WebSocket session API](api/websocket.md), while the camera service sends the media. Direct interface viewers work independently of the bridge. RTSP remains available for other consumers.

## Player

The built-in player below uses a generated test pattern.

![Native player with generated video](images/player-preview.png)

## Runtime checks

`GET /api/status` reports configured dimensions/rate, reserved viewers and whether capture is active. A reserved viewer with inactive capture can be a session still negotiating. Use the [API reference](api/README.md) for field definitions, session state and failure codes.

Service installation, firmware startup and release deployment belong to the distribution. Configuration changes require a service restart.

# Running the native camera service

Build `k2-camera` using the [developer guide](development.md). Copy [camera.example.json](camera.example.json) to `camera.local.json`, select the camera's native H.264 mode, and run:

```sh
./build-host/k2-camera -c camera.local.json
```

Defaults are 1080p / 15 FPS and four viewers. The driver must accept the configured format and rate; the service does not add a software encoder. Configuration files reject unknown fields and invalid numeric values. Keep local addresses and device identifiers out of Git.

`listen` selects the HTTP bind address. For LAN viewing, set it to the service host's IPv4 address and set `ice_address` to the same reachable address. `ice_port` starts a range of four UDP ports for WebRTC sessions, 8555–8558 by default. `rtsp_listen` defaults to loopback; an empty value disables RTSP. `ffmpeg` names the executable used for snapshots.

## Camera URLs

Use these localhost examples when the client runs on the camera-service host. Replace `localhost` with that host's address for another machine.

| Consumer | URL |
| --- | --- |
| Browser player / Fluidd or Mainsail go2rtc stream URL | `http://localhost:1984/stream.html?src=chamber` |
| JPEG snapshot / timelapse | `http://localhost:1984/api/frame.jpeg?src=chamber` |
| Optional RTSP consumer, TCP transport | `rtsp://localhost:8554/chamber` |
| Service status | `http://localhost:1984/api/status` |

Select **WebRTC (go2rtc)** in Fluidd or Mainsail. Their clients use `/api/ws?src=chamber`; the native service supports browser offers and trickled-candidate messages. It exposes one stream named `chamber`. Camera entries are managed through Moonraker/interface configuration; this service does not modify them.

Capture opens on demand and closes after the last viewer or snapshot request finishes. Snapshots wait for a newly captured frame and decode the required H.264 group only when requested. JPEG images are not reused between requests. Snapshot decoding runs outside the live transport loop, with two bounded concurrent workers.

## Player preview

The built-in player below uses a generated test pattern, not camera imagery.

![Native player with generated video](player-preview.png)

## Developer API

The Creality bridge uses the [local session API](bridge-api.md). RTSP remains available for other consumers.

- `GET /api/capabilities` reports the session API version, SDP roles and transport capabilities.
- `GET /api/streams` reports producers and consumers; `GET /api/status` includes implementation, build revision, capture dimensions, frame counter and active viewer count.
- `POST /api/webrtc?src=chamber` accepts an SDP offer as `application/sdp` and returns a `201` SDP answer with a session `Location`. Send `DELETE` to that location to release it. Inactive sessions also expire through ICE consent checks.
- `/api/ws?src=chamber` accepts go2rtc-style JSON `webrtc/offer` and `webrtc/candidate` messages and returns `webrtc/answer`. Closing the socket releases its viewer. Bridge clients can configure per-session STUN/TURN and receive gathered candidates; see the session API contract. Authenticated ICE requests establish peer-reflexive endpoints, including browsers using mDNS candidates.
- RTSP supports OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER and TEARDOWN with interleaved RTP over TCP.

The viewer limit is shared by WebRTC and playing RTSP sessions. Extra HTTP WebRTC requests receive `503`; excess RTSP PLAY requests receive `453`. Slow RTSP readers are disconnected when their bounded output queue fills.

Service installation and firmware startup remain the distribution's responsibility. This repository does not modify stock startup, registration or printer configuration.

# Camera API

Base origin: `http://localhost:1984`. Replace it with the configured HTTP origin for another host. The stream name is `chamber`; omitting `src` selects it. A different `src` returns `404` or refuses a WebSocket connection.

| Interface | Contract |
| --- | --- |
| HTTP status, capabilities, snapshots and SDP sessions | [HTTP API](http.md) |
| Browser and bridge signaling, ICE configuration and lifecycle | [WebSocket API](websocket.md) |
| Optional RTP interleaving over TCP | [RTSP](rtsp.md) |

## Ownership

The camera service owns capture, snapshots and each viewer's WebRTC media session. The Creality Bridge translates Creality signaling and keeps the Cloud authorization token. It passes SDP, candidates and temporary ICE-server settings to the camera; video packets do not pass through the bridge.

All viewers share the configured capture profile and encoded source. Each WebRTC viewer has its own ICE state and SRTP keys. The shared limit includes pending WebRTC reservations and playing RTSP consumers; snapshot jobs are bounded separately.

## Compatibility

The service answers H.264 SDP offers using packetization mode 1. It rejects unsupported media sections in the answer and supplies no audio or data channel. Existing go2rtc-style clients can omit ICE configuration and use the passive LAN path. Configured WebSocket sessions support full IPv4 ICE, STUN and UDP TURN. HTTP SDP sessions do not provide the WebSocket ICE-configuration/trickle interface.

Use capability discovery rather than assuming a transport feature from the build revision. Service-generated offers and TURN over TCP/TLS are not supported. See [configuration](../configuration.md) for listener exposure and port settings.

### Local timelapse input

OpenRC sets `K2_CAMERA_KEYFRAME_SOCKET` to
`/run/k2-unlocked/camera/keyframe.sock` (camera owner, moonraker group).
A local stream connection requests the next IDR access unit, including SPS
and PPS. Read a four-byte big-endian length followed by exactly that many
Annex B bytes, at most 2 MiB. Discard incomplete reads. The server waits up
to five seconds for a fresh IDR, then closes. It never starts a decoder or
reserves a viewer. Unset the variable to disable this optional listener.

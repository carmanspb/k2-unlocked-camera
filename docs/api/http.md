# HTTP API

See the [API overview](README.md) for origin, stream selection and ownership. HTTP responses set `Cache-Control: no-store`. CORS permits any origin, advertises GET/POST/DELETE/OPTIONS and exposes the `Location` header. Error bodies are plain text; JSON is used by the read-only status/capability endpoints.

## Endpoints

| Method / path | Success | Result |
| --- | --- | --- |
| `GET /`, `/stream.html`, `/webrtc.html` | `200 text/html` | Built-in WebRTC player. Canonical client URL: `/stream.html?src=chamber`. |
| `GET /api/capabilities` | `200 application/json` | Versioned feature discovery. |
| `GET /api/status` | `200 application/json` | Build, configured profile and current capture/viewer counters. |
| `GET /api/streams` | `200 application/json` | Source and consumer counts grouped by stream. |
| `GET /api/frame.jpeg?src=chamber` | `200 image/jpeg` | Fresh snapshot. |
| `GET /api/ai/frame.jpeg?src=chamber` | `200 image/jpeg` | Fresh full-frame snapshot resized to 640×360 for AI consumers. |
| `GET /api/ai/frame.nv12?src=chamber` | `200 application/octet-stream` | Fresh 640×360 NV12 frame for local AI consumers. |
| `POST /api/webrtc?src=chamber` | `201 application/sdp` | SDP answer and session `Location`. |
| `DELETE /api/webrtc/<id>` | `204` | Release an HTTP-created session. |
| `OPTIONS <path>` | `204` | CORS preflight response. |

Unknown GET paths return `404`; unsupported non-GET methods/routes return `405`. An unknown stream returns `404` before normal route handling. Responses to requests rejected by the HTTP parser may differ from application responses.

## Capabilities

| Field | Type / value |
| --- | --- |
| `version` | Integer, `1` |
| `stream` | String, `chamber` |
| `signaling` | String, `/api/ws` |
| `offerer`, `answerer` | Boolean, `false` / `true` |
| `codec`, `packetization_mode` | String `H264`, integer `1` |
| `ice` | String, `passive-or-full-ipv4` |
| `local_candidates` | String, `host-srflx-relay` |
| `local_turn`, `turn_udp`, `turn_tcp` | Boolean, `true` / `true` / `false` |
| `ice_config_version` | Integer, `1`; identifies the WebSocket ICE-configuration contract |
| `session_lifetime` | String, `websocket`; describes WebSocket-created sessions |

Feature support does not mean a relay is configured or selected. Supply session settings and inspect the selected candidate types through the [WebSocket API](websocket.md).

## Status

| Field | Type | Meaning |
| --- | --- | --- |
| `implementation` | String | `native` |
| `revision` | String | Build revision; development builds can carry a dirty suffix. |
| `srtp_backend` | String | `openssl` or `portable` |
| `viewers` | Integer | Reserved WebRTC sessions plus playing RTSP consumers. |
| `max_viewers` | Integer | Configured shared viewer limit. Snapshot requests use separate workers. |
| `total_max_viewers` | Integer | Configured shared viewer limit plus one slot for each active Creality service. |
| `available_viewers` | Integer | Free slots across the shared and dedicated pools. |
| `viewer_slots` | Object | Breakdown for `regular`, `creality_cloud`, and `creality_print`. Each entry reports `viewers`, `in_use`, `max_viewers`, and `available`. |
| `capture_active` | Boolean | Whether the shared source is open. |
| `frames` | Integer | Captured frame counter for this process lifetime; resets on restart. |
| `width`, `height`, `fps` | Integer | Configured capture dimensions and frame rate. |

In the breakdown, `viewers` counts viewers by source and `in_use` counts occupied slots in that pool. A Creality viewer beyond its dedicated slot uses a shared slot, so it counts as a Creality viewer and increases `regular.in_use`. A disabled Creality service has zero dedicated slots and zero dedicated availability.

A viewer count above zero does not prove ICE, DTLS or decoding completed. The source opens for connected consumers and snapshot work.

`/api/streams` returns `{"chamber":{"producers":[],"consumers":[]}}`. Active capture adds one producer with `type:"native-h264"`; each consumer is represented by an empty object. These arrays report counts, not session handles.

## Snapshot

Each request waits for a newly captured frame. The persistent hardware helper decodes the required H.264 group once to full-resolution NV12. It activates only the requested output branches: full-resolution JPEG, 640×360 NV12, or both when those requests share a captured group. In the paired case it sends the AI frame as soon as scaling finishes, while JPEG encoding continues. The helper exits after ten seconds idle. The native software helper and then FFmpeg provide JPEG fallbacks. A regular JPEG request can wait behind one active regular request for up to three seconds; a second queued regular request receives `503`. This leaves capacity for AI requests. Capture wait and decoder execution each have a bounded ten-second deadline.

The AI route waits for a newly captured frame, like the full-resolution route. It resizes the decoded full view to 640×360 before JPEG encoding, with no crop. It supports 1920×1080 K2 Plus and 1280×720 K2 Pro input; other configured dimensions are also resized to 640×360.

The NV12 route uses the same fresh-frame selection and resize, then returns 345,600 bytes: a 640×360 Y plane followed by an interleaved UV plane with 4:2:0 subsampling. It requires the native GStreamer snapshot helper and returns `503` if that helper is unavailable. The JPEG routes retain their software fallback.

`503` means workers are occupied, capture is unavailable or snapshot decoding failed. Snapshot requests do not reserve viewer slots.

## HTTP SDP session

Send the viewer's offer as an `application/sdp` body with a known positive `Content-Length`, up to 32768 bytes. A complete offer with reachable candidates is needed; this endpoint has no PATCH/trickle or ICE-server configuration operation.

The `201` body is the SDP answer. It uses the same passive local host candidate selection as the [WebSocket API](websocket.md). Its `Location` is `/api/webrtc/<id>`; retain it and DELETE it when the viewer leaves. IDs are process-local, not persistent identifiers.

| Status | Meaning |
| --- | --- |
| `400` | Missing/oversized/invalid SDP body or unsupported offer. |
| `503` | Viewer limit reached or resources unavailable. |
| `204` from DELETE | Valid numeric ID handled; an unknown ID is an idempotent no-op. |
| `400` from DELETE | Invalid numeric session ID. |

DELETE applies only to HTTP sessions; it does not close a WebSocket-owned session. Pending HTTP negotiation expires after 20 seconds. Connected sessions also depend on ICE consent. Close a WebSocket session through its own connection instead.

# Bridge session API

The camera service owns capture, H.264 passthrough, snapshots, ICE, DTLS-SRTP and media delivery. The Creality bridge translates Creality signaling envelopes and owns its authenticated cloud connection. Media packets travel between the camera service and the viewer, without passing through the bridge process.

One capture and encoded source serve viewers using the same configured profile. Each WebRTC viewer has a separate transport and encryption context. Direct Fluidd and Mainsail connections remain independent of the bridge. The shared limit is four viewers, including playing RTSP consumers. K2 defaults are 1080p / 15 FPS; select a native camera mode for local development.

## Discover capabilities

Request `GET http://localhost:1984/api/capabilities` before opening sessions. Version 1 reports:

| Field | Meaning |
| --- | --- |
| `signaling` | WebSocket path `/api/ws` |
| `answerer` / `offerer` | The viewer supplies the offer; the service supplies the answer |
| `codec` / `packetization_mode` | H264 with packetization mode 1 |
| `ice` | `passive-ipv4`: the viewer initiates authenticated ICE checks and nomination |
| `local_candidates` | `host`: the answer contains the service's configured IPv4 candidate |
| `local_turn` | `false`: the service does not allocate a local TURN relay |
| `session_lifetime` | `websocket`: signaling connection closure releases the media session |

The bridge must respect these capabilities. A client requiring the service to create an offer or allocate a relay needs an extended transport implementation. A viewer's relay candidate does not establish that the service can allocate its own relay. Client-side relay connectivity and cloud signaling belong in the integration test matrix.

## Open and negotiate

Open one `ws://localhost:1984/api/ws?src=chamber` connection per remote viewer. These examples assume the HTTP listener accepts localhost; otherwise use the configured service address. Use the endpoint only on the configured trusted network; version 1 has no authentication layer.

Messages are JSON objects with exactly one `type` and one `value` field. Control and incoming SDP/candidate values are strings. Request identity before sending an offer:

```json
{"type":"webrtc/session","value":""}
```

The response is:

```json
{"type":"webrtc/session","value":{"version":1,"id":1,"state":"new"}}
```

The numeric ID identifies this connection for diagnostics. It is not a credential or a persistent identifier. Forward the viewer's SDP offer:

```json
{"type":"webrtc/offer","value":"<SDP_OFFER>"}
```

The service returns `webrtc/answer` with the SDP string in `value`. Translate that answer into the client's signaling envelope without rebuilding its SDP. One offer is accepted per connection; open a new connection for a replacement session or ICE restart. Unsupported offers return an `error` message and close the session.

Forward trickled viewer candidates using `webrtc/candidate`, with the candidate string in `value`. An empty string marks the end of candidates. Candidates are bounded and checked for UDP component 1 syntax; the endpoint is selected from authenticated inbound ICE nomination, rather than an untrusted candidate address. The SDP answer already includes the local candidate. The service does not emit a separate candidate-gathering stream.

Request `webrtc/session` again to read current transport state. No status polling is needed to keep media alive. A connected session uses ICE consent checks; pending negotiation expires after 20 seconds.

## Close and recover

Send `{"type":"webrtc/close","value":""}` or close the WebSocket to release that viewer. Other viewers continue using their existing capture and transports. A bridge restart closes its signaling connections and releases those sessions; reconnecting viewers negotiate new sessions. Network loss is bounded by connection and ICE timeouts.

The bridge should close its camera connection when the remote viewer disconnects or Creality signaling cancels a session. Keep one connection per viewer, not one connection per bridge process. Do not use RTSP as the bridge's camera input.

## Verification

Run the generated-video suite from the [developer guide](development.md). Its `--bridge` browser mode exercises session identity/state, direct and bridge-controlled viewers sharing one producer, explicit close, signaling loss with the remote peer still open, and replacement sessions while other viewers continue decoding. These are camera API checks; actual desktop and cloud clients establish Creality interoperability during integration.

For performance comparisons, hold profile and viewer counts constant, record idle and one/four-viewer camera CPU, and keep profiling disabled. Integration measurements also record bridge CPU and the combined total for direct, Creality LAN and cloud viewers.

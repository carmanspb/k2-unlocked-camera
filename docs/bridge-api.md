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
| `ice` | `passive-or-full-ipv4`: legacy LAN negotiation or configured full ICE |
| `local_candidates` | `host-srflx-relay`: available candidate types |
| `local_turn` / `turn_udp` | UDP TURN allocation and media delivery are supported |
| `turn_tcp` | `false`: TURN over TCP/TLS is not supported |
| `ice_config_version` | `1`: per-session ICE configuration is accepted |
| `session_lifetime` | `websocket`: closing signaling releases the media session |

Clients that omit ICE configuration retain the existing passive LAN path. Configured sessions use libjuice for active checks, candidate gathering, TURN permissions, relayed delivery and renewal. libpeer continues to own DTLS-SRTP and RTP; there is no second video pipeline.

## Open and negotiate

Open one `ws://localhost:1984/api/ws?src=chamber` connection per remote viewer. These examples assume the HTTP listener accepts localhost; otherwise use the configured service address. Use the endpoint only on the configured trusted network; version 1 has no authentication layer.

Messages are JSON objects with exactly one `type` and one `value` field. SDP, candidate and control values are strings; ICE configuration uses an object. Request identity before sending an offer:

```json
{"type":"webrtc/session","value":""}
```

The response is:

```json
{"type":"webrtc/session","value":{"version":1,"id":1,"state":"new"}}
```

Before sending the offer, configure full ICE with the server settings supplied by Creality. Keep the Cloud authorization token in the bridge:

```json
{"type":"webrtc/config","value":{"iceServers":[{"urls":"stun:stun.example.invalid:3478"},{"urls":"turn:turn.example.invalid:3478?transport=udp","username":"<TEMPORARY_USERNAME>","credential":"<TEMPORARY_CREDENTIAL>"}],"iceTransportPolicy":"all"}}
```

The camera acknowledges `webrtc/config` with `value:{"version":1}`. An empty `iceServers` array enables active ICE without a discovery/relay server. `iceTransportPolicy` defaults to `all`; `relay` requires a TURN server and prohibits direct fallback. Configure once per connection, before the offer.

Server entries accept `urls` as a string or array, plus optional `username`, `credential` and `credentialType:"password"`. The API accepts up to eight entries, four UDP TURN URLs, 512-byte credentials and IPv4/DNS server addresses. Mixed TCP/TLS URLs are skipped when supported UDP URLs remain; a nonempty list with no supported URL is rejected. Use fresh credentials for replacement sessions. Configuration is session-local and is not saved to disk. Input buffers are cleared after processing; credentials and SDP are excluded from diagnostics.

The numeric ID identifies this connection for diagnostics. It is not a credential or a persistent identifier. Forward the viewer's SDP offer:

```json
{"type":"webrtc/offer","value":"<SDP_OFFER>"}
```

The service returns `webrtc/answer` with the SDP string in `value`. Translate that answer into the client's signaling envelope without rebuilding its SDP. One offer is accepted per connection; open a new connection for a replacement session or ICE restart. Unsupported offers return an `error` message and close the session.

Forward trickled viewer candidates using `webrtc/candidate`, with the candidate string in `value`. An empty string marks the end of candidates. Candidates are bounded and checked for UDP component 1 syntax. Configured sessions pass supported candidates to the ICE engine; early candidates are bounded and retained until the offer is applied. The answer includes the initial host candidate unless relay-only policy is selected. Additional `webrtc/candidate` messages carry server-reflexive/relay candidates as they are gathered, with `sdpMid` and `sdpMLineIndex` alongside `value`. Forward those fields to the viewer. An empty candidate marks gathering completion. Selected paths must pass authenticated connectivity checks.

Request `webrtc/session` again to read current transport state. Reports include `answer_sent`, `ice_connected` and a sanitized `error` code. Configured sessions include `ice.state`, `local_candidate_type`, `remote_candidate_type`, gathering status and bounded-queue/send error counters. `state:connected` means DTLS-SRTP is ready; `ice_connected:true` with `state:checking` separates ICE success from an unfinished DTLS handshake. Terminal reports are sent before session closure. No report includes credentials, raw SDP or endpoint addresses. No status polling is needed to keep media alive. A connected session uses ICE consent checks; pending negotiation expires after 20 seconds.

## Close and recover

Send `{"type":"webrtc/close","value":""}` or close the WebSocket to release that viewer. Other viewers continue using their existing capture and transports. A bridge restart closes its signaling connections and releases those sessions; reconnecting viewers negotiate new sessions. Network loss is bounded by connection and ICE timeouts.

The bridge should close its camera connection when the remote viewer disconnects or Creality signaling cancels a session. Keep one connection per viewer, not one connection per bridge process. Do not use RTSP as the bridge's camera input.

## Verification

Run the generated-video suite from the [developer guide](development.md). Its `--bridge` browser mode exercises session identity/state, direct and bridge-controlled viewers sharing one producer, explicit close, signaling loss with the remote peer still open, and replacement sessions while other viewers continue decoding. The suite also forces four viewers through a private loopback TURN fixture and rejects incorrect relay credentials. `ice-transport-test 550` observes normal allocation renewal using low-traffic bidirectional fixture data. These are camera API checks; actual desktop and cloud clients establish Creality interoperability during integration.

For performance comparisons, hold profile and viewer counts constant, record idle and one/four-viewer camera CPU, and keep profiling disabled. Integration measurements also record bridge CPU and the combined total for direct, Creality LAN and cloud viewers.

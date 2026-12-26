# WebSocket session API

The camera service owns capture, H.264 passthrough, snapshots, ICE, DTLS-SRTP and media delivery. The Creality bridge translates Creality signaling envelopes and owns its authenticated cloud connection. Media packets travel between the camera service and the viewer, without passing through the bridge process.

One capture and encoded source serve viewers using the same configured profile. Each WebRTC viewer has a separate transport and encryption context. Direct Fluidd and Mainsail connections remain independent of the bridge. The default shared limit is four viewers, including Creality Cloud sessions and playing RTSP consumers. The camera device and snapshot requests do not consume viewer slots. K2 defaults are 1080p / 15 FPS; select a native camera mode for local development.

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

Client messages are JSON objects with exactly one `type` and one `value` field. Server messages may also carry candidate media identifiers. SDP, candidate and control values are strings; ICE configuration uses an object. Request identity before sending an offer:

```json
{"type":"webrtc/session","value":""}
```

The response is:

```json
{"type":"webrtc/session","value":{"version":1,"id":1,"state":"new","error":"none","answer_sent":false,"ice_connected":false}}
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

Forward trickled viewer candidates using `webrtc/candidate`, with the candidate string in `value`. An empty string marks the end of candidates. Candidates are bounded and checked for UDP component 1 syntax. Configured sessions pass supported candidates to the ICE engine; early candidates are bounded and retained until the offer is applied.

For passive local sessions, the answer includes only the addressed IPv4 interface when the signaling destination and the kernel-selected route source agree. This also works through the packaged nginx proxy, which replaces `X-Real-IP` and preserves the original `Host`. The service checks those headers only for a loopback connection and requires a numeric host address to narrow the list. If the destination or route is ambiguous, the answer retains the usable interfaces; a known remote viewer does not receive a loopback candidate. This limits unnecessary address disclosure, but does not guarantee that all addresses are hidden.

Creality Bridge and explicitly configured ICE sessions retain current interface host candidates unless relay-only policy is selected. Additional `webrtc/candidate` messages carry discovered host, server-reflexive and relay candidates as they are gathered, with `sdpMid` and `sdpMLineIndex` alongside `value`. Forward those fields to the viewer. An empty candidate marks gathering completion. Selected paths must pass authenticated connectivity checks.

Request `webrtc/session` again to read current transport state. Reports include `answer_sent`, `ice_connected` and a sanitized `error` code. Configured sessions include `ice.state`, `local_candidate_type`, `remote_candidate_type`, gathering status and bounded-queue/send error counters. `state:connected` means DTLS-SRTP is ready; `ice_connected:true` with `state:checking` separates ICE success from an unfinished DTLS handshake. Server-generated failure/expiry reports are sent before closure when the connection is writable. Session diagnostics exclude credentials, raw SDP and endpoint addresses. SDP answers and candidate messages necessarily carry their negotiation data; keep those out of logs. No status polling is needed to keep media alive. A connected session uses ICE consent checks; pending negotiation expires 20 seconds after connection creation for legacy sessions or 60 seconds for configured ICE sessions.

## Message contract and limits

| Client `type` | `value` | Server result |
| --- | --- | --- |
| `webrtc/session` | Empty string | `webrtc/session` with the diagnostic object below. |
| `webrtc/config` | ICE configuration object | `webrtc/config` with `value:{"version":1}`; accepted once, before the offer. |
| `webrtc/offer` | SDP string | `webrtc/answer` with an SDP string, or `error` and closure. |
| `webrtc/candidate` | UDP component-1 candidate string or empty end marker | No acknowledgement; configured sessions pass supported candidates to ICE. |
| `webrtc/close` | Empty string | Connection closes and releases its session. |

Messages must be text JSON, at most 65536 bytes. Offers are limited to 32768 bytes. Candidate strings are limited to 1024 bytes and 128 messages per connection, including end markers; configured sessions retain up to 16 candidates received before the offer. Invalid JSON, duplicate/extra request fields, wrong value types, invalid configuration or candidates close the connection. A JSON error response is not guaranteed for malformed requests.

Opening a connection reserves a viewer slot. When full, the service completes the WebSocket upgrade, sends an `error` message stating the current usage and configured limit, then closes the connection. HTTP's `503` behavior does not apply to an already upgraded socket. Only one offer is accepted per connection; use a replacement connection for renegotiation.

Server candidate messages contain string `value`, string `sdpMid` and integer `sdpMLineIndex`. The bridge forwards these media identifiers with the candidate; they must not be assumed to be `0`. An empty `value` marks the end of server gathering.

## Session diagnostics

| Field | Type / meaning |
| --- | --- |
| `version`, `id` | Contract version `1` and process-local numeric session ID. |
| `state` | Peer transport state: `new`, `checking`, `connected`, `completed`, `disconnected`, `failed` or `closed`. |
| `error` | Fixed failure code, or `none`. |
| `answer_sent` | Boolean; the answer was written to local signaling, not proof it reached or decoded on the remote viewer. |
| `ice_connected` | Boolean; ICE has a usable path. `state:connected` also requires DTLS-SRTP completion. |
| `ice` | Present for configured full-ICE sessions; fields below. |

The `ice` object reports `state` (ICE engine state), `local_candidate_type` and `remote_candidate_type` (`host`, `srflx`, `prflx`, `relay` or `none`), `gathering_done` (boolean), and integer counters `queue_drops`, `send_errors`, `remote_candidates` and `relay_candidates`. Its `error` is `none`, `relay_unavailable` or `ice_failed`. Candidate types describe the selected transport; a successful allocation alone does not prove relay selection or decoded video.

| Terminal `error` | Meaning |
| --- | --- |
| `offer_timeout` | No usable offer before the connection deadline. |
| `ice_timeout` | Negotiation deadline elapsed before ICE became usable. |
| `dtls_timeout` | ICE became usable, but DTLS did not complete before the deadline. |
| `relay_unavailable` | Relay-only gathering completed without a relay candidate. |
| `ice_failed` | The full ICE engine failed. |
| `transport_failed` | Other peer transport failure. |
| `connection_closed` | The transport closed, including consent loss. |

For each WebRTC viewer release, the camera system log records the reason, remaining viewer count, and elapsed times since reservation, connection, last authenticated RTCP packet, and transport failure or close detection. A time of `-1` means that event was not observed. RTCP indicates feedback from the remote endpoint and does not confirm that it displayed a frame. These timings are diagnostic and do not change the release policy.

Explicit client close and network failure may produce only a socket close. Treat closure as final, release the corresponding Creality session, and negotiate a replacement if requested.

## Close and recover

Send `{"type":"webrtc/close","value":""}` or close the WebSocket to release that viewer. Other viewers continue using their existing capture and transports. A bridge restart closes its signaling connections and releases those sessions; reconnecting viewers negotiate new sessions. Network loss is bounded by connection and ICE timeouts.

The bridge should close its camera connection when the remote viewer disconnects or Creality signaling cancels a session. Keep one connection per viewer, not one connection per bridge process. Do not use RTSP as the bridge's camera input.

## Verification

Run the generated-video suite from the [developer guide](../development/README.md). Its `--bridge` browser mode exercises session identity/state, direct and bridge-controlled viewers sharing one producer, explicit close, signaling loss with the remote peer still open, and replacement sessions while other viewers continue decoding. The suite also forces three viewers through a private loopback TURN fixture and rejects incorrect relay credentials. `ice-transport-test 550` observes normal allocation renewal using low-traffic bidirectional fixture data. These are camera API checks; actual desktop and cloud clients establish Creality interoperability during integration.

For performance comparisons, hold profile and viewer counts constant, record idle and one/three-viewer camera CPU, and keep profiling disabled. Integration measurements also record bridge CPU and the combined total for direct, Creality LAN and cloud viewers.

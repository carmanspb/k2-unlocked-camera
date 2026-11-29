# RTSP interface

The default endpoint is `rtsp://localhost:8554/chamber`, configured by `rtsp_listen`. An empty listener value disables it. It is an optional media interface; the Creality Bridge uses [WebSocket signaling](websocket.md).

| Request | Behavior |
| --- | --- |
| `OPTIONS` | Advertises the supported RTSP methods. |
| `DESCRIBE` | Returns the H.264 SDP description. |
| `SETUP` | Accepts RTP/AVP/TCP with interleaved channels. UDP transport is unsupported. |
| `PLAY` | Starts consuming the shared encoded source and reserves a viewer slot. |
| `GET_PARAMETER` | Keepalive response. |
| `TEARDOWN` | Releases the connection and its viewer. |

Responses include the request's `CSeq`. Invalid requests receive `400`, unknown camera paths `404`, unsupported transport `461` and a full shared viewer limit `453`.

Playing RTSP consumers share the same source and viewer limit as WebRTC. Each reader has a 256 KiB output queue; a slow reader is disconnected when its queue fills so it cannot grow memory without bound. The stream contains camera-provided H.264; no live software encoding is added.

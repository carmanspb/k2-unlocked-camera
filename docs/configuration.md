# Configuration reference

Run `k2-camera -c <CONFIG.json>`. Without `-c`, built-in defaults apply. The configuration is a JSON object of at most 8192 bytes. Omitted fields keep their defaults; unknown or duplicate fields, invalid types and out-of-range numbers are rejected. Changes take effect after restarting the service.

Copy a [configuration template](../examples/) to `local/camera.json`. Keep device identifiers and real network settings in that ignored directory.

## Fields

| Field | Type / default | Accepted value and effect |
| --- | --- | --- |
| `listen` | String, `127.0.0.1:1984` | HTTP/WebSocket listener; use an IPv4 address and port. A LAN client needs a listener reachable from that device. |
| `rtsp_listen` | String, `127.0.0.1:8554` | RTSP listener. An empty string disables RTSP. |
| `ice_address` | String, `127.0.0.1` | Local IPv4 interface address used to bind WebRTC and advertise the initial candidate. Use a reachable interface address for LAN clients, not `0.0.0.0`. |
| `ice_port` | Integer, `8555` | First of four WebRTC UDP ports; range 1024–65531. The default range is 8555–8558. |
| `device` | String, `/dev/video2` | V4L2 capture device or persistent device symlink. It must supply native H.264. |
| `width` | Integer, `1920` | Requested width in pixels; 16–4096. |
| `height` | Integer, `1080` | Requested height in pixels; 16–4096. |
| `fps` | Integer, `15` | Requested frames per second; 1–60. |
| `max_viewers` | Integer, `4` | Shared limit, 1–4, for reserved WebRTC sessions and playing RTSP consumers. |
| `ffmpeg` | String, `ffmpeg` | Snapshot decoder executable, resolved through PATH or an explicit path. |

`listen` and `rtsp_listen` accept at most 79 bytes, `ice_address` 63, `device` 511 and `ffmpeg` 255. Strings cannot contain CR or LF. Numeric settings must be integers; booleans are not accepted as numbers.

The driver must accept the requested H.264 format, dimensions and frame interval exactly. A value within the configuration range is not proof the camera supports it. The service does not transcode or discard dependent H.264 frames to emulate an unsupported mode.

## Local and LAN operation

The loopback template supports clients on the same host. For LAN viewing, copy `camera-lan.example.json` and replace its documentation address with the service host's IPv4 address in both `listen` and `ice_address`. HTTP and WebRTC use different transports: the HTTP port carries signaling; the four UDP ports carry WebRTC traffic.

Service HTTP/WebSocket endpoints have no authentication or built-in TLS. Bind them for the intended trusted network; the distribution owns access control, proxying and startup policy.

One global profile is shared by every viewer. Capture opens on demand and closes when no connected media consumer or snapshot job needs it. A negotiating WebRTC session reserves a viewer slot but does not start capture.

## Cloud traversal

Cloud authorization remains in the Creality Bridge. The bridge passes temporary STUN/TURN server settings through `webrtc/config` for each camera session. Those credentials are not static configuration fields and are not persisted by the camera. See the [WebSocket contract](api/websocket.md).

Configured sessions support active IPv4 ICE, STUN and UDP TURN. TURN over TCP/TLS and service-generated SDP offers are not supported.

## Command line

| Option | Behavior |
| --- | --- |
| `-c <CONFIG.json>` | Load a configuration file. |
| `--help` | Print usage and exit. |
| `--fixture <ANNEXB.h264>` | Developer-only generated H.264 input, paced at the configured frame rate. |

The prototype is a separate optional executable with its own [interface](development/prototype.md).

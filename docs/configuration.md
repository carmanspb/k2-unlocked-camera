# Configuration reference

Run `k2-camera -c <CONFIG.cfg>`. Without `-c`, built-in defaults apply.
Restart the service after editing the file.

Use one `[camera]` section and one unquoted `key = value` per line.
Lines starting with `#` or `;` are comments. Leave `rtsp_listen =` empty
to disable RTSP. Omitted fields keep their defaults. The parser rejects
unknown or duplicate keys, invalid numbers and files larger than 8192 bytes.
The service ignores old JSON settings.

Copy a [configuration template](../examples/) to `local/camera.cfg`. Keep device identifiers and real network settings in that ignored directory.

## Fields

| Field | Type / default | Accepted value and effect |
| --- | --- | --- |
| `listen` | String, `0.0.0.0:1984` | HTTP/WebSocket listener. The wildcard default accepts connections on current IPv4 interfaces, including after an address change. |
| `rtsp_listen` | String, `127.0.0.1:8554` | RTSP listener. An empty string disables RTSP. |
| `ice_port` | Integer, `8555` | First fixed WebRTC UDP port for sessions without TURN; range 1024–65535, with room for `max_viewers` consecutive ports plus two additional ports if `cloud_viewer_port` is set. TURN-backed sessions use OS-assigned UDP ports. |
| `device` | String, `/dev/video0` | V4L2 capture device or persistent device symlink. It must supply native H.264. |
| `width` | Integer, `1920` | Requested width in pixels; 16–4096. |
| `height` | Integer, `1080` | Requested height in pixels; 16–4096. |
| `fps` | Integer, `15` | Requested frames per second; 1–30. |
| `max_viewers` | Integer, `4` | Shared capacity, 1–4, for WebRTC and playing RTSP viewers. An enabled Creality Cloud service and an enabled Creality Print service can each add one dedicated slot. The total maximum is six. |
| `cloud_viewer_port` | Integer, `0` | Private IPv4 loopback port for Creality Bridge viewer sessions and mode reservations. Set an unused port in 1024–65535 to enable this integration. The setting itself adds no slots. The Bridge adds a slot by holding a control connection for the corresponding service. |
| `ffmpeg` | String, `ffmpeg` | Fallback snapshot decoder executable, resolved through PATH or an explicit path. |

The packaged service prefers the GStreamer hardware snapshot helper for JPEG and 640 × 360 NV12 output. JPEG requests can fall back to `/usr/lib/k2-unlocked/camera/k2-camera-snapshot`, then to the configured `ffmpeg` executable. The NV12 route requires the GStreamer helper. All paths select a fresh frame from the same H.264 capture source.

The camera package supplies `K2Plus.cfg` at 1920×1080 and `K2Pro.cfg` at 1280×720, both at 15 FPS. K2 application settings obtains the factory model from K2 System and installs the matching file as `k2-unlocked-services/camera.cfg`. The camera service reads that file at startup; it does not need to read the factory identity itself. Existing camera settings remain in place until a camera package settings update replaces them, with the previous settings backed up by K2 application settings.

The packaged profiles set `cloud_viewer_port = 1985`. If you retain an existing Camera configuration, add that setting to enable the private listener for Creality Cloud and Creality Print.

The K2 Unlocked package config and examples use `/dev/k2-chamber-camera`. The
Alpine image creates this link for the CREALITY CAM USB capture node, so its
`/dev/videoN` number can change without editing `camera.cfg`. The built-in
default remains `/dev/video0` for standalone service use. Existing installed
camera configs retain their chosen device path; change their `device` field
after installing the matching Platform image. To roll back to an older image,
restore the previously working `/dev/videoN` path.

`listen` and `rtsp_listen` accept at most 79 bytes, `device` 511 and `ffmpeg` 255. Strings cannot contain CR or LF. Numeric settings must be integers; booleans are not accepted as numbers.

The driver must accept the requested H.264 format, dimensions and frame interval exactly. A value within the configuration range is not proof the camera supports it. The service does not transcode or discard dependent H.264 frames to emulate an unsupported mode.

## Local and LAN operation

The loopback template limits HTTP signaling to the same host. The LAN template listens on `0.0.0.0`, so it needs no fixed address. HTTP carries signaling; the configured UDP port range carries WebRTC traffic.

WebRTC binds UDP sockets to all IPv4 interfaces. Every new session discovers the currently active IPv4 addresses and advertises them as host candidates. Local signaling connections also receive a loopback candidate. Nothing caches or saves the discovered addresses between sessions. After a DHCP change, reconnecting viewers receive fresh candidates without restarting the service; an established session may need to reconnect.

`ice_address` has been removed and is rejected as an unknown field. Remove it from existing configuration files. To follow address changes, replace an explicitly bound HTTP address with `0.0.0.0:1984`.

Service HTTP/WebSocket endpoints have no authentication or built-in TLS. Bind them for the intended trusted network; the distribution owns access control, proxying and startup policy.

One global profile is shared by every viewer. Capture opens on demand and closes when no connected media consumer or snapshot job needs it. A negotiating WebRTC session reserves a viewer slot but does not start capture.

## Cloud traversal

Cloud authorization remains in the Creality Bridge. The bridge passes temporary STUN/TURN server settings through `webrtc/config` for each camera session. Those credentials are not static configuration fields and are not persisted by the camera. See the [WebSocket contract](api/websocket.md).

Configured sessions support active IPv4 ICE, STUN and UDP TURN. TURN over TCP/TLS and service-generated SDP offers are not supported.

## Command line

| Option | Behavior |
| --- | --- |
| `-c <CONFIG.cfg>` | Load a configuration file. |
| `--help` | Print usage and exit. |
| `--fixture <ANNEXB.h264>` | Developer-only generated H.264 input, paced at the configured frame rate. |

The prototype is a separate optional executable with its own [interface](development/prototype.md).
OpenRC configures the optional [local keyframe socket](api/README.md#local-timelapse-input) for the timelapse service.

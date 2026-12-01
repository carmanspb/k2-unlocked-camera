# Configuration templates

Copy a template to `local/camera.json` and edit that copy. `local/` is ignored by Git.

- `camera.example.json`: loopback-only signaling, optional RTSP on loopback, 1080p / 15 FPS.
- `camera-lan.example.json`: LAN WebRTC with RTSP disabled. The wildcard listener follows interface address changes automatically.

Both require a device that supplies the configured native H.264 mode. See the [configuration reference](../docs/configuration.md) for defaults, limits and networking behavior. Session-specific TURN credentials belong in the [WebSocket API](../docs/api/websocket.md), not these files.

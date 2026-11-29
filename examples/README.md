# Configuration templates

Copy a template to `local/camera.json` and edit that copy. `local/` is ignored by Git.

- `camera.example.json`: loopback-only viewing, optional RTSP on loopback, 1080p / 15 FPS.
- `camera-lan.example.json`: LAN WebRTC with RTSP disabled. Replace the reserved documentation address `192.0.2.10` in both address fields before use.

Both require a device that supplies the configured native H.264 mode. See the [configuration reference](../docs/configuration.md) for defaults, limits and networking behavior. Session-specific TURN credentials belong in the [WebSocket API](../docs/api/websocket.md), not these files.

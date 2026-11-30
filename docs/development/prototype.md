# Legacy benchmark prototype

The prototype is an optional developer harness, separate from the service. Source is in `src/prototype/`. `K2_BUILD_PROTOTYPE=OFF` by default; the `host` and `asan` developer presets enable it. Release and ARM presets exclude it.

`k2-camera-prototype [V4L2_DEVICE]` defaults to `/dev/video2`, requires native H.264 at 1920×1080 / 15 FPS, rejects a different negotiated mode and runs for at most 80 seconds. It opens no HTTP API or signaling listener.

A controller reads a decimal byte length followed by a newline and that many bytes of SDP offer from stdout, then writes an SDP answer to stdin using the same framing. Diagnostics go to stderr. The controller must supply reachable ICE candidates. The prototype selects the first active interface unless configured with `-DK2_CAMERA_INTERFACE=<INTERFACE_PREFIX>`.

Use it only in an explicitly authorized session with exclusive camera access. It is not the production service and is not a release artifact. See [benchmark conditions](../performance.md) for the historical comparison.

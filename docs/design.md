# Camera service boundaries

This component owns capture, streaming, snapshots and camera lifecycle for the Creality K2 family. It forwards camera-provided H.264 to reduce CPU use.

One on-demand capture source serves up to four consumers through browser WebRTC and local RTSP. HTTP and WebSocket signaling support go2rtc camera clients in Fluidd and Mainsail. Snapshot requests decode a fresh frame for previews and layer-triggered timelapses. Device, resolution and frame rate are configurable, defaulting to 1080p / 15 FPS.

libpeer owns ICE, DTLS-SRTP and RTP packetization. A serialized transport loop shares capture frames, polls the camera and peer sockets, and releases inactive sessions. CivetWeb handles HTTP/WebSocket connections. JPEG conversion runs on request outside that loop. Live video has no software encoding or per-packet heap allocation.

The Creality bridge owns its stream adapter, cloud signaling, registration and account files. Firmware installation and boot integration belong to K2 Unlocked. See [service configuration](service.md) for the camera-side contract.

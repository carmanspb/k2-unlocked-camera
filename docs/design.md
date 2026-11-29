# Camera service direction

This component owns camera discovery, capture, streaming, snapshots and camera lifecycle for the Creality K2 family. It forwards camera-provided H.264 to reduce CPU use.

The initial prototype supports one viewer through a local SDP controller. The service work will add:

- Configurable capture device, resolution and frame rate, defaulting to 1080p / 15 FPS.
- One shared capture source for up to four consumers.
- Browser WebRTC signaling for Fluidd and Mainsail, exposed through Moonraker camera configuration.
- A stream interface for the Creality bridge adapter, preserving the transport compatibility it needs.
- Fresh snapshots generated when requested, including layer-triggered timelapse requests.
- Explicit startup, shutdown, viewer cleanup and error handling.

Cloud registration and account files belong to the Creality bridge. Firmware installation and boot integration belong to K2 Unlocked. This repository provides the camera application and its build.

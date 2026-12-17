![K2 Unlocked](https://raw.githubusercontent.com/carmanspb/k2-unlocked/main/assets/banner.png)

<h1 align="center">K2 Unlocked • Camera</h1>

K2 Unlocked Camera captures and streams the chamber camera on Creality K2 Plus
and K2 Pro printers. It is a component of [K2 Unlocked](https://github.com/carmanspb/k2-unlocked).
Fluidd and Mainsail use it for live video, Moonraker uses its JPEG snapshots for
timelapses, and Print Watch requests 640 × 360 NV12 frames for local inference.

## Media pipeline

The service opens one V4L2 camera source when a viewer or snapshot needs it.
The camera supplies H.264, which the service passes to WebRTC and local RTSP
viewers without video transcoding. Up to six viewers share the source;
snapshots do not use viewer slots. The Creality Bridge handles Creality
signaling, while the Camera service owns the media session and delivery.

Each snapshot waits for a fresh captured H.264 group. The persistent GStreamer
helper decodes it once to a full-resolution NV12 frame, then activates the
requested output:

- **Timelapse and previews:** Encode a full-resolution JPEG.
- **Print Watch:** Resize the full view to 640 × 360 NV12, preserving the moving bed.
- **Requests pending for the same capture:** Produce both outputs from one
  decoded frame and return the AI frame while JPEG encoding continues.

The helper uses the platform's hardware H.264 decoder when available. JPEG
requests can fall back to the software snapshot helper or FFmpeg; the NV12
endpoint requires the GStreamer helper. Capture and decoding stop when no
viewer or snapshot needs them. The packaged profiles select 1920 × 1080 for
K2 Plus and 1280 × 720 for K2 Pro, both at 15 FPS.

See [camera service architecture](docs/development/architecture.md) for
ownership and lifecycle details, and [snapshot API behavior](docs/api/http.md#snapshot)
for output formats and failure responses.

## Documentation

- [Run the service and configure clients](docs/service.md)
- [Configuration reference](docs/configuration.md)
- [HTTP, WebSocket, and RTSP API](docs/api/README.md)
- [Build, test, and prepare release artifacts](docs/development/README.md)
- [Dependencies and patches](docs/development/dependencies.md)
- [Performance test conditions](docs/performance.md)
- [Contribute](CONTRIBUTING.md)

## Affiliation

K2 Unlocked is an independent open-source project for Creality K2 printers.
Creality has no affiliation with K2 Unlocked and does not endorse it.
K2 Unlocked does not bundle proprietary Creality code, scripts, or binaries.
The printer's controllers and MCUs continue to run the Creality firmware already installed on them.

## Credits and licenses

Thanks to sepfy and the libpeer contributors, Paul-Louis Ageneau and the
libjuice contributors, and the CivetWeb contributors for the transport and
HTTP foundations. The snapshot pipeline also uses GStreamer, FFmpeg, and
libjpeg-turbo supplied by the target system. Dependencies are pinned as
submodules; local patches are applied to build-directory copies.

Camera application code is [GPLv3 licensed](LICENSE). Dependencies retain their
own terms, including libjuice's MPL-2.0 license. See the
[third-party notices](THIRD_PARTY_NOTICES.md) for the pinned sources and
runtime-library licensing, and the [contribution guide](CONTRIBUTING.md).

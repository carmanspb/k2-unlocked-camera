![K2 Unlocked](https://raw.githubusercontent.com/carmanspb/k2-unlocked/main/assets/banner.png)

<h1 align="center">K2 Unlocked • Camera</h1>

K2 Unlocked Camera captures and streams the chamber camera on Creality K2 Plus
and K2 Pro printers. It is a component of [K2 Unlocked](https://github.com/carmanspb/k2-unlocked).
Fluidd and Mainsail use it for live video, Moonraker uses its JPEG snapshots for
timelapses, and Print Watch requests 640 × 360 NV12 frames for local inference.

## Media pipeline

One on-demand V4L2 source supplies H.264 to live viewers and fresh snapshots:

```mermaid
flowchart LR
    Camera[Chamber camera] --> H264[H.264 capture]
    H264 --> Live[WebRTC / RTSP<br/>no video decode or encode]
    H264 --> Fresh[Fresh snapshot group]
    Fresh --> Decode[Hardware H.264 decode<br/>Cedrus through GStreamer]
    Decode --> NV12[Full-resolution NV12]
    NV12 --> AI[Software resize<br/>640 × 360 NV12 for Print Watch]
    NV12 --> JPEG[Software JPEG encode<br/>timelapse / previews]
    Fresh -. JPEG fallback .-> Software[Software H.264 decode<br/>libavcodec / FFmpeg]
    Software --> JPEG
```

Up to three WebRTC or RTSP sessions share live capture. Fluidd, Mainsail, and
Creality Cloud playback each use a viewer slot; the camera device, AI frames,
and JPEG snapshots do not. When AI and JPEG requests are pending for the same
capture, they share the hardware decode, and the AI frame returns first.
Creality Bridge handles signaling; Camera owns media delivery.

The NV12 route requires the GStreamer helper and platform hardware decoder.
JPEG requests can fall back to software decoding and encoding. Packaged profiles
use 1920 × 1080 for K2 Plus and 1280 × 720 for K2 Pro, both at 15 FPS. See the
[architecture](docs/development/architecture.md) and [snapshot API](docs/api/http.md#snapshot)
for lifecycle, formats, and error behavior.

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

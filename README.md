![K2 Unlocked](https://raw.githubusercontent.com/carmanspb/k2-unlocked/main/assets/banner.png)

<h1 align="center">K2 Unlocked • Camera</h1>

K2 Unlocked Camera captures and streams the chamber camera on Creality K2
printers. It is a component of [K2 Unlocked](https://github.com/carmanspb/k2-unlocked).

## Camera consumers

- [Fluidd](https://github.com/carmanspb/k2-unlocked-fluidd) and
  [Mainsail](https://github.com/carmanspb/k2-unlocked-mainsail) display live video.
- Creality Cloud and Creality Print display live video using signaling from
  the [K2 Creality Bridge](https://github.com/carmanspb/k2-unlocked-creality-bridge).
- [Print Watch](https://github.com/carmanspb/k2-unlocked-print-watch) requests
  640 × 360 NV12 frames for local inference.
- [K2 Timelapse](https://github.com/carmanspb/k2-unlocked-platform-services/blob/develop/docs/k2-timelapse.md)
  requests fresh H.264 keyframes to build an MP4.

## Media pipeline

The service opens the V4L2 camera on demand for live playback, a fresh
snapshot, or a timelapse keyframe. It shares one H.264 capture when requests
overlap and closes the camera device when demand ends. Releasing the device
between requests saves resources while the camera is idle.

```mermaid
flowchart LR
    Camera[Chamber camera] --> H264[H.264 capture]
    H264 --> Live[WebRTC / RTSP<br/>no video decode or encode]
    H264 --> Keyframe[Fresh H.264 keyframe<br/>local Unix socket]
    Keyframe --> Recorder[K2 Timelapse<br/>stores selected keyframes]
    Recorder --> MP4[FFmpeg stream copy on print completion<br/>publishes MP4]
    H264 --> Fresh[Fresh snapshot group]
    Fresh --> Decode[Hardware H.264 decode<br/>Cedrus through GStreamer]
    Decode --> NV12[Full-resolution NV12]
    NV12 --> AI[Software resize<br/>640 × 360 NV12 for Print Watch]
    NV12 --> JPEG[Software JPEG encode<br/>fresh stills]
    Fresh -. JPEG fallback .-> Software[Software H.264 decode<br/>libavcodec / FFmpeg]
    Software --> JPEG
```

Up to three WebRTC or RTSP sessions share live capture. Fluidd, Mainsail, and
Creality Cloud playback each use a viewer slot. AI frames, JPEG snapshots, and
local keyframe requests use separate capacity. When AI and JPEG requests are
pending for the same capture, they share the hardware decode, and the AI frame
returns first.
Creality Bridge handles signaling. Camera delivers the video.

On builds with K2 Timelapse, the recorder uses Moonraker print
updates to choose when to sample. Each sample requests one fresh keyframe.
The recorder stores the compressed frames and uses FFmpeg stream copy to
package them into an MP4 after the print completes. Capture can go idle
between samples whenever no other client needs the camera.

The NV12 route requires the GStreamer helper and platform hardware decoder.
JPEG requests can fall back to software decoding and encoding. Packaged profiles
use 1920 × 1080 for K2 Plus and 1280 × 720 for K2 Pro, both at 15 FPS. See the
[architecture](docs/development/architecture.md) and [snapshot API](docs/api/http.md#snapshot)
for lifecycle, formats, and error behavior.

## Camera CPU during an active print

In separate K2 Plus active-print samples, the camera process group averaged
**8.48% of one CPU core** on stock Creality firmware and **3.09%** on
K2 Unlocked. Peak sampled camera RSS was **35.80 MiB** on stock firmware
and **20.63 MiB** on K2 Unlocked.

## Documentation

- [Run the service and configure clients](docs/service.md)
- [Configuration reference](docs/configuration.md)
- [HTTP, WebSocket, and RTSP API](docs/api/README.md)
- [Build, test, and prepare release artifacts](docs/development/README.md)
- [Dependencies and patches](docs/development/dependencies.md)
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

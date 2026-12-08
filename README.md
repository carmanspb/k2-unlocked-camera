
![K2 Unlocked](https://raw.githubusercontent.com/carmanspb/k2-unlocked/main/assets/banner.png)

<h1 align="center"> K2 Unlocked • Camera </h1>

Native camera capture and streaming for the Creality K2 family: K2, K2 Pro and K2 Plus. This is a supporting component of [K2 Unlocked](https://github.com/carmanspb/k2-unlocked).
The service shares one camera-provided H.264 source across up to four viewers. It serves Fluidd and Mainsail directly, exposes a signaling API for the Creality Bridge, and produces fresh JPEG snapshots on request. Live video uses native H.264 passthrough without software encoding. Defaults are **1920 × 1080 at 15 FPS**.
The camera service owns capture, ICE, DTLS-SRTP and media delivery. The Creality Bridge owns Creality signaling and cloud authorization. Firmware packaging and startup belong to K2 Unlocked.

## Build and run

Install the [build requirements](docs/development/README.md#requirements), then run from the repository root:

```sh
./tools/bootstrap.sh
cmake --preset release
cmake --build --preset release --parallel 2
mkdir -p local
cp examples/camera.example.json local/camera.json
./build/release/k2-camera -c local/camera.json
```

Select the device's native H.264 mode in the configuration before starting capture. The default example binds to loopback. See [configuration](docs/configuration.md) for LAN access and field definitions.

| Use | Local URL |
| --- | --- |
| Live player / Fluidd or Mainsail WebRTC (go2rtc) | `http://localhost:1984/stream.html?src=chamber` |
| Snapshot / timelapse | `http://localhost:1984/api/frame.jpeg?src=chamber` |
| Service status | `http://localhost:1984/api/status` |

Use the service host's address instead of `localhost` from another device.

## Documentation

- [Run the service and configure clients](docs/service.md)
- [Configuration reference](docs/configuration.md) and [configuration files](examples/)
- [HTTP, WebSocket and RTSP API](docs/api/README.md)
- [Build, test and prepare release artifacts](docs/development/README.md)
- [Architecture](docs/development/architecture.md), [dependencies and patches](docs/development/dependencies.md), and [benchmark conditions](docs/performance.md)

## Repository layout

| Path | Contents |
| --- | --- |
| `src/` | Service implementation; optional legacy benchmark in `src/prototype/` |
| `tests/` | Unit, transport and generated-video integration checks |
| `cmake/` | Toolchains, TLS configuration and dependency patches |
| `tools/` | Dependency bootstrap |
| `examples/` | Public configuration templates |
| `docs/` | User, API and development documentation |
| `third_party/`, `licenses/` | Pinned upstream sources and license notices |
| `build/` | Ignored build trees and generated binaries |
| `local/` | Ignored local configuration and test output |

Binaries are built from source during release preparation. Build trees, local configuration, logs and release staging directories stay out of Git.

## Affiliation
K2 Unlocked  is an independent open-source project for Creality K2 printers.
Creality has no affiliation with K2 Unlocked and does not endorse it.
K2 Unlocked does not bundle proprietary Creality code, scripts, or binaries.
The printer's controllers and MCUs continue to run the Creality firmware already installed on them.

## Credits and license

Thanks to sepfy and the libpeer contributors, Paul-Louis Ageneau and the libjuice contributors, and the CivetWeb contributors. Dependencies are pinned as submodules; local patches are applied to build-directory copies.

Application code is [GPLv3 licensed](LICENSE). Dependencies retain their own terms, including libjuice's MPL-2.0 license. See [third-party notices](THIRD_PARTY_NOTICES.md) and [contributing](CONTRIBUTING.md).

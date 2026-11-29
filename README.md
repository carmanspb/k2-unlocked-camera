# K2 Unlocked Camera

Native camera capture and streaming for [K2 Unlocked](https://github.com/carmanspb/k2-unlocked), focused on Creality K2, K2 Pro and K2 Plus.

The goal is low CPU use with one shared H.264 capture source for browser viewers and the Creality bridge. Camera capture and streaming belong here; cloud integration belongs to the bridge, and firmware installation belongs to K2 Unlocked.

## Performance

Prototype measurements on the same two-core ARMv7 platform, with camera-provided H.264 requested at 1080p / 15 FPS. CPU is process usage as a percentage of **one core**, not the whole printer.

| Implementation | Load | CPU (% of one core) |
| --- | --- | --- |
| Stock Creality | No viewers | ~0.34% |
| Stock Creality | One LAN viewer | 5.41% |
| Native C prototype | One LAN viewer | **2.93%** median (2.88–3.13%) |
| Stock Creality | One internet/cloud viewer | ~4.47% |

The native LAN result covers three runs; the stock LAN reference covers one. See [benchmark conditions](docs/performance.md) for sampling and playback details. Further idle, cloud and multi-viewer comparisons are planned as development progresses.

## Development

The native service uses [libpeer](https://github.com/sepfy/libpeer) for DTLS-SRTP/RTP and [libjuice](https://github.com/paullouisageneau/libjuice) for configured ICE/STUN/TURN sessions. It shares one camera-provided H.264 source across up to four viewers. Capture defaults to 1920×1080 at 15 FPS, with configurable device, resolution and frame rate. Video is forwarded without software encoding; FFmpeg runs only for requested JPEG snapshots.

See [configuration and camera URLs](docs/service.md) for Fluidd, Mainsail and bridge consumers. The original single-viewer benchmark harness remains available as `k2-camera-prototype`.

See [developer guide](docs/development.md) and [service boundaries](docs/design.md). Contributions follow [CONTRIBUTING.md](CONTRIBUTING.md).

## Credits and license

Thanks to sepfy and the libpeer contributors for the native WebRTC transport, and Paul-Louis Ageneau and the libjuice contributors for ICE/STUN/TURN. This is an independent project with libpeer pinned as a dependency. Local transport patches are kept separate for review and possible upstream contributions.

Our code is [GPLv3 licensed](LICENSE). Dependencies retain their original licenses and notices; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

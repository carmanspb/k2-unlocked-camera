# K2 Unlocked Camera

Native camera capture and streaming for [K2 Unlocked](https://github.com/carmanspb/k2-unlocked), focused on Creality K2, K2 Pro and K2 Plus.

The goal is low CPU use with one shared H.264 capture source for browser viewers and the Creality bridge. Camera capture and streaming belong here; cloud integration belongs to the bridge, and firmware installation belongs to K2 Unlocked.

## Performance

Prototype measurements on the same two-core ARMv7 platform, with camera-provided H.264 requested at 1080p / 15 FPS. CPU is process usage as a percentage of **one core**, not the whole printer.

| Load | Stock Creality camera + transport | Native C prototype |
| --- | --- | --- |
| No viewers | ~0.34% | Not measured |
| One LAN viewer | 5.41% | **2.93%** median (2.88–3.13%) |
| One internet/cloud viewer | ~4.47% | Not implemented |
| Four LAN viewers | Not measured | Not implemented |

The native single-viewer result covers three short runs; the stock LAN reference covers one. These are development measurements with different feature sets, not a guarantee for the finished service or every K2 model. See [benchmark conditions](docs/performance.md) for sampling, playback and accounting details.

## Development

The initial implementation is a single-viewer native transport prototype using [libpeer](https://github.com/sepfy/libpeer). It captures camera-provided H.264 at 1920×1080 and 15 FPS without encoding video in software. Its current interface exchanges SDP through stdin/stdout; it is not yet a browser-facing camera service.

See [developer guide](docs/development.md) and [planned service interfaces](docs/design.md). Contributions follow [CONTRIBUTING.md](CONTRIBUTING.md).

## Credits and license

Thanks to sepfy and the libpeer contributors for the native WebRTC transport. This is an independent project with libpeer pinned as a dependency. Local transport patches are kept separate for review and possible upstream contributions.

Our code is [GPLv3 licensed](LICENSE). Dependencies retain their original licenses and notices; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

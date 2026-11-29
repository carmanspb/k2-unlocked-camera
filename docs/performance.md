# Performance measurements

These observations compare the stock camera path with the native C transport prototype on the same two-core ARMv7 platform. They predate the application packaging in this repository. The native prototype used libpeer at `5b849de378545c31d34759a145413846953e1366`, native H.264 at 1920×1080 / 15 FPS, a 1400-byte packet budget and legacy AES-CTR/SHA1 SRTP. No software video encoder was used.

## Single LAN viewer

| Implementation | CPU (% of one core) | Samples |
| --- | --- | --- |
| Stock main capture + local WebRTC | 5.412% | One working reference |
| Native C capture + transport | 2.928% median; 2.875–3.130% range | Three runs |
| Earlier optimized Go experiment | 9.360% median; 9.187–9.533% range | Two rechecks |

Process CPU was sampled for approximately 20 seconds after warm-up inside 30-second browser playback windows. Browser decoding, signaling controller and monitoring overhead are excluded. Kernel/driver work and unrelated printer processes are outside these process totals. No CPU profiler was active during timings.

Native playback decoded 449–450 frames per 30 seconds at 1920×1080 with zero reported RTP packet loss. The stock reference decoded 441 frames and reported one lost packet; only the working stock playback reference is included. This is a short reference comparison, not proof of equal features or long-term reliability.

Native camera-process RSS was approximately 9.02 MiB. The separate test supervisor used another 10.75 MiB and is not included in that figure. RSS includes shared and mapped pages and is not unique physical memory.

## Other loads

Earlier stock observations used approximately 30-second process samples. The README idle figure sums the main-capture median (0.27%) and local-transport median (0.07%). The cloud figure sums main capture (0.51%) and the separate cloud transport (3.96%); local transport was idle. These are sums of component medians from separate phases, not simultaneous multi-viewer tests or matched native comparisons. Secondary capture, app/control services and other printer work are excluded. Stock capture arguments specified 1080p / 15 FPS; decoded frame rate was not recorded for these phases.

Further native idle, cloud and multi-viewer comparisons are planned as development progresses. The current benchmark uses a single viewer through an external SDP controller. The earlier Go experiment separately measured four LAN viewers at 28.30% of one core with one shared producer; that figure does not describe the native implementation.

Future comparisons should use the same capture mode, viewer count, transport, sampling window and playback checks. Publish aggregate measurements without device identifiers, private addresses, recordings or account data.

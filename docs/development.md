# Developer guide

## Layout

`src/` contains application code and `tests/` its regression checks. `build-support/` holds the toolchain, dependency bootstrap, TLS configuration and libpeer patch. `third_party/libpeer/` is a pinned upstream dependency; its internal folders belong to libpeer. License notices live in `licenses/`.

## Requirements

Linux, Git, a C11 compiler, CMake 3.24 or later, Make or Ninja, patch, and Python 3 with `jinja2` and `jsonschema`. ARMv7 cross-builds also need `arm-linux-gnueabihf-gcc`. Snapshots require FFmpeg; browser integration checks also require Node 22 and Chrome. On Debian/Ubuntu:

```sh
sudo apt-get install build-essential cmake git patch python3-jinja2 python3-jsonschema gcc-arm-linux-gnueabihf libssl-dev ffmpeg
```

Fetch the dependency trees used by this project:

```sh
build-support/bootstrap.sh
```

Configure and build:

```sh
cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release -DPython3_EXECUTABLE=/usr/bin/python3
cmake --build build-host --parallel 2
ctest --test-dir build-host --output-on-failure --no-tests=error
```

Use the Python interpreter that has the required modules installed. Cross-build separately:

```sh
cmake -S . -B build-armv7 -DCMAKE_BUILD_TYPE=Release -DPython3_EXECUTABLE=/usr/bin/python3 -DCMAKE_TOOLCHAIN_FILE=build-support/armv7-linux.cmake
cmake --build build-armv7 --parallel 2
```

The service output is `k2-camera`; `k2-camera-prototype` retains the benchmark harness. The ARMv7 build links statically to avoid depending on the target root filesystem’s C library version. The CLI and poll-readiness regression checks need no camera. Cross-compilation does not execute ARM tests. To check formatting, use `clang-format --dry-run --Werror src/*.c src/*.h tests/*.c`.

## Prototype interface

`k2-camera-prototype [V4L2_DEVICE]` defaults to `/dev/video2`. It requires native H.264 at 1920×1080 / 15 FPS and rejects a different negotiated mode. It runs for at most 80 seconds. It opens no HTTP API or signaling listener.

A test controller reads a decimal byte length followed by a newline and that many bytes of SDP offer from stdout. It supplies an SDP answer in the same framing on stdin. Diagnostics go to stderr. The controller must supply reachable ICE candidates; automatic browser mDNS resolution is not qualified. The prototype uses the first active network interface unless a prefix is selected at configure time with `-DK2_CAMERA_INTERFACE=<INTERFACE_PREFIX>`.

Use a dedicated test session with exclusive camera access. Camera streaming tests require an available device and task-specific authorization; build checks do not stop or replace deployed services.

## Dependency provenance

libpeer is pinned at `5b849de378545c31d34759a145413846953e1366`. Its nested pins select libsrtp and Mbed TLS; `build-support/bootstrap.sh` initializes those dependency trees, cJSON and the pinned CivetWeb HTTP server. The transport build excludes upstream HTTP/MQTT signaling, examples, usrsctp. Upstream source stays unchanged.

`build-support/libpeer-camera.patch` applies to a build-directory copy: nonblocking ICE polling, a socket accessor for the camera event loop, and a 15 FPS H.264 RTP clock. The build copy also selects a 1400-byte packet budget, ECDSA and no usrsctp, while a user config header enables DTLS-SRTP in Mbed TLS. Keep reusable upstream changes separate from application code.

## CI before merge

The `Native camera checks` workflow runs on pushes and pull requests. `build (host)` builds the application, runs CTest and generated-video browser checks, checks formatting and verifies that dependency checkouts stayed unchanged. `build (armv7)` cross-builds the static ARM binary and checks dependency cleanliness. A missing test suite fails the host job.

Both jobs are required for merging into `main`, and the PR branch must include the latest target. The component CI ruleset is defined in [required-checks.json](../.github/required-checks.json); shared ownership and protection policy remains in K2 Unlocked. The verification ruleset has no bypass actors, so the existing owner bypass for branch updates does not skip CI.

## Service verification

The service uses the configuration and URLs in [service.md](service.md). Run the generated-video integration suite with FFmpeg, Node 22 and Chrome installed:

```sh
python3 tests/service_smoke.py --binary build-host/k2-camera --browser
```

It uses temporary loopback ports and generated multislice H.264, checks both signaling protocols, four viewers, steady frame progression, late join, reconnect, snapshots, RTSP decoding and idle capture release. It does not use a physical camera or stop an installed service.

`build-support/libpeer-service.patch` supplies bounded STUN parsing, authenticated peer-reflexive ICE, incremental per-peer DTLS handshakes, negotiated RTP payload types and access-unit packetization. Fragment headers are reconstructed directly in the encoder's fixed buffer before SRTP encryption. `build-support/civetweb-http.patch` repairs request-framing code in the pinned revision bounds incoming WebSocket frames and provides a nonblocking socket-shutdown adapter for expired sessions. Both patches apply to build-directory copies; upstream checkouts remain unchanged. cJSON parses application configuration and signaling JSON.

## SRTP crypto backend

Host builds use libSRTP's OpenSSL backend by default (`K2_SRTP_OPENSSL=ON`), allowing the installed OpenSSL implementation to select CPU-optimized AES/SHA routines. DTLS remains in Mbed TLS and the negotiated SRTP profiles are unchanged.

ARM cross-builds retain the portable backend unless target OpenSSL headers and a target static crypto library are supplied explicitly with `-DK2_SRTP_OPENSSL=ON -DOPENSSL_INCLUDE_DIR=<TARGET_INCLUDE_DIR> -DOPENSSL_CRYPTO_LIBRARY=<TARGET_LIBCRYPTO>`. This prevents accidentally linking host crypto into an ARM executable. Compare target measurements before selecting a firmware backend; PC acceleration does not establish ARM performance.

## Full ICE and TURN

libjuice v1.7.6 is pinned at `9924b454794e00237192c799b7d07d9c7b00af2e` under MPL-2.0. The build copies its sources before applying `build-support/libjuice-relay.patch`, which adds per-agent relay-only policy. Compile definitions namespace eight internal symbols that otherwise collide with libpeer; upstream checkouts remain unchanged. `build-support/libpeer-ice.patch` adds an external ICE transport adapter while retaining libpeer's DTLS-SRTP and RTP implementation.

Configured sessions share one event-driven libjuice polling thread. Incoming DTLS/RTCP crosses a fixed 32-datagram queue and wakes the service through eventfd. Outgoing RTP remains encrypted once and uses the selected ICE transport. No per-packet heap allocation was added to application code. The [bridge API](bridge-api.md) describes configuration, trickled candidates and diagnostics.

CTest now includes a loopback-only bidirectional relay transport check. The generated-video suite starts its own TURN fixture; it requires no internet server or private credentials. Relay fixture mode accounts for Chrome advertising a LAN interface while sending to a loopback relay and asserts the selected relay path. For allocation renewal, run:

```sh
./build-host/ice-transport-test 550
```

This uses dummy credentials and counts a successful TURN refresh without printing library diagnostics. Its normal three-second CTest run verifies relayed data exchange. Keep the longer renewal observation separate from the short CI checks. Production executables expose no TURN server listener; the server code is linked only by fixture executables.

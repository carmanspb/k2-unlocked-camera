# Development

Build outputs belong under `build/`. The tracked [CMake presets](../../CMakePresets.json) define the same build layouts locally and in CI. Personal overrides belong in ignored `CMakeUserPresets.json`.

## Requirements

Linux, Git, a C11 compiler, CMake 3.24 or later, Make, patch, and Python 3 with `jinja2` and `jsonschema`. Host SRTP acceleration requires OpenSSL 3 development files. The host snapshot helpers require FFmpeg, libjpeg-turbo, and GStreamer development files. Generated-video tests require the GStreamer base, good, bad, and libav plugins, FFmpeg, Node 22 or later, and Chrome. ARMv7 builds need the GNU hard-float cross compiler.

On Debian/Ubuntu:

```sh
sudo apt-get install build-essential cmake git patch libssl-dev ffmpeg libavcodec-dev libavutil-dev libjpeg-turbo8-dev libgstreamer1.0-dev gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-libav pkg-config python3-jinja2 python3-jsonschema gcc-arm-linux-gnueabihf
```

Install Node and Chrome through the normal platform packages. Bootstrap pinned sources from the repository root:

```sh
./tools/bootstrap.sh
```

Presets use `/usr/bin/python3`; override it with `-DPython3_EXECUTABLE=<PYTHON_EXECUTABLE>` when the required modules are installed elsewhere.

## Build presets

| Preset | Directory | Contents |
| --- | --- | --- |
| `host` | `build/host/` | Release service, test executables and optional prototype; full developer checks. |
| `asan` | `build/asan/` | Debug service/tests with AddressSanitizer and UndefinedBehaviorSanitizer. |
| `release` | `build/release/` | Host service only; tests, relay fixtures and prototype disabled. |
| `armv7` | `build/armv7/` | Static ARMv7 service only; tests and prototype disabled. |

```sh
cmake --preset host
cmake --build --preset host --parallel 2
ctest --preset host
python3 tests/service_smoke.py --binary build/host/k2-camera --browser
K2_CAMERA_SNAPSHOT_HELPER="$PWD/build/host/k2-camera-snapshot" python3 tests/service_smoke.py --binary build/host/k2-camera --browser
K2_CAMERA_SNAPSHOT_HW_HELPER="$PWD/build/host/k2-camera-snapshot-hw" K2_CAMERA_GST_DECODER=avdec_h264 python3 tests/service_smoke.py --binary build/host/k2-camera --browser
```

The browser suite uses generated multislice H.264 and temporary local listeners. It checks legacy/full signaling, shared capture, late join, reconnect, fresh snapshots, RTSP, relay selection and incorrect-credential cleanup. The hardware-helper run uses software H.264 decoding on the host to test the same GStreamer output branches and NV12 response contract. It uses no physical camera or internet relay and does not stop an installed service. CTest's relay transport check also opens loopback sockets. The network checks simulate multiple interfaces and DHCP replacement; `network-refresh` verifies that the same running service produces new SDP candidates after a simulated address change, without capturing video.

The smoke test also connects to a temporary keyframe socket, reads a
length-prefixed H.264 access unit from the fixture, and checks that capture
goes idle after the request. Use the [architecture](architecture.md) to trace
capture, live transport, and snapshot processing. See the
[local timelapse input contract](../api/README.md#local-timelapse-input) for
recorder integration.

Check formatting:

```sh
clang-format --dry-run --Werror src/*.c src/*.h src/prototype/*.c src/prototype/*.h tests/*.c
```

For sanitizer checks:

```sh
cmake --preset asan
cmake --build --preset asan --parallel 2
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 ctest --preset asan
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 python3 tests/service_smoke.py --binary build/asan/k2-camera --browser
```

For normal TURN allocation renewal:

```sh
./build/host/ice-transport-test 550
```

This runs low-traffic bidirectional fixture data long enough to observe a normal refresh. The regular CTest case runs for three seconds. Keep renewal observations separate from the short CI checks.

## Release preparation

Release binaries are generated, not checked into Git:

```sh
cmake --preset release
cmake --build --preset release --parallel 2
cmake --preset armv7
cmake --build --preset armv7 --parallel 2
```

The service artifacts are `build/release/k2-camera` and `build/armv7/k2-camera`. The CI workflow separately compiles both Alpine ARMv7 snapshot helpers: `k2-camera-snapshot` uses libavcodec and libjpeg-turbo, while `k2-camera-snapshot-hw` uses GStreamer. The packaged hardware helper needs the platform media runtime; see [snapshot pipeline design](architecture.md#snapshot-pipeline). Cross-compilation does not execute target tests. The ARM preset links the service statically and defaults to portable SRTP crypto; see [target crypto configuration](dependencies.md#srtp-crypto).

K2 Unlocked owns firmware assembly and release packaging. Supply the selected binary, a configuration template, application/third-party notices and the corresponding covered source required by dependency licenses. Do not ship developer fixtures, private configuration, logs or build caches. `dist/` and `artifacts/` are ignored staging locations, not source directories. A release profile does not install, register or start a service.

## CI

`build (host)` uses the host preset, runs CTest, formatting and generated-video browser checks, including the GStreamer helper with `avdec_h264`. `build (armv7)` uses the ARM preset, cross-builds the service, and builds both Alpine snapshot helpers. Both verify that submodule checkouts remain unchanged. Their check names stay stable for branch protection.

See [architecture](architecture.md), [dependencies and patches](dependencies.md), [prototype interface](prototype.md), and the shared [contribution guide](../../CONTRIBUTING.md).

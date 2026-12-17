# Dependencies and build configuration

Dependency revisions and licenses are listed in [third-party notices](../../THIRD_PARTY_NOTICES.md). `tools/bootstrap.sh` initializes the pinned libpeer, libjuice and CivetWeb submodules and libpeer's selected nested dependencies. Do not edit dependency checkouts to carry application changes.

## Build copies and patches

CMake copies selected upstream sources into the current build directory and applies the tracked patches there. Reconfiguration regenerates those copies. `cmake/mbedtls-user-config.h` enables DTLS-SRTP; ECDSA and a 1400-byte RTP packet budget are selected in the build copy.

| Patch under `cmake/patches/` | Purpose |
| --- | --- |
| `libpeer-camera.patch` | Nonblocking ICE polling, socket accessor and legacy prototype RTP clock. |
| `libpeer-service.patch` | Bounded STUN parsing, authenticated peer-reflexive ICE, incremental per-peer DTLS, negotiated payload types and access-unit packetization. |
| `libpeer-ice.patch` | External ICE send/receive/readiness adapter; preserves libpeer DTLS-SRTP and RTP ownership. |
| `libjuice-relay.patch` | Per-agent relay-only candidate policy. Covered source remains MPL-2.0. |
| `civetweb-http.patch` | Request framing repair, bounded WebSocket frames and socket shutdown for session cleanup. |

Eight generic internal symbols are namespaced when compiling libjuice to avoid collisions with libpeer. Unused libjuice server sections are discarded from the service binary; cross/release builds disable server support. Host fixtures can link the private test server. No TURN server listener is exposed by the camera service.

The transport excludes upstream HTTP/MQTT signaling, examples and usrsctp. CivetWeb excludes SSL, CGI, file serving, SSI and caching. Requested snapshots prefer the GStreamer helper, which uses the platform's hardware H.264 decoder and can return JPEG, 640 × 360 NV12, or both. JPEG requests can fall back to a helper linked to target libavcodec, libavutil, and libjpeg-turbo, then to the FFmpeg executable. The Alpine ARMv7 helpers are built separately from the static glibc camera binary. See the [snapshot pipeline](architecture.md#snapshot-pipeline) and [runtime library notices](../../THIRD_PARTY_NOTICES.md).

## SRTP crypto

Host builds default to libSRTP's OpenSSL backend (`K2_SRTP_OPENSSL=ON`) so the system library can select optimized AES/SHA routines. DTLS remains in Mbed TLS; negotiated SRTP profiles are unchanged.

Cross-builds use portable crypto unless target OpenSSL headers and a target static crypto library are supplied explicitly:

```sh
cmake --preset armv7 -DK2_SRTP_OPENSSL=ON -DOPENSSL_INCLUDE_DIR=<TARGET_INCLUDE_DIR> -DOPENSSL_CRYPTO_LIBRARY=<TARGET_LIBCRYPTO>
```

The build rejects cross-OpenSSL selection without those paths. Host libraries cannot be substituted for target libraries. Measure on the target before selecting a firmware backend.

## Updating upstream sources

Update pins and patches together, retaining source headers and notices. Keep reusable upstream fixes separate from camera-specific policy. Validate host and ARM builds, CTest, affected streaming checks and dependency cleanliness. Distribution of libjuice binaries requires the applicable MPL notices and access to the corresponding covered source and modifications.

## Reusable dependency changes

The existing patch files contain both general fixes and service adapters. They are not ready-made upstream submissions. Potentially reusable changes include:

| Change | Patch | Existing verification |
| --- | --- | --- |
| HTTP request framing and bounded WebSocket input | `civetweb-http.patch` | Malformed-input and signaling cases in the generated-video service suite |
| Bounded STUN parsing and H.264 access-unit packetization | `libpeer-service.patch` | STUN and RTP cases in `tests/service_core_test.c` |
| Incremental DTLS handshakes | `libpeer-service.patch` | Concurrent viewer and reconnect cases in the browser suite |
| Per-agent relay-only policy | `libjuice-relay.patch` | Relay selection and incorrect-credential cleanup in transport/browser checks |

Keep future general fixes and their regression tests in separate commits from camera integration. Before proposing an existing change upstream, isolate it from external ICE adapters, camera configuration and build policy, and adapt its tests to the upstream harness. Inspect the current upstream version first; it may already solve the problem. Follow the shared authorization policy before preparing an upstream branch or PR.

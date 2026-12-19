# Third-party notices

Project code is licensed under GPL-3.0-only. Dependencies retain their original copyright and license terms. Source notices remain in the pinned dependency tree; copies of the primary license texts are in `licenses/`. Preserve these notices when distributing a binary. These license selections do not relicense upstream files.

| Component | Pinned revision | License selection / notice |
| --- | --- | --- |
| [CivetWeb](https://github.com/civetweb/civetweb) | `588860e30721bf5453b0440c390865a8e85dcae5` | [MIT and included component notices](licenses/civetweb.md); HTTP/WebSocket support, without SSL, CGI or Lua |
| [cJSON](https://github.com/DaveGamble/cJSON) | `203a0dec6ff06e3842fa23a1bc9825aecf56b381` | [MIT](licenses/cjson.txt), copyright Dave Gamble and contributors |
| [libjuice](https://github.com/paullouisageneau/libjuice) | `9924b454794e00237192c799b7d07d9c7b00af2e` (v1.7.6) | [MPL-2.0](licenses/libjuice.txt); native ICE/STUN/TURN transport |
| [libpeer](https://github.com/sepfy/libpeer) | `5b849de378545c31d34759a145413846953e1366` | [MIT](licenses/libpeer.txt), copyright sepfy |
| [libsrtp](https://github.com/cisco/libsrtp) | `90d05bf8980d16e4ac3f16c19b77e296c4bc207b` | [BSD-style license](licenses/libsrtp.txt), copyright Cisco and contributors |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) | `0fe989b6b514192783c469039edd325fd0989806` | [Apache-2.0 option](licenses/mbedtls.txt) of its dual license |
| [TF-PSA-Crypto](https://github.com/Mbed-TLS/TF-PSA-Crypto) | `29160dd877d29658279fd683b2ae57b320ddcf09` | [Apache-2.0 option](licenses/tf-psa-crypto.txt) of its dual license |
| [mldsa-native](https://github.com/Mbed-TLS/mldsa-native) | `5772b4f4a0105694b1203abb582273f78fa951b7` | [Per-file terms and alternatives](licenses/mldsa-native.txt); Apache-2.0 selected where offered |

Mbed TLS framework scripts are build tools under the licenses in their pinned trees. Crypto sources also carry file-specific attribution, including Everest and p256-m; retain those source headers. Any release packaging must carry the notices for the exact compiled dependency set and any linked runtime libraries.

The software snapshot helper dynamically links FFmpeg's libavcodec/libavutil and libjpeg-turbo's libjpeg on the target. The hardware snapshot helper dynamically links GStreamer. The service can also invoke the external FFmpeg executable as a fallback. These libraries and executable are supplied by the target system, rather than bundled in this repository. Their build-specific licenses and notices remain applicable when packaged by the distribution.

Host builds link the system [OpenSSL](https://github.com/openssl/openssl) crypto library through libSRTP by default. OpenSSL 3 is Apache-2.0 licensed; its package's license and notices must accompany distributions that bundle it. Target OpenSSL is optional for cross-builds.

libjuice and the modifications in `cmake/patches/libjuice-relay.patch` remain MPL-2.0 covered. Binary distributions must provide the applicable MPL notices and access to the corresponding covered source and modifications. The surrounding camera application is licensed under GPL-3.0-only; this does not relicense libjuice. The pinned source and build patch are included in this repository's source distribution.

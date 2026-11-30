#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
git submodule update --init third_party/libpeer third_party/civetweb third_party/libjuice
git -C third_party/libpeer submodule update --init third_party/libsrtp third_party/mbedtls third_party/cJSON
git -C third_party/libpeer/third_party/mbedtls submodule update --init --recursive

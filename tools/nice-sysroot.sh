#!/bin/sh
# Download an ARMv7 build sysroot without installing target packages on the host.
# This is a cross-build fixture, not a printer runtime or a firmware package.
set -eu
root=${1:?Usage: tools/nice-sysroot.sh BUILD_DIRECTORY}
mkdir -p "$root"
root=$(cd "$root" && pwd)
mkdir -p "$root/apt/lists/partial" "$root/apt/archives/partial" "$root/root"
touch "$root/apt/status"
printf '%s\n' 'deb [arch=armhf signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://ports.ubuntu.com/ubuntu-ports noble main universe' > "$root/apt/sources.list"
apt_run() {
  apt-get -o APT::Architecture=armhf -o Dir::Etc::sourcelist="$root/apt/sources.list" \
    -o Dir::Etc::sourceparts=- -o Dir::State::status="$root/apt/status" \
    -o Dir::State::lists="$root/apt/lists" -o Dir::Cache::archives="$root/apt/archives" \
    -o Debug::NoLocking=1 "$@"
}
apt_run update
apt_run --download-only --no-install-recommends --assume-yes install libnice-dev
for package in "$root/apt/archives/"*.deb; do dpkg-deb -x "$package" "$root/root"; done
# Debian's development symlinks can be absolute; constrain them to this sysroot.
python3 - "$root/root" <<'PY'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
for p in root.rglob('*'):
    if p.is_symlink() and str(p.readlink()).startswith('/'):
        dest = root / str(p.readlink()).lstrip('/')
        p.unlink()
        p.symlink_to(dest)
PY
printf 'Sysroot: %s/root\n' "$root"

# Camera pull requests

Resolve the shared K2 Unlocked checkout through [README.md](README.md). Read its `.agents/pull-requests.md`, `docs/development/pull-requests.md`, privacy policy and PR template. They own PR formatting, review follow-up and owner-only merging.

Verify `origin` identifies this standalone camera repository and discover its default branch. Run the host build, ARMv7 cross-build and CTest checks from `docs/development/README.md`. For service runtime changes, also run `tests/service_smoke.py --binary <HOST_BINARY> --browser`. Separate build evidence from hardware playback evidence. Keep services running during isolated build checks; firmware installation is outside this repository.

Check dependency pins, patches and license notices whenever dependencies change. Follow [upstream.md](upstream.md). Never publish local printer evidence or claim a build qualifies a printer model.

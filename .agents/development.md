# Camera development and verification

Verify `origin` is `carmanspb/k2-unlocked-camera`. Target `develop` for standalone PRs and the dependency branch for stacked work. Promote `develop` to `main` through a separate owner-reviewed PR. Follow the shared PR policy through the root [AGENTS.md](../AGENTS.md) and the [shared K2 Unlocked package release pipeline](https://github.com/carmanspb/k2-unlocked/blob/develop/docs/development/package-releases.md).

Use the [development guide](../docs/development/README.md) for host builds, CTest, ARMv7 cross-builds and formatting. For service runtime changes, also run its generated-video browser suite. Keep automated results separate from physical-camera and printer playback verification. Use isolated builds without restarting running services. The [CI workflow](../.github/workflows/build.yml) defines the required checks.

Keep build outputs under `build/` and non-secret personal configuration and output under ignored `local/`. Keep credentials and private printer evidence outside the checkout. Update the [API](../docs/api/README.md) and [configuration](../docs/configuration.md) references when their contracts change.

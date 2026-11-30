# Contributing

This repository owns the camera service, its client API and native streaming implementation. Firmware assembly belongs to K2 Unlocked; Creality-specific signaling belongs to the Creality Bridge.

Use the shared [contribution guide](https://github.com/carmanspb/k2-unlocked/blob/main/CONTRIBUTING.md), [PR format](https://github.com/carmanspb/k2-unlocked/blob/main/docs/development/pull-requests.md) and [privacy policy](https://github.com/carmanspb/k2-unlocked/blob/main/docs/development/documentation-privacy.md).

For local work, follow [development](docs/development/README.md): bootstrap pinned dependencies, use the build presets, and run the host tests and ARM build. Changes to streaming or signaling also need generated-video browser checks. Update the [API reference](docs/api/README.md) and [configuration reference](docs/configuration.md) when their contracts change.

Keep generated binaries and build trees under `build/`; keep personal configuration and output under ignored `local/`. Preserve dependency checkouts and notices. Carry dependency fixes as documented [build-copy patches](docs/development/dependencies.md).

Agent-specific instructions are routed through [AGENTS.md](AGENTS.md) and `.agents/`.

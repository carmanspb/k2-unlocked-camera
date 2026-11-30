# Dependency maintenance

libpeer, libjuice and CivetWeb are pinned upstream dependencies, not parents of this repository. Preserve their submodule history, source notices and licenses. Keep local changes in `cmake/patches/`, apply them only to build-directory copies, and record the upstream revision and purpose in `docs/development/dependencies.md`.

For updates, inspect upstream contribution instructions, source changes and dependency licenses. Update the pin and patches on a task branch; remove patches already accepted upstream. Run host and ARMv7 builds, CTest and relevant streaming checks before opening a component PR through shared policy.

Keep general fixes and their tests separate from camera configuration and firmware policy. Flag reusable fixes to the owner and follow the shared upstream authorization rules.

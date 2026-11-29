# Dependency maintenance

libpeer, libjuice and CivetWeb are pinned upstream dependencies, not parents of this repository. Preserve their submodule history, source notices and licenses. Keep local changes in `cmake/patches/`, apply them only to build-directory copies, and record the upstream revision and purpose in `docs/development/dependencies.md`.

For updates, inspect upstream contribution instructions, source changes and dependency licenses. Update the pin and patches on a task branch; remove patches already accepted upstream. Run host and ARMv7 builds, CTest and relevant streaming checks before opening a component PR through shared policy.

Keep general fixes independently reusable. An upstream PR or issue requires explicit owner authorization. When authorized, prepare it from the upstream target with only the general fixes and tests; follow its contribution requirements and the shared review loop. Component configuration and firmware policy do not belong in upstream patches.

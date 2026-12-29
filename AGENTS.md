# AGENTS.md

Portable C firmware code for VSCP nodes. The shared sources are in [src](src), the documentation of every module in [docs](docs), and the host unit tests in [tests](tests).

## Working guidelines
- After changing one of these files in `src/`, run `tools/arduino-sync-library.sh` and commit the copies it makes in `arduino/VscpFirmware/src/`: `vscp-firmware-level2.c`, `vscp-firmware-level2.h`, `vscp-firmware-helper.c`, `vscp-firmware-helper.h`, `vscp.h`, `vscp-class.h`, `vscp-type.h`, `vscp-aes.h`. The Arduino library must hold its own copies, and the Tests workflow fails ("Library sources match src/" and the Arduino library host test) when they differ from `src/`. `tools/arduino-sync-library.sh --check` only checks.
- Add every change to the **Unreleased** section of [README_CHANGES.md](README_CHANGES.md).
- When a change alters how a module is used, update its page in [docs](docs).

## Validation
- Unit tests: `cmake -S tests -B <build dir>`, `cmake --build <build dir>`, `ctest --test-dir <build dir>`. See [tests/README.md](tests/README.md).
- Arduino library: `tests/arduino/run.sh`.

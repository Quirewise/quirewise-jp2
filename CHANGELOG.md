# Changelog

All notable changes to this project are documented here. The format follows
Keep a Changelog and the project adheres to Semantic Versioning.

## [Unreleased]

## [0.9.0] - 2025-12-08

First release as a standalone repository; extracted from `quirewise-base`.

### Added

- Public C API in the `qwjp2_` namespace: `qwjp2_probe`, `qwjp2_decode`,
  `qwjp2_decode_status`, `qwjp2_decode_reduced`, `qwjp2_validate_structure`,
  `qwjp2_free`, `qwjp2_abi_version`.
- `QwJp2Image` with pixels/size/width/height/channels, replacing the host
  package's page view.
- `jp2cmd` command line tool (`info`, `decode` to PGM/PPM).
- CMake package config and install rules.
- Robustness suite over truncations and mutations.
- CLI test against an OpenJPEG-produced reference stream with a byte-exact PGM.

### Changed

- The status-code path (`qwjp2_decode_status`) is kept alongside the simple
  1/0 path so callers can still distinguish unsupported input from a
  resource-limit rejection.
- The decoding internals keep their status codes in a private header; the
  public API no longer depends on `quirewise-base`.

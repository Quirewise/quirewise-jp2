# Changelog

## 0.14.0 - 2026-12-14

- Decode baseline JP2 images that also list JPX compatibility brands.
  A JPX major brand still reports unsupported. The regression test checks
  that the extra compatibility entries preserve the decoded pixels.

## 0.13.0 - 2026-12-11

- Add the cmyk_4comp_8x8.j2k fixture (SIZ 4 components, no alpha, COD/QCD/
  SOT) and assert that both qwjp2_decode and qwjp2_decode_status report
  QW_STATUS_ERR_UNSUPPORTED, locking the CMYK-shape error code.


## 0.12.0 - 2026-12-11

- A four-component codestream without an alpha channel (the shape a
  CMYK JPEG2000 has) is now rejected with QW_STATUS_ERR_UNSUPPORTED at
  the colour-model check instead of QW_STATUS_ERR_INVALID_ARGUMENT, so
  callers can classify it as an unsupported feature rather than bad
  input. The decoder itself still supports Y8/RGB24/RGBA32 only.


## 0.11.0 - 2026-12-11

- Implement qwjp2_decode_status(), which the public header declared but no
  translation unit defined (consumers got a link error). Covered by the
  alpha test for success, truncation and NULL input.


## 0.10.0 - 2026-12-10

- Alpha channels: a JP2 container whose channel definition (cdef) declares a
  colour/alpha layout now decodes to RGBA32 instead of compositing alpha
  over white. Adds jp2_alpha_test and an alpha fixture. Consumers that only
  understand RGB24 need to handle the new kind.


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

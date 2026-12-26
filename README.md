# Quirewise JP2

A standalone **JPEG 2000 decoder** in ISO C11, with **zero dependencies**.

Seventh package in the [Quirewise](https://github.com/Quirewise) codec family.
It was the last codec still living inside `quirewise-base`, where it served the
PDF reader's JPX images.

## Scope

| Feature | Status |
|---|---|
| JP2 container (ISO/IEC 15444-1) and raw codestream (SOC) | yes |
| Tile/partition layout, precincts, packed headers | yes |
| Progressions: LRCP, RLCP, RPCL, PCRL, CPRL | yes |
| Tier-1 MQ arithmetic decoding | yes |
| Wavelets: 5/3 reversible, 9/7 irreversible | yes |
| Output | 8-bit grayscale or RGB24 |
| Resolution reduction (half/quarter/...) | yes (`qwjp2_decode_reduced`) |
| Structural validation without decoding | yes (`qwjp2_validate_structure`) |
| Encoding | not provided |
| ICC/palette/channel compositing beyond the common cases | partial |
| Multiple resolution levels baked into the output | first level only |

Limits are deliberate: 32768 pixels per side and 2,000,000 decoded pixels.
Inputs beyond that return a resource-limit status instead of allocating.

## API

```c
#include "quirewise/jp2/jp2.h"

QwJp2Image image;
if (!qwjp2_decode(data, size, &image)) { /* reject */ }
/* image.pixels: width * height * channels bytes */
qwjp2_free(&image);

/* keep the failure distinction when it matters */
int rc = qwjp2_decode_status(data, size, &image);
```

The ABI is versioned through `QUIREWISE_JP2_ABI_VERSION` / `qwjp2_abi_version()`.

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Command line tool

```sh
jp2cmd info photo.jp2          # prints "<width> <height> <channels>"
jp2cmd decode photo.jp2 out.ppm
jp2cmd --version
```

Exit codes: `0` ok, `2` usage, `4` format, `5` io, `6` resource.

## Tests

| Suite | What it proves |
|---|---|
| `quirewise_jp2_{mq,dwt,tier1_model,tier1_decoder}_test` | the arithmetic coder, both wavelets, and tier-1 model/decoder against reference vectors |
| `quirewise_jp2_{packed_headers,packet_header,packet_body,packet_progression}_test` | container/codestream parsing, precinct packing, five progressions |
| `quirewise_jp2_fuzz_smoke` | truncations and mutations never crash and never return pixels on failure |
| `quirewise_jp2_tool` | the CLI decodes the OpenJPEG-produced reference stream to a byte-exact PGM and reports matching dimensions |

## Licence

Apache-2.0. See [LICENSE](LICENSE) and [SECURITY.md](SECURITY.md).

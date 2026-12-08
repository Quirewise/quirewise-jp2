# Test data provenance

Fixtures for `quirewise_jp2_fuzz_smoke` and `quirewise_jp2_tool`. Test inputs
only; nothing here is installed, exported or shipped in the release packages.

## `jp2/sample.jp2`, `jp2/sample.pgm`

`sample.jp2` is a 32x24 grayscale JPEG 2000 codestream (9/7 wavelet, one
resolution level) produced with OpenJPEG during Quirewise development. It was
already used as a decoder reference fixture in the host package. `sample.pgm`
is the expected 8-bit grayscale raster (rendered as binary PGM by this
package's fixture tooling), so the CLI test can compare pixel data.

## `jp2/gray53_13x17.jp2`, `jp2/rgb_u1.jp2`

Additional OpenJPEG-authored streams (5/3 reversible wavelet at an odd 13x17
size, and an RGB codestream with unsigned samples). They stay available for
manual checks and future regression cases.

No third-party photographs are used; all payloads are synthetic patterns.

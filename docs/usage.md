# Using quirewise-jp2

## Add it to a CMake project

```cmake
find_package(QuirewiseJp2 0.9 CONFIG REQUIRED)
target_link_libraries(my_tool PRIVATE Quirewise::Jp2)
```

## Decode

```c
#include "quirewise/jp2/jp2.h"

QwJp2Image image;
if (!qwjp2_decode(data, size, &image)) {
    return 0;               /* malformed, unsupported, or over the limits */
}
/* image.pixels: width * height * channels (1 or 3) bytes, row-major */
qwjp2_free(&image);
```

## Keep the failure reason

```c
int rc = qwjp2_decode_status(data, size, &image);
if (rc != 0) {
    /* rc == QW_STATUS_ERR_RESOURCE_LIMIT (-11): too large, not malformed */
}
```

The status values match the historical quirewise-base codes, so existing
scoreboards keep their meaning.

## Fast validation

`qwjp2_validate_structure` parses the container and codestream markers without
decoding pixels and returns 0 on success. It is what the image package's
coverage fuzzer uses to separate "malformed" from "decoded but rejected".

## Limits

- 32768 pixels per side, 2,000,000 decoded pixels.
- Resolution reduction decodes a lower level (1 = half size, 2 = quarter).

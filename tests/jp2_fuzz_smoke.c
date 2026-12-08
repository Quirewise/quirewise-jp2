/*
 * Robustness smoke test: truncated and mutated JPEG 2000 streams must never
 * crash, and a failed decode must not hand back an image.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/jp2/jp2.h"

static int failures = 0;

#define CHECK(cond, message)                                                 \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", message, __FILE__,        \
                    __LINE__);                                               \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static unsigned char *slurp(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    unsigned char *data;
    long length;
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)length);
    if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        data = NULL;
    }
    fclose(file);
    if (data != NULL) {
        *out_size = (size_t)length;
    }
    return data;
}

static uint32_t rng_state = 0x2545F491u;

static uint32_t rng_next(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void decode_once(const unsigned char *data, size_t size) {
    QwPageImage image;
    if (qwjp2_decode(data, size, &image) == QW_STATUS_OK) {
        CHECK(image.data != NULL, "successful decode returns pixels");
        CHECK(image.width > 0u && image.height > 0u, "decoded dimensions");
        CHECK(image.kind == QW_PAGE_IMAGE_GRAY8 ||
              image.kind == QW_PAGE_IMAGE_RGB24,
          "channel count");
        CHECK(image.size ==
                  (size_t)image.width * image.height *
                      (image.kind == QW_PAGE_IMAGE_RGB24 ? 3u : 1u),
              "pixel buffer size matches dimensions");
        qwjp2_free(&image);
    } else {
        CHECK(image.data == NULL, "failed decode returns no pixels");
    }
}

int main(int argc, char **argv) {
    const char *directory = getenv("QW_JP2_DATA_DIR");
    char path[1024];
    size_t size = 0, truncation;
    unsigned char *data;
    uint32_t round, rounds = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 128u;

    if (directory == NULL || directory[0] == '\0') {
        directory = "tests/data/jp2";
    }
    CHECK(qwjp2_abi_version() == QUIREWISE_JP2_ABI_VERSION, "abi version");
    snprintf(path, sizeof(path), "%s/sample.jp2", directory);
    data = slurp(path, &size);
    CHECK(data != NULL, "fixture readable");
    if (data == NULL) {
        return 1;
    }
    for (truncation = 1; truncation < size; truncation++) {
        decode_once(data, truncation);
    }
    for (round = 0; round < rounds; round++) {
        size_t index = (size_t)(rng_next() % (uint32_t)size);
        unsigned char saved = data[index];
        data[index] = (unsigned char)(saved ^ (unsigned char)(rng_next() | 1u));
        decode_once(data, size);
        data[index] = saved;
    }
    free(data);
    if (failures != 0) {
        fprintf(stderr, "%d jp2 robustness check(s) failed\n", failures);
        return 1;
    }
    printf("jp2 robustness checks passed\n");
    return 0;
}

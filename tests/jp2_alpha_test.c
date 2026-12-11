#include "quirewise/jp2/jp2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void check(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "jp2_alpha_test: %s\n", message);
        ++failures;
    }
}

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    unsigned char *data;
    long length;
    if (file == NULL) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)length);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

int main(void) {
    const char *dir = getenv("QW_JP2_DATA_DIR");
    char path[1024];
    size_t size = 0u;
    unsigned char *data;
    QwPageImage image;

    if (dir == NULL) dir = "tests/data/jp2";
    snprintf(path, sizeof(path), "%s/alpha_rgba_64x64.jp2", dir);
    data = read_file(path, &size);
    check(data != NULL, "alpha fixture opens");
    if (data == NULL) return 1;

    memset(&image, 0, sizeof(image));
    check(qwjp2_decode(data, size, &image) == QW_STATUS_OK,
          "alpha codestream decodes");
    check(image.kind == QW_PAGE_IMAGE_RGBA32, "RGBA32 kind");
    check(image.width == 64u && image.height == 64u, "dimensions");
    check(image.size == (size_t)64u * 64u * 4u, "size covers four channels");
    if (image.data != NULL && image.size >= 4u) {
        const unsigned char *first = image.data;
        const unsigned char *last = image.data + (size_t)64u * 64u * 4u - 4u;
        check(first[0] == 255u && first[1] == 0u && first[2] == 0u,
              "top-left pixel is red");
        check(first[3] == 255u, "top-left alpha is opaque");
        check(last[3] == 64u, "bottom-right alpha is translucent");
    }
    qwjp2_free(&image);

    memset(&image, 0, sizeof(image));
    check(qwjp2_decode_status(data, size, &image) == 0,
          "decode_status reports 0 for a decodable codestream");
    check(image.kind == QW_PAGE_IMAGE_RGBA32, "decode_status keeps the kind");
    qwjp2_free(&image);

    check(qwjp2_decode_status(data, 2u, &image) != 0,
          "decode_status rejects a truncated codestream");
    check(qwjp2_decode_status(NULL, size, &image) != 0,
          "decode_status rejects a NULL buffer");

    free(data);

    /* A four-component codestream without an alpha channel is the shape a
     * CMYK JPEG2000 has. The decoder supports Y8/RGB24/RGBA32 only, so this
     * must be reported as UNSUPPORTED, not as malformed input. */
    snprintf(path, sizeof(path), "%s/cmyk_4comp_8x8.j2k", dir);
    data = read_file(path, &size);
    check(data != NULL, "cmyk fixture opens");
    if (data != NULL) {
        check(qwjp2_probe(data, size) == QW_STATUS_OK,
              "cmyk codestream probes as JPEG2000");
        memset(&image, 0, sizeof(image));
        check(qwjp2_decode_status(data, size, &image) ==
                  QW_STATUS_ERR_UNSUPPORTED,
              "4-component CMYK-shaped codestream reports UNSUPPORTED");
        check(qwjp2_decode(data, size, &image) ==
                  QW_STATUS_ERR_UNSUPPORTED,
              "qwjp2_decode reports UNSUPPORTED for CMYK shape");
        free(data);
    }

    if (failures != 0) {
        fprintf(stderr, "jp2_alpha_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("jp2_alpha_test: ok\n");
    return 0;
}

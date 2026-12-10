/*
 * jp2cmd: decode the first image of a JPEG 2000 file to binary PGM/PPM.
 *
 *   jp2cmd info <in.jp2>
 *   jp2cmd decode <in.jp2> <out.pgm|out.ppm>
 *   jp2cmd --version
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/jp2/jp2.h"

enum {
    JP2_EXIT_OK = 0,
    JP2_EXIT_USAGE = 2,
    JP2_EXIT_FORMAT = 4,
    JP2_EXIT_IO = 5,
    JP2_EXIT_RESOURCE = 6
};

static unsigned char *read_all(const char *path, size_t *out_size) {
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
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc(length > 0 ? (size_t)length : 1u);
    if (data != NULL && length > 0 &&
        fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        data = NULL;
    }
    fclose(file);
    if (data != NULL) {
        *out_size = (size_t)length;
    }
    return data;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("jp2cmd 0.9.0 (abi %u)\n", (unsigned)qwjp2_abi_version());
        return JP2_EXIT_OK;
    }
    if (argc == 3 && strcmp(argv[1], "info") == 0) {
        size_t size = 0;
        unsigned char *data = read_all(argv[2], &size);
        QwPageImage image;
        if (data == NULL) {
            fprintf(stderr, "jp2cmd: cannot read %s\n", argv[2]);
            return JP2_EXIT_IO;
        }
        {
            QwStatus st = qwjp2_decode(data, size, &image);
            if (st != QW_STATUS_OK) {
                free(data);
                fprintf(stderr, "jp2cmd: cannot decode %s (%d)\n", argv[2], (int)st);
                return JP2_EXIT_FORMAT;
            }
        }
        printf("%u %u %d\n", image.width, image.height,
               image.kind == QW_PAGE_IMAGE_RGBA32
                   ? 4
                   : (image.kind == QW_PAGE_IMAGE_RGB24 ? 3 : 1));
        qwjp2_free(&image);
        free(data);
        return JP2_EXIT_OK;
    }
    if (argc == 4 && strcmp(argv[1], "decode") == 0) {
        size_t size = 0;
        unsigned char *data = read_all(argv[2], &size);
        QwPageImage image;
        char header[64];
        size_t header_size;
        FILE *out;
        if (data == NULL) {
            fprintf(stderr, "jp2cmd: cannot read %s\n", argv[2]);
            return JP2_EXIT_IO;
        }
        if (qwjp2_decode(data, size, &image) != QW_STATUS_OK) {
            free(data);
            fprintf(stderr, "jp2cmd: cannot decode %s\n", argv[2]);
            return JP2_EXIT_FORMAT;
        }
        free(data);
        header_size = (size_t)snprintf(
            header, sizeof(header), "P%c\n%u %u\n255\n",
            image.kind == 3 ? '6' : '5', image.width, image.height);
        out = fopen(argv[3], "wb");
        if (out == NULL) {
            qwjp2_free(&image);
            return JP2_EXIT_IO;
        }
        if (fwrite(header, 1, header_size, out) != header_size ||
            fwrite(image.data, 1, image.size, out) != image.size ||
            fclose(out) != 0) {
            qwjp2_free(&image);
            fprintf(stderr, "jp2cmd: write failed\n");
            return JP2_EXIT_IO;
        }
        qwjp2_free(&image);
        return JP2_EXIT_OK;
    }
    fprintf(stderr,
            "usage: jp2cmd info <in.jp2>\n"
            "       jp2cmd decode <in.jp2> <out.pgm|out.ppm>\n"
            "       jp2cmd --version\n");
    return JP2_EXIT_USAGE;
}

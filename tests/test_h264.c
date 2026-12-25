/* Checks that the size of a picture is read correctly. The headers were made with x264, which Steam uses too. */
#include "h264.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int Failures;

static void Expect(const char *name, const uint8_t *data, size_t size, bool found, int width, int height) {
    int w = 0, h = 0;
    /* A copy of exactly this size, so that reading too far is noticed */
    uint8_t *copy = malloc(size);
    memcpy(copy, data, size);
    const bool result = H264PictureSize(copy, size, &w, &h);
    free(copy);
    const bool right = result == found && (!found || (w == width && h == height));
    printf("  %s %s: %dx%d\n", right ? "ok  " : "FAIL", name, w, h);
    if (!right) Failures++;
}

int main(void) {
    static const uint8_t from960By540[] = {
            0x00, 0x00, 0x01, 0x67, 0x4d, 0x40, 0x1f, 0xda, 0x03, 0xc0, 0x45, 0xfb, 0xc0, 0x44, 0x00, 0x00,
            0x03, 0x00, 0x04, 0x00, 0x00, 0x03, 0x00, 0xf2, 0x3c, 0x60, 0xca, 0x80};
    static const uint8_t from222By120[] = {
            0x00, 0x00, 0x01, 0x67, 0x4d, 0x40, 0x0c, 0xda, 0x0e, 0x11, 0xea, 0x5c, 0x04, 0x40, 0x00, 0x00,
            0x03, 0x00, 0x40, 0x00, 0x00, 0x0f, 0x23, 0xc5, 0x0a, 0xa8};
    static const uint8_t from1280By720[] = {
            0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x1f, 0xac, 0xb4, 0x02, 0x80, 0x2d, 0xd8, 0x08, 0x80, 0x00,
            0x00, 0x03, 0x00, 0x80, 0x00, 0x00, 0x1e, 0x47, 0x8c, 0x19, 0x50};
    Expect("960x540, main profile", from960By540, sizeof(from960By540), true, 960, 540);
    Expect("222x120, main profile", from222By120, sizeof(from222By120), true, 222, 120);
    Expect("1280x720, high profile", from1280By720, sizeof(from1280By720), true, 1280, 720);
    Expect("cut short", from960By540, 9, false, 0, 0);
    static const uint8_t picture[] = {0, 0, 0, 1, 0x65, 0x88, 0x84, 0, 0, 1, 0x67, 1, 2, 3, 4, 5, 6};
    Expect("no header", picture, sizeof(picture), false, 0, 0);
    for (int i = 0; i < 200000; i++) {
        uint8_t noise[64] = {0, 0, 1, 0x67};
        for (size_t k = 4; k < sizeof(noise); k++) noise[k] = (uint8_t) rand();
        const size_t size = 4 + (size_t) (i % 60);
        uint8_t *copy = malloc(size);
        memcpy(copy, noise, size);
        int w, h;
        if (H264PictureSize(copy, size, &w, &h) && (w <= 0 || h <= 0)) Failures++;
        free(copy);
    }
    printf("%s\n", Failures == 0 ? "All good" : "Something failed");
    return Failures != 0;
}

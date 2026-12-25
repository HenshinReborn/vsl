/* The stream's picture: the console's own H.264 decoder writes straight into textures. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <ihslib/video.h>

#define SCREEN_W 960
#define SCREEN_H 544
/* The most that the console's decoder is asked to do. The computer may send other sizes than requested. */
#define PICTURE_MAX_W 1280
#define PICTURE_MAX_H 720

extern const IHS_StreamVideoCallbacks PictureCallbacks;

typedef struct PictureNumbers {
    int width, height;
    /* Over the last second */
    int fps, decodeMs;
    unsigned errors;
    /* Since the last new picture, or since the stream began */
    unsigned ageMs;
} PictureNumbers;

/** Makes room for pictures up to this size. Call on the main thread, before the session starts. */
bool PictureReserve(int width, int height);
/** Call on the main thread, after the session is gone. */
void PictureRelease(void);

/** @return false while there is nothing to draw yet */
bool PictureDraw(void);
/** Where on the screen the picture is */
void PictureArea(float *x, float *y, float *w, float *h);
void PictureGetNumbers(PictureNumbers *out);

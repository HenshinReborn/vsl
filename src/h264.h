/* Reads the size of the picture from an H.264 stream. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Looks for a sequence parameter set among the first units of a frame, in the form with start codes.
 * @return false if there is none, or if it makes no sense */
bool H264PictureSize(const uint8_t *data, size_t size, int *width, int *height);

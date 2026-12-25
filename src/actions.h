/* What a button or a touch corner can do on the computer. */
#pragma once

#include <stdint.h>

/* Bits of the gamepad's button word, in the order of SDL's game controller buttons */
enum {
    PAD_A = 1 << 0,
    PAD_B = 1 << 1,
    PAD_X = 1 << 2,
    PAD_Y = 1 << 3,
    PAD_BACK = 1 << 4,
    PAD_GUIDE = 1 << 5,
    PAD_START = 1 << 6,
    PAD_LEFT_STICK = 1 << 7,
    PAD_RIGHT_STICK = 1 << 8,
    PAD_LEFT_SHOULDER = 1 << 9,
    PAD_RIGHT_SHOULDER = 1 << 10,
    PAD_UP = 1 << 11,
    PAD_DOWN = 1 << 12,
    PAD_LEFT = 1 << 13,
    PAD_RIGHT = 1 << 14,
};

typedef struct ActionInfo {
    /* Written to the settings file, so these must not change */
    const char *id;
    const char *label;
    uint16_t pad;
    uint8_t leftTrigger, rightTrigger;
    /* An IHS_StreamInputMouseButton, or 0 */
    uint8_t mouse;
    /* USB keyboard codes, pressed in this order. 0 for none. */
    uint8_t keys[2];
} ActionInfo;

extern const ActionInfo Actions[];
extern const int ActionCount;

/** @return an index into Actions; 0, which does nothing, for an unknown id */
int ActionByName(const char *id);

typedef struct SpotInfo {
    const char *id;
    const char *label;
    const char *defaultAction;
} SpotInfo;

extern const SpotInfo Spots[];

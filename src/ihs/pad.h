/* The gamepad the computer sees. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <ihslib/hid.h>

typedef struct PadState {
    /* PAD_ bits from actions.h */
    uint16_t buttons;
    /* -32768 to 32767, right and down are positive */
    int16_t leftX, leftY, rightX, rightY;
    /* 0 to 32767 */
    int16_t leftTrigger, rightTrigger;
} PadState;

IHS_HIDProvider *PadProviderCreate(void);
void PadProviderDestroy(IHS_HIDProvider *provider);

/**
 * Call every frame. Passes the state on if it is new and the computer has opened the pad, and repeats it
 * now and then in case the computer missed something.
 * @param busy the connection is behind, so stick movements are passed on less often
 * @param now in milliseconds
 */
void PadSet(IHS_Session *session, const PadState *state, bool busy, uint64_t now);

/** Whether the computer has opened the pad, though it may still be setting it up */
bool PadIsOpen(void);

/** Whether the computer has opened the pad and asked for its input */
bool PadInUse(void);

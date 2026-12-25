#include "wifi.h"

#include <stdio.h>

#include "actions.h"
#include "journal.h"
#include "store.h"

#define LOOK_EVERY_MS 250

static bool Down;
static int Signal = -1;
static unsigned Returns;
static uint64_t LookedAt, DownSince;

/* Names the buttons, sticks and touch pads in use, in case one of them has to do with it */
static void Describe(const Controls *controls, char *out, size_t size) {
    static const struct {
        uint32_t key;
        Spot spot;
    } names[] = {
            {KEY_CROSS, SPOT_CROSS}, {KEY_CIRCLE, SPOT_CIRCLE}, {KEY_SQUARE, SPOT_SQUARE},
            {KEY_TRIANGLE, SPOT_TRIANGLE}, {KEY_UP, SPOT_UP}, {KEY_DOWN, SPOT_DOWN}, {KEY_LEFT, SPOT_LEFT},
            {KEY_RIGHT, SPOT_RIGHT}, {KEY_L, SPOT_L}, {KEY_R, SPOT_R}, {KEY_SELECT, SPOT_SELECT},
            {KEY_START, SPOT_START},
    };
    size_t at = 0;
    out[0] = '\0';
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && at < size; i++) {
        if (controls->keys & names[i].key) at += (size_t) snprintf(out + at, size - at, " %s", Spots[names[i].spot].id);
    }
    if (at < size && (controls->leftX != 0 || controls->leftY != 0)) {
        at += (size_t) snprintf(out + at, size - at, " left-stick");
    }
    if (at < size && (controls->rightX != 0 || controls->rightY != 0)) {
        at += (size_t) snprintf(out + at, size - at, " right-stick");
    }
    if (at < size) snprintf(out + at, size - at, ", %d fingers on the rear pad", controls->rearCount);
}

static const char *Reason(int code) {
    switch ((unsigned) code) {
        case 0x80412116:
            return "the access point ended the connection";
        case 0x80412117:
            return "the access point could no longer be heard";
        default:
            return "see the code";
    }
}

void WifiUpdate(const Controls *controls) {
    const uint64_t now = OsMillis();
    if (LookedAt != 0 && now - LookedAt < LOOK_EVERY_MS) return;
    LookedAt = now;
    int signal = -1;
    const bool up = OsWifi(&signal);
    if (!up && !Down) {
        char held[200];
        Describe(controls, held, sizeof(held));
        Journal("Wi-Fi: gone. The signal was %d%%. In use:%s", Signal, held);
        Down = true;
        DownSince = now;
    } else if (up && Down) {
        Journal("Wi-Fi: back after %u ms, signal %d%%", (unsigned) (now - DownSince), signal);
        Down = false;
        Returns++;
    }
    if (up) Signal = signal;
    const int reason = OsWifiReason();
    if (reason != 0) Journal("Wi-Fi: the console's reason is 0x%08x, %s", (unsigned) reason, Reason(reason));
}

bool WifiIsUp(void) {
    return !Down;
}

int WifiSignal(void) {
    return Signal;
}

unsigned WifiReturns(void) {
    return Returns;
}

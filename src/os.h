/* Everything the app needs from the console itself. os_vita.c is the real thing. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef DATA_DIR
#define DATA_DIR "ux0:data/vsl"
#endif

/** Physical controls, one bit each */
enum {
    KEY_CROSS = 1 << 0,
    KEY_CIRCLE = 1 << 1,
    KEY_SQUARE = 1 << 2,
    KEY_TRIANGLE = 1 << 3,
    KEY_UP = 1 << 4,
    KEY_DOWN = 1 << 5,
    KEY_LEFT = 1 << 6,
    KEY_RIGHT = 1 << 7,
    KEY_L = 1 << 8,
    KEY_R = 1 << 9,
    KEY_SELECT = 1 << 10,
    KEY_START = 1 << 11,
    KEY_PS = 1 << 12,
};

#define MAX_FINGERS 6

typedef struct Finger {
    /* 0 to 1 across the panel */
    float x, y;
    /* Stays the same for as long as the finger is down */
    int id;
} Finger;

typedef struct Controls {
    uint32_t keys;
    /* -1 to 1, right and down are positive */
    float leftX, leftY, rightX, rightY;
    int frontCount, rearCount;
    Finger front[MAX_FINGERS], rear[MAX_FINGERS];
} Controls;

/** @return false if the network could not be started */
bool OsStart(void);
void OsStop(void);

/** Milliseconds since the app started */
uint64_t OsMillis(void);
void OsRandom(void *out, size_t size);
void OsReadControls(Controls *out);
/** Take the PS button from the system in one of several ways, from 1 to PS_WAYS, or give it back with 0 */
#define PS_WAYS 5
void OsHoldPsButton(int way);
/** Call regularly while the screen should stay on */
void OsStayAwake(void);
/** Whether the console is connected to a Wi-Fi network, and how strong the signal is in percent */
bool OsWifi(int *signal);
/* The code that the console gives for the last loss of the Wi-Fi, or 0. Forgets it. */
int OsWifiReason(void);
/** The console's own address, or false when Wi-Fi is off */
bool OsAddress(char *out, size_t size);
void OsMakeDirs(void);
/** Ends the app at once, without cleaning up */
void OsAbandon(void);

/** Opens 48 kHz stereo output that takes `frames` sample pairs at a time. @return negative on failure */
int OsAudioOpen(int frames);
/** Waits until the previous block has been played. `samples` must not change until the next call returns. */
void OsAudioWrite(int port, const int16_t *samples);
void OsAudioClose(int port);

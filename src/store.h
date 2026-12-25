/* Settings and paired computers, kept as plain text in DATA_DIR/settings.txt. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** The places on the console that something can be assigned to */
typedef enum Spot {
    SPOT_CROSS,
    SPOT_CIRCLE,
    SPOT_SQUARE,
    SPOT_TRIANGLE,
    SPOT_UP,
    SPOT_DOWN,
    SPOT_LEFT,
    SPOT_RIGHT,
    SPOT_L,
    SPOT_R,
    SPOT_SELECT,
    SPOT_START,
    SPOT_REAR_TOP_LEFT,
    SPOT_REAR_TOP_RIGHT,
    SPOT_REAR_BOTTOM_LEFT,
    SPOT_REAR_BOTTOM_RIGHT,
    SPOT_PS_ONCE,
    SPOT_PS_TWICE,
    SPOT_PS_THRICE,
    SPOT_CHORD,
    SPOT_COUNT
} Spot;

/** How much of the rear pad reacts to a touch */
enum { REAR_OFF, REAR_SMALL, REAR_LARGE };
/** What the front touch screen does. Direct: the pointer jumps to the finger. The others work like the touch pad
 * of a laptop, at different speeds. */
enum { FRONT_OFF, FRONT_DIRECT, FRONT_SLOW, FRONT_MEDIUM, FRONT_FAST };

#define MAX_PAIRED 8

typedef struct PairedHost {
    uint64_t clientId;
    uint64_t steamId;
    uint8_t key[32];
} PairedHost;

typedef struct Store {
    /* How this console introduces itself to Steam. Made up once. */
    uint64_t deviceId;
    uint8_t deviceKey[32];

    int width, height;
    int megabits;
    int fps;
    int soundDelayMs;
    /* One of REAR_ */
    int rearPad;
    /* One of FRONT_ */
    int frontScreen;
    /* How the PS button is taken from the system, see OsHoldPsButton */
    int psWay;
    bool sound;
    bool showNumbers;
    /* Indexes into the action table, see actions.h */
    int bindings[SPOT_COUNT];

    int pairedCount;
    PairedHost paired[MAX_PAIRED];
} Store;

extern Store Settings;

void StoreLoad(void);
/** The app was called Homestream up to 0.10. Takes over the folder from then, before anything else uses the new one.
 * @return false if there is one that can't be moved */
bool StoreTakeOver(void);
bool StoreSave(void);
void StoreDefaultBindings(void);

const PairedHost *StoreFindPaired(uint64_t clientId);
void StoreRemember(uint64_t clientId, uint64_t steamId, const uint8_t key[32]);

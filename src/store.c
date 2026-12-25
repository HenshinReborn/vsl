#include "store.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "actions.h"
#include "journal.h"
#include "os.h"

#define FILE_NAME DATA_DIR "/settings.txt"
#define TEMP_NAME DATA_DIR "/settings.new"
#ifndef OLD_DIR
#define OLD_DIR "ux0:data/homestream"
#endif

Store Settings;

typedef struct Number {
    const char *name;
    int *value;
    int fallback, low, high;
} Number;

/* The switches are stored as numbers too, by way of these */
static int Sound, ShowNumbers;

static const Number Numbers[] = {
        {"width", &Settings.width, 960, 480, 1280},
        {"height", &Settings.height, 544, 272, 720},
        {"megabits", &Settings.megabits, 5, 1, 15},
        {"fps", &Settings.fps, 60, 30, 60},
        {"sound-delay", &Settings.soundDelayMs, 120, 40, 300},
        {"rear-pad", &Settings.rearPad, REAR_SMALL, REAR_OFF, REAR_LARGE},
        {"ps-way", &Settings.psWay, 1, 1, PS_WAYS},
        {"sound", &Sound, 1, 0, 1},
        /* The name is from when this was a switch */
        {"front-is-mouse", &Settings.frontScreen, FRONT_DIRECT, FRONT_OFF, FRONT_FAST},
        {"show-numbers", &ShowNumbers, 0, 0, 1},
};
#define NUMBER_COUNT ((int) (sizeof(Numbers) / sizeof(Numbers[0])))

static void WriteHex(char *out, const uint8_t *data, size_t size) {
    for (size_t i = 0; i < size; i++) sprintf(out + i * 2, "%02x", data[i]);
}

static bool ReadHex(uint8_t *out, size_t size, const char *text) {
    if (strlen(text) != size * 2) return false;
    for (size_t i = 0; i < size; i++) {
        unsigned value;
        if (sscanf(text + i * 2, "%2x", &value) != 1) return false;
        out[i] = (uint8_t) value;
    }
    return true;
}

void StoreDefaultBindings(void) {
    for (int i = 0; i < SPOT_COUNT; i++) Settings.bindings[i] = ActionByName(Spots[i].defaultAction);
}

static void ReadPaired(const char *value) {
    PairedHost host;
    char key[65];
    if (Settings.pairedCount == MAX_PAIRED) return;
    if (sscanf(value, "%" SCNx64 " %" SCNu64 " %64s", &host.clientId, &host.steamId, key) != 3) return;
    if (ReadHex(host.key, sizeof(host.key), key)) Settings.paired[Settings.pairedCount++] = host;
}

static void ReadLine(const char *name, const char *value) {
    if (strcmp(name, "device") == 0) {
        Settings.deviceId = strtoull(value, NULL, 16);
    } else if (strcmp(name, "device-key") == 0) {
        /* Checked as a whole after loading */
        if (!ReadHex(Settings.deviceKey, sizeof(Settings.deviceKey), value)) Settings.deviceId = 0;
    } else if (strcmp(name, "paired") == 0) {
        ReadPaired(value);
    } else if (strncmp(name, "button-", 7) == 0) {
        for (int i = 0; i < SPOT_COUNT; i++) {
            if (strcmp(Spots[i].id, name + 7) == 0) Settings.bindings[i] = ActionByName(value);
        }
    } else {
        for (int i = 0; i < NUMBER_COUNT; i++) {
            const Number *n = &Numbers[i];
            const int number = atoi(value);
            if (strcmp(n->name, name) == 0 && number >= n->low && number <= n->high) *n->value = number;
        }
    }
}

void StoreLoad(void) {
    memset(&Settings, 0, sizeof(Settings));
    for (int i = 0; i < NUMBER_COUNT; i++) *Numbers[i].value = Numbers[i].fallback;
    StoreDefaultBindings();

    FILE *file = fopen(FILE_NAME, "r");
    /* Only there if saving was cut off just before the new file got its name */
    if (file == NULL) file = fopen(TEMP_NAME, "r");
    if (file != NULL) {
        char line[256];
        while (fgets(line, sizeof(line), file) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
            char *equals = strchr(line, '=');
            if (equals == NULL) continue;
            *equals = '\0';
            ReadLine(line, equals + 1);
        }
        fclose(file);
    }
    Settings.sound = Sound;
    Settings.showNumbers = ShowNumbers;

    if (Settings.deviceId == 0) {
        OsRandom(&Settings.deviceId, sizeof(Settings.deviceId));
        /* Steam treats these as signed numbers */
        Settings.deviceId &= INT64_MAX;
        OsRandom(Settings.deviceKey, sizeof(Settings.deviceKey));
        /* Keys negotiated by the old identity are no use to the new one */
        Settings.pairedCount = 0;
        StoreSave();
    }
}

bool StoreSave(void) {
    Sound = Settings.sound;
    ShowNumbers = Settings.showNumbers;

    /* Written next to the old file first, so that a crash can't leave half a file */
    FILE *file = fopen(TEMP_NAME, "w");
    if (file == NULL) {
        Journal("Settings: can't write %s", TEMP_NAME);
        return false;
    }
    char key[65];
    fprintf(file, "device=%016" PRIx64 "\n", Settings.deviceId);
    WriteHex(key, Settings.deviceKey, sizeof(Settings.deviceKey));
    fprintf(file, "device-key=%s\n", key);
    for (int i = 0; i < NUMBER_COUNT; i++) fprintf(file, "%s=%d\n", Numbers[i].name, *Numbers[i].value);
    for (int i = 0; i < SPOT_COUNT; i++) {
        fprintf(file, "button-%s=%s\n", Spots[i].id, Actions[Settings.bindings[i]].id);
    }
    for (int i = 0; i < Settings.pairedCount; i++) {
        const PairedHost *host = &Settings.paired[i];
        WriteHex(key, host->key, sizeof(host->key));
        fprintf(file, "paired=%016" PRIx64 " %" PRIu64 " %s\n", host->clientId, host->steamId, key);
    }
    const bool written = !ferror(file);
    if (fclose(file) != 0 || !written) return false;
    /* The console's rename does not replace an existing file */
    remove(FILE_NAME);
    return rename(TEMP_NAME, FILE_NAME) == 0;
}

const PairedHost *StoreFindPaired(uint64_t clientId) {
    for (int i = 0; i < Settings.pairedCount; i++) {
        if (Settings.paired[i].clientId == clientId) return &Settings.paired[i];
    }
    return NULL;
}

void StoreRemember(uint64_t clientId, uint64_t steamId, const uint8_t key[32]) {
    PairedHost *host = (PairedHost *) StoreFindPaired(clientId);
    if (host == NULL) {
        if (Settings.pairedCount == MAX_PAIRED) {
            /* Forget the one paired longest ago */
            memmove(&Settings.paired[0], &Settings.paired[1], sizeof(PairedHost) * (MAX_PAIRED - 1));
            Settings.pairedCount--;
        }
        host = &Settings.paired[Settings.pairedCount++];
    }
    host->clientId = clientId;
    host->steamId = steamId;
    memcpy(host->key, key, sizeof(host->key));
    StoreSave();
}

bool StoreTakeOver(void) {
    struct stat info;
    if (stat(DATA_DIR, &info) == 0 || stat(OLD_DIR, &info) != 0) return true;
    return rename(OLD_DIR, DATA_DIR) == 0;
}

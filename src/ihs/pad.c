/*
 * Part of VSL. Fills in for a backend of ihslib (https://github.com/mariotaku/ihslib) and is
 * under the same licence: LGPL-3.0-or-later.
 *
 * One gamepad that is always there. The messages follow ihslib's SDL backend, which describes a pad
 * to Steam as an SDL game controller. This one says it is a wired Xbox 360 pad.
 */
#include "pad.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "hid/device.h"
#include "hid/provider.h"
#include "ihs_buffer.h"

#define PAD_PATH "sdl://0"
#define PAD_NAME "Xbox 360 Controller"
#define VENDOR_MICROSOFT 0x045e
#define PRODUCT_XBOX_360 0x028e
/* From SDL's list of controller types */
#define TYPE_XBOX_360 31

typedef struct __attribute__((packed)) Report {
    /* Left stick, right stick, triggers */
    int16_t axes[6];
    uint32_t flags;
    uint16_t buttons;
    uint8_t unused[9];
    uint8_t version;
    int16_t motion[6];
    int16_t touch[2];
    uint8_t unused2[4];
} Report;
_Static_assert(sizeof(Report) == 48, "The size is part of the protocol");

typedef struct __attribute__((packed)) Capabilities {
    uint8_t valid;
    uint8_t xinput;
    int32_t type;
    int32_t player;
    uint8_t hidapi;
    uint8_t unused[9];
} Capabilities;
_Static_assert(sizeof(Capabilities) == 20, "The size is part of the protocol");

/* On a busy connection, stick movements are at least this far apart */
#define BUSY_STICK_MS 100

/* Requests for a feature report */
enum { FEATURE_POWER = 0x02, FEATURE_CAPABILITIES = 0x04, FEATURE_SERIAL = 0x07 };
/* Writes */
enum { WRITE_REPORT_VERSION = 0x09 };

/* Guards everything below. Taken before the lock of a device, never after it. */
static pthread_mutex_t Guard = PTHREAD_MUTEX_INITIALIZER;
static IHS_HIDDevice *Open;
static bool Reading;
static Report Current, Sent;
static uint64_t SentAt;
/* How often Sent has been repeated */
static unsigned Repeats;

static void Fill(Report *report, const PadState *state) {
    report->axes[0] = state->leftX;
    report->axes[1] = state->leftY;
    report->axes[2] = state->rightX;
    report->axes[3] = state->rightY;
    report->axes[4] = state->leftTrigger;
    report->axes[5] = state->rightTrigger;
    report->buttons = state->buttons;
}

/* Whether a button, a trigger or a stick is away from its rest */
static bool Held(const Report *report) {
    static const int16_t rest[6];
    return report->buttons != 0 || memcmp(report->axes, rest, sizeof(rest)) != 0;
}

/* How long after the last report to repeat the whole state, or 0 for not at all */
static uint64_t RepeatAfter(void) {
    static const uint16_t after[] = {100, 300, 1000};
    if (Repeats < sizeof(after) / sizeof(after[0])) return after[Repeats];
    return Held(&Sent) ? 1000 : 0;
}

void PadSet(IHS_Session *session, const PadState *state, bool busy, uint64_t now) {
    bool send = false;
    pthread_mutex_lock(&Guard);
    Fill(&Current, state);
    if (Open != NULL && Reading) {
        const bool changed = memcmp(&Current, &Sent, sizeof(Report)) != 0;
        /* A stick can wait a little, the next report has its newest position. A button press can't. */
        const bool onlySticks = Current.buttons == Sent.buttons && Current.axes[4] == Sent.axes[4] &&
                                Current.axes[5] == Sent.axes[5];
        const uint64_t repeatAfter = RepeatAfter();
        if (changed && !(busy && onlySticks && now - SentAt < BUSY_STICK_MS)) {
            IHS_HIDDeviceLock(Open);
            IHS_HIDDeviceReportAddDelta(Open, (const uint8_t *) &Sent, (const uint8_t *) &Current, sizeof(Report));
            IHS_HIDDeviceUnlock(Open);
            Repeats = 0;
            send = true;
        } else if (!changed && repeatAfter != 0 && now - SentAt >= repeatAfter) {
            /* A report only says what changed. If the computer missed the one about a stick let go,
             * the character would go on running until the next press. */
            IHS_HIDDeviceLock(Open);
            IHS_HIDDeviceReportAddFull(Open, (const uint8_t *) &Current, sizeof(Report));
            IHS_HIDDeviceUnlock(Open);
            if (Repeats < 3) Repeats++;
            send = true;
        }
        if (send) {
            Sent = Current;
            SentAt = now;
        }
    }
    pthread_mutex_unlock(&Guard);
    if (send) IHS_SessionHIDSendReport(session);
}

bool PadIsOpen(void) {
    pthread_mutex_lock(&Guard);
    const bool open = Open != NULL;
    pthread_mutex_unlock(&Guard);
    return open;
}

bool PadInUse(void) {
    pthread_mutex_lock(&Guard);
    const bool inUse = Open != NULL && Reading;
    pthread_mutex_unlock(&Guard);
    return inUse;
}

/* ---- The device ---- */

static IHS_HIDDevice *DeviceAlloc(const IHS_HIDDeviceClass *cls) {
    IHS_HIDDevice *device = calloc(1, sizeof(IHS_HIDDevice));
    device->cls = cls;
    return device;
}

/* ihslib's timer thread may still be looking at a device that was just closed, so it is kept for a while */
static void DeviceFree(IHS_HIDDevice *device) {
    static IHS_HIDDevice *retired;
    pthread_mutex_lock(&Guard);
    IHS_HIDDevice *old = retired;
    retired = device;
    pthread_mutex_unlock(&Guard);
    free(old);
}

static void DeviceOpened(IHS_HIDDevice *device) {
    pthread_mutex_lock(&Guard);
    Open = device;
    Reading = false;
    Current.version = 0;
    pthread_mutex_unlock(&Guard);
}

static void DeviceClose(IHS_HIDDevice *device) {
    pthread_mutex_lock(&Guard);
    if (Open == device) {
        Open = NULL;
        Reading = false;
    }
    pthread_mutex_unlock(&Guard);
}

static int DeviceWrite(IHS_HIDDevice *device, const uint8_t *data, size_t size) {
    (void) device;
    if (size >= 2 && data[0] == WRITE_REPORT_VERSION) {
        pthread_mutex_lock(&Guard);
        Current.version = data[1];
        pthread_mutex_unlock(&Guard);
    }
    /* The rest is rumble and lights, which the Vita doesn't have */
    return size > 0 ? 0 : -1;
}

static int DeviceRead(IHS_HIDDevice *device, IHS_Buffer *out, size_t length, uint32_t timeoutMs) {
    (void) device;
    (void) timeoutMs;
    memset(IHS_BufferPointerForAppend(out, length), 0, length);
    return (int) length;
}

static int DeviceSendFeature(IHS_HIDDevice *device, const uint8_t *data, size_t size) {
    (void) device;
    (void) data;
    (void) size;
    return -1;
}

static int DeviceGetFeature(IHS_HIDDevice *device, const uint8_t *number, size_t numberSize, IHS_Buffer *out,
                            size_t length) {
    (void) device;
    (void) length;
    if (numberSize < 1) return -1;
    switch (number[0]) {
        case FEATURE_CAPABILITIES: {
            const Capabilities capabilities = {.valid = 1, .type = TYPE_XBOX_360};
            IHS_BufferWriteMem(out, 0, number, 1);
            IHS_BufferWriteMem(out, 1, (const uint8_t *) &capabilities, sizeof(capabilities));
            return 0;
        }
        case FEATURE_POWER: {
            const uint8_t unknown = 0xff;
            IHS_BufferWriteMem(out, 0, number, 1);
            IHS_BufferWriteMem(out, 1, &unknown, 1);
            return 0;
        }
        case FEATURE_SERIAL:
            IHS_BufferWriteMem(out, 0, number, 1);
            IHS_BufferFillMem(out, 1, 0, 1);
            return 0;
        default:
            IHS_BufferFillMem(out, 0, 0, 2);
            return 0;
    }
}

static int DeviceNoString(IHS_HIDDevice *device, IHS_Buffer *out) {
    (void) device;
    IHS_BufferWriteMem(out, 0, (const uint8_t *) "", 1);
    return 0;
}

static int SendEverything(IHS_HIDDevice *device) {
    pthread_mutex_lock(&Guard);
    IHS_HIDDeviceLock(device);
    IHS_HIDDeviceReportAddFull(device, (const uint8_t *) &Current, sizeof(Report));
    IHS_HIDDeviceUnlock(device);
    Sent = Current;
    Reading = true;
    pthread_mutex_unlock(&Guard);
    return 0;
}

static int DeviceStartReports(IHS_HIDDevice *device, size_t length) {
    (void) length;
    return SendEverything(device);
}

static int DeviceDisconnect(IHS_HIDDevice *device, int method, const uint8_t *data, size_t size) {
    (void) device;
    (void) method;
    (void) data;
    (void) size;
    return 0;
}

static const IHS_HIDDeviceClass DeviceClass = {
        .alloc = DeviceAlloc,
        .free = DeviceFree,
        .opened = DeviceOpened,
        .close = DeviceClose,
        .write = DeviceWrite,
        .read = DeviceRead,
        .sendFeatureReport = DeviceSendFeature,
        .getFeatureReport = DeviceGetFeature,
        .getVendorString = DeviceNoString,
        .getProductString = DeviceNoString,
        .getSerialNumberString = DeviceNoString,
        .startInputReports = DeviceStartReports,
        .requestFullReport = SendEverything,
        .requestDisconnect = DeviceDisconnect,
};

/* ---- The list of devices, with one entry ---- */

static IHS_HIDProvider *ProviderAlloc(const IHS_HIDProviderClass *cls) {
    IHS_HIDProvider *provider = calloc(1, sizeof(IHS_HIDProvider));
    provider->cls = cls;
    return provider;
}

static void ProviderFree(IHS_HIDProvider *provider) {
    free(provider);
}

static bool ProviderSupports(IHS_HIDProvider *provider, const char *path) {
    (void) provider;
    return strcmp(path, PAD_PATH) == 0;
}

static IHS_HIDDevice *ProviderOpen(IHS_HIDProvider *provider, const char *path) {
    return ProviderSupports(provider, path) ? IHS_HIDDeviceCreate(&DeviceClass) : NULL;
}

static bool ProviderChanged(IHS_HIDProvider *provider) {
    (void) provider;
    return false;
}

static IHS_Enumeration *ProviderEnumerate(IHS_HIDProvider *provider) {
    static int only;
    (void) provider;
    return IHS_EnumerationArrayCreate(&only, sizeof(only), 1, NULL);
}

static void ProviderInfo(IHS_HIDProvider *provider, IHS_Enumeration *enumeration, IHS_HIDDeviceInfo *info) {
    (void) provider;
    (void) enumeration;
    info->path = PAD_PATH;
    info->product_string = PAD_NAME;
    info->vendor_id = VENDOR_MICROSOFT;
    info->product_id = PRODUCT_XBOX_360;
}

static const IHS_HIDProviderClass ProviderClass = {
        .alloc = ProviderAlloc,
        .free = ProviderFree,
        .supportsDevice = ProviderSupports,
        .openDevice = ProviderOpen,
        .hasChange = ProviderChanged,
        .enumerateDevices = ProviderEnumerate,
        .deviceInfo = ProviderInfo,
};

IHS_HIDProvider *PadProviderCreate(void) {
    pthread_mutex_lock(&Guard);
    memset(&Current, 0, sizeof(Current));
    memset(&Sent, 0, sizeof(Sent));
    pthread_mutex_unlock(&Guard);
    return IHS_SessionHIDProviderCreate(&ProviderClass);
}

void PadProviderDestroy(IHS_HIDProvider *provider) {
    IHS_SessionHIDProviderDestroy(provider);
}

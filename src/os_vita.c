#include "os.h"

#include <stdlib.h>
#include <string.h>

#include <psp2/audioout.h>
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/shellutil.h>
#include <psp2/sysmodule.h>
#include <psp2/touch.h>

#include "journal.h"

#define NETWORK_MEMORY (4 * 1024 * 1024)
/* A smaller number goes first. Threads normally have 160, and 64 is the lowest for an app. */
#define SOUND_PRIORITY 80
/* Sticks rarely rest exactly in the middle */
#define DEAD_ZONE 0.12f

static void *NetworkMemory;
/* The console's own reason for the last loss of the Wi-Fi */
static int WifiReason;
static SceTouchPanelInfo Panels[SCE_TOUCH_PORT_MAX_NUM];

static void OnNetwork(int event, void *arg) {
    int code = 0;
    (void) arg;
    if (sceNetCtlInetGetResult(event, &code) >= 0 && code != 0) WifiReason = code;
}

bool OsStart(void) {
    sceShellUtilInitEvents(0);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    /* For the PS button, see OsReadControls */
    sceCtrlSetSamplingModeExt(SCE_CTRL_MODE_ANALOG_WIDE);
    for (int i = 0; i < SCE_TOUCH_PORT_MAX_NUM; i++) {
        sceTouchSetSamplingState(i, SCE_TOUCH_SAMPLING_STATE_START);
        sceTouchGetPanelInfo(i, &Panels[i]);
    }

    int result = sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    if (result < 0) Journal("Loading the network module: 0x%08x", (unsigned) result);
    NetworkMemory = malloc(NETWORK_MEMORY);
    if (NetworkMemory == NULL) return false;
    SceNetInitParam parameters = {NetworkMemory, NETWORK_MEMORY, 0};
    result = sceNetInit(&parameters);
    if (result < 0 && result != (int) SCE_NET_ERROR_EBUSY) {
        Journal("sceNetInit: 0x%08x", (unsigned) result);
        return false;
    }
    result = sceNetCtlInit();
    if (result < 0) Journal("sceNetCtlInit: 0x%08x", (unsigned) result);
    int id;
    result = sceNetCtlInetRegisterCallback(OnNetwork, NULL, &id);
    if (result < 0) Journal("sceNetCtlInetRegisterCallback: 0x%08x", (unsigned) result);
    result = sceSysmoduleLoadModule(SCE_SYSMODULE_AVCDEC);
    if (result < 0) Journal("Loading the decoder module: 0x%08x", (unsigned) result);
    return true;
}

void OsStop(void) {
    sceNetCtlTerm();
    sceNetTerm();
}

uint64_t OsMillis(void) {
    return sceKernelGetProcessTimeWide() / 1000;
}

void OsRandom(void *out, size_t size) {
    sceKernelGetRandomNumber(out, size);
}

static float Stick(uint8_t value) {
    const float x = ((float) value - 127.5f) / 127.5f;
    if (x > DEAD_ZONE) return (x - DEAD_ZONE) / (1 - DEAD_ZONE);
    if (x < -DEAD_ZONE) return (x + DEAD_ZONE) / (1 - DEAD_ZONE);
    return 0;
}

static int Fingers(int port, Finger *out) {
    SceTouchData data;
    memset(&data, 0, sizeof(data));
    if (sceTouchPeek(port, &data, 1) < 0) return 0;
    const SceTouchPanelInfo *panel = &Panels[port];
    const float width = (float) (panel->maxAaX - panel->minAaX), height = (float) (panel->maxAaY - panel->minAaY);
    if (width <= 0 || height <= 0) return 0;
    int count = 0;
    for (unsigned i = 0; i < data.reportNum && count < MAX_FINGERS; i++) {
        /* Belongs to a system message in front of the app */
        if (data.report[i].info & SCE_TOUCH_REPORT_INFO_HIDE_UPPER_LAYER) continue;
        out[count].x = (float) (data.report[i].x - panel->minAaX) / width;
        out[count].y = (float) (data.report[i].y - panel->minAaY) / height;
        out[count].id = data.report[i].id;
        count++;
    }
    return count;
}

/* Which of the ways to read the pad reports the PS button is not written down anywhere, so all are tried.
 * The last one names L and R differently, which is why it isn't used for the other buttons. */
static bool PsButton(uint32_t usual) {
    static int before, written;
    SceCtrlData pad;
    int seen = (usual & SCE_CTRL_PSBUTTON) != 0;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositiveExt(0, &pad, 1) >= 0 && (pad.buttons & SCE_CTRL_PSBUTTON)) seen |= 2;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositiveExt2(0, &pad, 1) >= 0 && (pad.buttons & SCE_CTRL_PSBUTTON)) seen |= 4;
    if (seen != before && written < 40) {
        written++;
        Journal("PS button: seen by %d", seen);
    }
    before = seen;
    return seen != 0;
}

void OsReadControls(Controls *out) {
    static const struct {
        uint32_t button, key;
    } names[] = {
            {SCE_CTRL_CROSS, KEY_CROSS}, {SCE_CTRL_CIRCLE, KEY_CIRCLE}, {SCE_CTRL_SQUARE, KEY_SQUARE},
            {SCE_CTRL_TRIANGLE, KEY_TRIANGLE}, {SCE_CTRL_UP, KEY_UP}, {SCE_CTRL_DOWN, KEY_DOWN},
            {SCE_CTRL_LEFT, KEY_LEFT}, {SCE_CTRL_RIGHT, KEY_RIGHT}, {SCE_CTRL_LTRIGGER, KEY_L},
            {SCE_CTRL_RTRIGGER, KEY_R}, {SCE_CTRL_SELECT, KEY_SELECT}, {SCE_CTRL_START, KEY_START},
    };
    memset(out, 0, sizeof(*out));
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            if (pad.buttons & names[i].button) out->keys |= names[i].key;
        }
        out->leftX = Stick(pad.lx);
        out->leftY = Stick(pad.ly);
        out->rightX = Stick(pad.rx);
        out->rightY = Stick(pad.ry);
    }
    if (PsButton(pad.buttons)) out->keys |= KEY_PS;
    out->frontCount = Fingers(SCE_TOUCH_PORT_FRONT, out->front);
    out->rearCount = Fingers(SCE_TOUCH_PORT_BACK, out->rear);
}

void OsHoldPsButton(int way) {
    /* What has to be locked for the app itself to still see the button isn't written down anywhere either.
     * Needs the extended permissions that the app asks for, see CMakeLists.txt. */
    static const int ways[PS_WAYS] = {
            SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN | SCE_SHELL_UTIL_LOCK_TYPE_QUICK_MENU | SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN_2 |
                    SCE_SHELL_UTIL_LOCK_TYPE_USB_CONNECTION,
            SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN_2 | SCE_SHELL_UTIL_LOCK_TYPE_USB_CONNECTION,
            SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN | SCE_SHELL_UTIL_LOCK_TYPE_QUICK_MENU,
            SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN,
            /* What Moonlight for the Vita uses */
            SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN | SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN_2,
    };
    static int held;
    if (held != 0) {
        const int result = sceShellUtilUnlock((SceShellUtilLockType) held);
        Journal("PS button: given back (0x%08x)", (unsigned) result);
        held = 0;
    }
    if (way < 1 || way > PS_WAYS) return;
    held = ways[way - 1];
    const int result = sceShellUtilLock((SceShellUtilLockType) held);
    Journal("PS button: taken in way %d (0x%08x)", way, (unsigned) result);
}

void OsStayAwake(void) {
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_OLED_OFF);
}

bool OsWifi(int *signal) {
    static bool everKnown;
    static int stateBefore = -1, strengthBefore = 0;
    int state = -1;
    SceNetCtlInfo info;
    memset(&info, 0, sizeof(info));
    /* Calls OnNetwork, and without it the state may stay what it was */
    sceNetCtlCheckCallback();
    const int asked = sceNetCtlInetGetState(&state);
    if (asked < 0) state = asked;
    const int strength = sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_RSSI_PERCENTAGE, &info);
    if (state != stateBefore || strength != strengthBefore) {
        Journal("Wi-Fi: state 0x%x, signal strength 0x%x", (unsigned) state, (unsigned) strength);
        stateBefore = state;
        strengthBefore = strength;
    }
    *signal = strength >= 0 ? (int) info.rssi_percentage : -1;
    if (strength >= 0) everKnown = true;
    if (asked >= 0 && state != SCE_NETCTL_STATE_CONNECTED) return false;
    /* The state alone isn't enough: a real Vita kept calling itself connected while the Wi-Fi was gone, and only
     * the signal strength was missing. If it was never known, act as if all is well. */
    return strength >= 0 || !everKnown;
}

int OsWifiReason(void) {
    const int reason = WifiReason;
    WifiReason = 0;
    return reason;
}

bool OsAddress(char *out, size_t size) {
    SceNetCtlInfo info;
    memset(&info, 0, sizeof(info));
    if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) < 0) return false;
    strncpy(out, info.ip_address, size - 1);
    out[size - 1] = '\0';
    return true;
}

void OsMakeDirs(void) {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(DATA_DIR, 0777);
}

void OsAbandon(void) {
    sceKernelExitProcess(0);
}

int OsAudioOpen(int frames) {
    /* Called by the thread that plays the sound. It has little to do, but must never be late. */
    const int result = sceKernelChangeThreadPriority(sceKernelGetThreadId(), SOUND_PRIORITY);
    if (result < 0) Journal("Sound: priority 0x%08x", (unsigned) result);
    return sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, frames, 48000, SCE_AUDIO_OUT_MODE_STEREO);
}

void OsAudioWrite(int port, const int16_t *samples) {
    sceAudioOutOutput(port, samples);
}

void OsAudioClose(int port) {
    /* Lets the last block play out */
    sceAudioOutOutput(port, NULL);
    sceAudioOutReleasePort(port);
}

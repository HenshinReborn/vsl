/* The pretend console and the pretend computer that the test runs the app between. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "os.h"

/* ---- Console ---- */
extern Controls FakeControls;
extern bool FakeAbandoned;
extern unsigned FakeFrames;
extern int FakeSoundPeak;
/* The app wrote to a block of sound that was still being played */
extern bool FakeSoundOverwritten;
extern bool FakePsHeld;
extern bool FakeWifiGone;
extern unsigned FakeTunnelRestarts;
extern bool FakeNeedsLogin;
/* Called once for every drawn frame, on the main thread */
void TestFrame(void);
void FakeScreenshot(const char *path);

/* ---- Computer ---- */
typedef struct HostSeen {
    int requests, pairings, sessions, disconnects;
    int padLists, reports;
    int frames, keyRequests;
    unsigned uploads, uploadBytes, repeats;
    /* Control packets sent to the Vita, and those of them that were sent again */
    unsigned messages, messageRepeats;
    uint32_t down, up;
    uint32_t keysDown[16], keysUp[16];
    float mouseX, mouseY;
    int mouseMovedX;
    int mouseDown, mouseUp;
    /* The gamepad as the computer sees it, put together from the reports */
    uint8_t pad[48];
    bool steamIdRight;
    int width, height, kbps;
} HostSeen;
extern HostSeen Seen;
extern volatile bool HostForgetsPairing, HostDeniesPin, HostSilent, HostNeverAnswersSession, HostLosesFirstPadList,
        HostStreams, HostHasTyped;
extern volatile int HostRefusal;
extern volatile unsigned HostLossPercent;
/* What the Vita sends: lost, held up, or not getting through at all while the picture still arrives */
extern volatile unsigned HostUploadLossPercent, HostUploadDelayMs;
extern volatile bool HostUploadBlocked;
/* For this part of the messages, the Vita never hears that they arrived */
extern volatile unsigned HostSilentPercent;
/* The game takes the pointer away, or gives it back */
void HostShowPointer(bool visible);
/* Control messages from the computer that get lost on the way */
extern volatile unsigned HostControlLossPercent;
/* Changes of the gamepad go unnoticed, though the messages arrive */
extern volatile bool HostMissesReports;
void HostStart(void);
void HostStop(void);
void HostEndStream(void);
/* As if the gamepad was taken away on the computer */
extern volatile bool HostClosesPad;

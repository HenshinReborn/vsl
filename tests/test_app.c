/* Runs the whole app, main.c included, against a pretend computer, step by step. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "actions.h"
#include "fake.h"
#include "ihs/pad.h"
#include "link.h"
#include "picture.h"
#include "store.h"

int AppMain(void);

static int Failures, Step;
static uint64_t StepAt;
static unsigned StepFrame;
static unsigned FramesBefore;

static void Check(bool ok, const char *what) {
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) Failures++;
}
#define CHECK(x) Check(x, #x)

static void Next(const char *name) {
    Step++;
    StepAt = OsMillis();
    StepFrame = FakeFrames;
    printf("%2d %s\n", Step, name);
}
static uint64_t Since(void) { return OsMillis() - StepAt; }
static void Shot(const char *name) {
    char path[128];
    snprintf(path, sizeof(path), "%s/%s.ppm", getenv("SHOTS"), name);
    if (getenv("SHOTS") != NULL) FakeScreenshot(path);
}
/* Presses for one frame; the next frame lets go */
static void Tap(uint32_t keys) { FakeControls.keys = keys; }

static uint16_t PadButtons(void) { uint16_t b; memcpy(&b, Seen.pad + 16, 2); return b; }
static int16_t PadAxis(int i) { int16_t v; memcpy(&v, Seen.pad + i * 2, 2); return v; }

#define WAIT_FOR(x, ms) if (!(x)) { if (Since() > (ms)) { Check(false, "in time: " #x); printf("%s\n", LinkProblem()); exit(1); } return; }
#define AFTER(ms) if (Since() < (ms)) return

/* From the middle to the left within 0.3 s */
static void Slide(unsigned from) {
    FakeControls.frontCount = 1;
    FakeControls.front[0] = (Finger) {0.5f - 0.4f * (float) (Since() - from) / 300, 0.5f, 0};
}

void TestFrame(void) {
    static int part;
    unsigned n;
    PictureNumbers picture;
    FakeControls.keys = 0;
    IHS_HostInfo hosts[MAX_HOSTS];
    PictureGetNumbers(&picture);
    switch (Step) {
        case 0: Next("Finding the computer"); break;
        case 1:
            if (Since() < 200) Shot("searching");
            WAIT_FOR(LinkGetHosts(hosts, MAX_HOSTS) == 1, 3000)
            AFTER(400);
            Shot("home");
            Tap(KEY_CROSS); Next("Pairing, wrong PIN"); HostDeniesPin = true; HostHasTyped = false; part = 0; break;
        case 2:
            WAIT_FOR(part == 1 || LinkGetState() == LINK_PAIRING, 5000)
            AFTER(500);
            if (part == 0) { Shot("pin"); CHECK(strlen(LinkPin()) == 4); part = 1; HostHasTyped = true; return; }
            WAIT_FOR(LinkGetState() == LINK_PROBLEM, 5000)
            Shot("problem");
            Tap(KEY_CIRCLE); HostDeniesPin = false; HostLosesFirstPadList = true; Next("Pairing and connecting"); break;
        case 3:
            if (Since() < 100) return;
            if (LinkGetState() == LINK_IDLE && Since() < 200) { Tap(KEY_CROSS); return; }
            WAIT_FOR(LinkGetState() == LINK_STREAMING, 8000)
            CHECK(Settings.pairedCount == 1);
            Next("Streaming"); FramesBefore = 0; break;
        case 4:
            AFTER(4500);
            Settings.showNumbers = true;
            AFTER(4600);
            Shot("stream");
            CHECK(Seen.steamIdRight);
            CHECK(Seen.width == 960 && Seen.height == 544 && Seen.kbps == 5000);
            CHECK(picture.fps > 100 && picture.errors == 0);
            CHECK(Seen.padLists == 2);
            CHECK(PadInUse());
            CHECK(FakeSoundPeak > 8000);
            CHECK(FakePsHeld);
            FakeControls.keys = KEY_CROSS | KEY_L;
            FakeControls.leftX = 1; FakeControls.rightY = -0.5f;
            FakeControls.rearCount = 1; FakeControls.rear[0] = (Finger) {0.62f, 0.3f, 3};
            Next("Buttons, sticks, rear pad"); break;
        case 5:
            FakeControls.keys = KEY_CROSS | KEY_L;
            AFTER(200);
            CHECK(PadButtons() == (PAD_A | PAD_LEFT_SHOULDER));
            CHECK(PadAxis(0) == 32767 && abs(PadAxis(3) + 16383) < 3 && PadAxis(4) == 0 && PadAxis(5) == 32767);
            memset(&FakeControls, 0, sizeof(FakeControls));
            FakeControls.frontCount = 1; FakeControls.front[0] = (Finger) {0.75f, 0.25f, 0};
            Next("Letting go, touching the screen"); part = 0; break;
        case 6:
            /* The first touch comes too soon after the buttons and is ignored, even when it goes on */
            if (Since() < 1100) return;
            if (part == 0) {
                CHECK(PadButtons() == 0 && PadAxis(0) == 0 && PadAxis(5) == 0);
                CHECK(Seen.mouseDown == 0 && Seen.mouseX == 0);
                part = 1;
            }
            FakeControls.frontCount = Since() > 1200;
            AFTER(1500);
            CHECK(fabsf(Seen.mouseX - 0.75f) < 0.01f && fabsf(Seen.mouseY - 0.25f) < 0.01f);
            CHECK(Seen.mouseDown == 1 && Seen.mouseUp == 0);
            FakeControls.frontCount = 0;
            Next("The touch screen as a touch pad"); part = 0; Settings.frontScreen = FRONT_SLOW; break;
        case 7:
            if (Since() < 200) return;
            if (Since() < 500) { Slide(200); part = (int) (FakeControls.front[0].x * 1000); return; }
            if (Since() < 900) { FakeControls.frontCount = 0; return; }
            if (part != 0) {
                printf("       pointer at %.2f after a slide to %.2f\n", Seen.mouseX, part / 1000.0);
                CHECK(fabsf(Seen.mouseX - (0.75f - (0.5f - (float) part / 1000) / 2)) < 0.03f && fabsf(Seen.mouseY - 0.25f) < 0.01f);
                CHECK(Seen.mouseDown == 1);
                part = 0;
            }
            FakeControls.front[0] = (Finger) {0.2f, 0.2f, 0};
            FakeControls.frontCount = Since() < 1000;
            AFTER(1400);
            CHECK(Seen.mouseDown == 2 && Seen.mouseUp == 2 && fabsf(Seen.mouseY - 0.25f) < 0.01f);
            HostShowPointer(false);
            Next("Touches in a game without a pointer"); break;
        case 8:
            if (Since() < 200) return;
            if (Since() < 500) { Slide(200); part = (int) (FakeControls.front[0].x * 1000); return; }
            if (Since() < 700) { FakeControls.frontCount = 0; return; }
            if (part != 0) {
                printf("       the mouse moved by %d after a slide to %.2f\n", Seen.mouseMovedX, part / 1000.0);
                CHECK(abs(Seen.mouseMovedX + (500 - part) * 640 / 1000) < 60 && Seen.mouseDown == 2);
                part = 0;
                Seen.mouseMovedX = 0;
                Seen.mouseX = -1;
                Settings.frontScreen = FRONT_DIRECT;
            }
            if (Since() < 800) return;
            if (Since() < 1100) { Slide(800); return; }
            if (Since() < 1300) { FakeControls.frontCount = 0; return; }
            if (Since() < 1400) {
                CHECK(Seen.mouseMovedX == 0 && Seen.mouseX == -1 && Seen.mouseDown == 2);
                FakeControls.front[0] = (Finger) {0.75f, 0.25f, 0};
                FakeControls.frontCount = 1;
                return;
            }
            FakeControls.frontCount = 0;
            AFTER(1800);
            CHECK(fabsf(Seen.mouseX - 0.75f) < 0.01f && Seen.mouseDown == 3 && Seen.mouseUp == 3);
            HostShowPointer(true);
            Next("PS button once"); part = 0; break;
        case 9:
            if (FakeFrames - StepFrame < 5) { Tap(KEY_PS); return; }
            if (PadButtons() == PAD_GUIDE) part = 1;
            AFTER(1500);
            CHECK(Seen.mouseUp == 3);
            CHECK(part == 1 && PadButtons() == 0);
            Next("PS button twice"); break;
        case 10:
            n = FakeFrames - StepFrame;
            if (n < 5 || (n > 8 && n < 13)) { Tap(KEY_PS); return; }
            AFTER(2000);
            CHECK(Seen.down == 2 && Seen.keysDown[0] == 225 && Seen.keysDown[1] == 43);
            printf("       keys down %u, up %u: %u %u\n", Seen.down, Seen.up, Seen.keysUp[0], Seen.keysUp[1]);
            CHECK(Seen.up == 2 && Seen.keysUp[0] == 43 && Seen.keysUp[1] == 225);
            Next("L + R + Select opens the Steam menu"); part = 0; break;
        case 11:
            /* Even a very short press arrives as a long enough one */
            if (FakeFrames - StepFrame < 4) { Tap(KEY_L | KEY_R | KEY_SELECT); return; }
            if (Since() < 700) {
                /* A finger rests on RT, which with Steam's button would take a screenshot. A stick and a button
                 * are held too. */
                static int others;
                Tap(KEY_L | KEY_R | KEY_CROSS);
                FakeControls.rearCount = 1;
                FakeControls.rear[0] = (Finger) {0.62f, 0.3f, 9};
                FakeControls.leftX = 1;
                if (PadButtons() & PAD_GUIDE) {
                    part++;
                    others += PadButtons() != PAD_GUIDE || PadAxis(5) != 0 || PadAxis(0) != 0;
                }
                if (Since() > 90) CHECK((PadButtons() & ~PAD_GUIDE) == 0 && PadAxis(5) == 0);
                if (Since() > 650) CHECK(others == 0 && PadAxis(0) == 32767);
                return;
            }
            FakeControls.rearCount = 0;
            FakeControls.leftX = 0;
            if (Since() < 800) return;
            /* Lifted and put down again, the finger counts */
            if (Since() < 1000) {
                FakeControls.rearCount = 1;
                FakeControls.rear[0] = (Finger) {0.62f, 0.3f, 10};
                if (Since() > 950) CHECK(PadAxis(5) == 32767);
                return;
            }
            AFTER(1300);
            printf("       Steam menu held for %d frames\n", part);
            CHECK(part > 2 && PadButtons() == 0 && PadAxis(5) == 0);
            Next("L + R + Start opens the menu, and Escape is sent"); part = 0; Seen.down = Seen.up = 0; break;
        case 12:
            if (Since() < 200) { Tap(KEY_L | KEY_R | KEY_START); return; }
            if (Since() < 400) { Tap(KEY_L); return; }
            if (Since() < 500) return;
            /* Down to Escape, press it, down to closing the window, press it only once, close the menu */
            if (FakeFrames % 2) return;
            part++;
            FakeControls.leftX = part < 14 ? 1 : 0;
            if (part == 1 || (part > 12 && part <= 16)) Tap(KEY_DOWN);
            else if (part == 2 || part == 17) Tap(KEY_CROSS);
            else if (part == 18) Shot("menu");
            else if (part == 19) Tap(KEY_CIRCLE);
            if (part > 1 && part < 14) CHECK(PadButtons() == 0 && PadAxis(0) == 0);
            if (part < 40) return;
            CHECK(Seen.down == 1 && Seen.keysDown[0] == 41 && Seen.up == 1 && PadButtons() == 0);
            Seen.down = 2;
            Next("PS button held goes to the system"); part = 0; break;
        case 13:
            if (Since() < 900) { Tap(KEY_PS); if (!FakePsHeld) part = 1; return; }
            AFTER(2300);
            CHECK(part == 1 && FakePsHeld && Seen.down == 2 && PadButtons() == 0);
            HostLossPercent = 3; FramesBefore = (unsigned) picture.fps; Next("Losing 3% of the packets"); break;
        case 14:
            AFTER(7000);
            printf("       %u pictures arrived, %d key frames asked for\n", (unsigned) picture.fps - FramesBefore, Seen.keyRequests);
            CHECK(picture.errors == 0 && (unsigned) picture.fps > FramesBefore + 10 && Seen.keyRequests > 0);
            HostLossPercent = 0; part = 0;
            Next("Nothing from the Vita gets through for 3 s, while the stick moves"); break;
        case 15:
            FakeControls.leftX = sinf((float) FakeFrames * 0.3f);
            HostUploadBlocked = Since() > 300 && Since() < 3300;
            if (part == 0 && Since() < 3400) return;
            if (part == 0) { part = 1; FramesBefore = FakeFrames; }
            FakeControls.leftX = 1;
            FakeControls.keys = KEY_SQUARE;
            AFTER(4500);
            CHECK(LinkGetState() == LINK_STREAMING);
            CHECK(PadAxis(0) == 32767 && PadButtons() == PAD_X);
            FakeControls.leftX = 0;
            HostUploadDelayMs = 160; HostUploadLossPercent = 7; Seen.uploads = Seen.uploadBytes = Seen.repeats = 0;
            Next("A slow link that loses 7% (like the hub's Wi-Fi), while the stick moves"); break;
        case 16:
            if (Since() < 4000) {
                FakeControls.leftX = sinf((float) FakeFrames * 0.3f);
                FakeControls.keys = FakeFrames % 20 < 8 ? KEY_CROSS : 0;
                return;
            }
            if (part != 0) {
                printf("       sent %u kbit/s, %u packets, %u of them repeats\n", Seen.uploadBytes * 8 / 4000, Seen.uploads, Seen.repeats);
                CHECK(Seen.repeats < Seen.uploads / 3);
                part = 0;
                HostUploadLossPercent = 0;
            }
            FakeControls.leftX = 0;
            AFTER(5500);
            CHECK(PadAxis(0) == 0 && PadButtons() == 0);
            HostUploadDelayMs = 0;
            HostSilentPercent = 5;
            Next("The computer keeps quiet about 5% of the messages, while the stick moves"); break;
        case 17:
            /* A finger that rests at the edge of the rear pad and slides into a zone */
            FakeControls.rearCount = 1;
            FakeControls.rear[0] = (Finger) {Since() < 2000 ? 0.95f : 0.62f, Since() < 2000 ? 0.05f : 0.3f, 7};
            if (Since() < 4000) {
                FakeControls.leftX = sinf((float) FakeFrames * 0.3f);
                return;
            }
            FakeControls.leftX = 0;
            AFTER(4250);
            CHECK(PadAxis(0) == 0);
            CHECK(PadAxis(4) == 0 && PadAxis(5) == 0 && PadButtons() == 0);
            FakeControls.rearCount = 0;
            HostSilentPercent = 0; part = 0;
            Next("The computer misses that the stick was let go"); break;
        case 18:
            FakeControls.leftX = Since() < 500 ? 1 : 0;
            HostMissesReports = Since() > 400 && Since() < 700;
            if (part == 0 && Since() > 600) { part = 1; CHECK(PadAxis(0) == 32767); }
            AFTER(2000);
            CHECK(PadAxis(0) == 0);
            CHECK(!FakeSoundOverwritten);
            HostClosesPad = true;
            HostUploadDelayMs = 160; HostUploadLossPercent = 7; HostControlLossPercent = 25;
            Seen.messages = Seen.messageRepeats = 0;
            Next("The gamepad vanishes on the computer, over a bad connection"); break;
        case 19:
            FakeControls.keys = KEY_CIRCLE;
            AFTER(6000);
            printf("       %u messages from the computer, %u repeats\n", Seen.messages, Seen.messageRepeats);
            CHECK(PadInUse() && PadButtons() == PAD_B);
            CHECK(Seen.messages >= 4 && Seen.messageRepeats < Seen.messages * 6);
            HostUploadDelayMs = HostUploadLossPercent = HostControlLossPercent = 0;
            Next("Quitting with L + R + Start"); break;
        case 20:
            Tap(KEY_L | KEY_R | KEY_START);
            if (LinkGetState() == LINK_STREAMING) { WAIT_FOR(false, 1500) }
            CHECK(PadButtons() == 0);
            Next("Back home"); break;
        case 21:
            WAIT_FOR(LinkGetState() == LINK_IDLE, 3000)
            printf("       ended after %d ms\n", (int) Since());
            CHECK(Seen.disconnects == 1);
            CHECK(!FakePsHeld);
            WAIT_FOR(LinkGetHosts(hosts, MAX_HOSTS) == 1, 3000)
            HostRefusal = IHS_StreamingScreenLocked; Tap(KEY_CROSS); Next("Locked computer"); break;
        case 22:
            WAIT_FOR(LinkGetState() == LINK_PROBLEM, 3000)
            CHECK(strstr(LinkProblem(), "locked") != NULL);
            HostRefusal = 0; Tap(KEY_CIRCLE); Next("Connecting again without pairing, the computer ends it"); part = Seen.pairings; break;
        case 23:
            if (LinkGetState() == LINK_IDLE && Since() < 300) { if (Since() > 100) Tap(FakeFrames % 2 ? KEY_CROSS : 0); return; }
            WAIT_FOR(LinkGetState() == LINK_STREAMING, 5000)
            CHECK(Seen.pairings == part);
            AFTER(1500);
            HostEndStream(); Next("The computer ends the stream"); break;
        case 24:
            WAIT_FOR(LinkGetState() == LINK_IDLE, 3000)
            HostForgetsPairing = true; Tap(KEY_CROSS); Next("The computer forgot the pairing"); break;
        case 25:
            WAIT_FOR(LinkGetState() == LINK_STREAMING, 8000)
            CHECK(Seen.pairings == part + 1 && Settings.pairedCount == 1);
            AFTER(1500);
            HostSilent = FakeWifiGone = true; part = 0; Next("The Wi-Fi goes away for 7 s, then for longer, then for good"); break;
        case 26:
            if (part == 0) {
                FakeControls.leftX = Since() < 6900 ? 1 : 0;
                if (Since() > 5000 && Since() < 5100) Shot("frozen");
                if (Since() > 7000) HostSilent = FakeWifiGone = false;
                AFTER(9500);
                CHECK(LinkGetState() == LINK_STREAMING && PadInUse() && PadAxis(0) == 0);
                HostSilent = FakeWifiGone = true; StepAt = OsMillis(); part = 1; FramesBefore = Seen.sessions;
            }
            if (part == 1) {
                WAIT_FOR(LinkGetState() == LINK_RETURNING, 22000)
                AFTER(20000);
                Shot("returning");
                CHECK(LinkGetState() == LINK_RETURNING);
                HostSilent = FakeWifiGone = false; HostRefusal = IHS_StreamingBusy; StepAt = OsMillis(); part = 2;
            }
            if (part == 2) {
                if (Since() > 4000) HostRefusal = 0;
                WAIT_FOR(LinkGetState() == LINK_STREAMING && PadInUse(), 15000)
                printf("       back after %d ms\n", (int) Since());
                CHECK(Seen.sessions == (int) FramesBefore + 1);
                HostSilent = true; StepAt = OsMillis(); part = 3; FramesBefore = FakeTunnelRestarts;
            }
            WAIT_FOR(LinkGetState() == LINK_RETURNING && FakeTunnelRestarts > FramesBefore, 40000)
            HostSilent = false; Tap(KEY_CIRCLE); Next("A stream that never starts"); HostNeverAnswersSession = true; break;
        case 27:
            if (LinkGetState() == LINK_IDLE && LinkGetHosts(hosts, MAX_HOSTS) == 1 && FakeFrames % 2) Tap(KEY_CROSS);
            WAIT_FOR(LinkGetState() == LINK_STARTING, 5000)
            Next("Waiting for the limit"); break;
        case 28:
            WAIT_FOR(LinkGetState() == LINK_PROBLEM, 25000)
            CHECK(strstr(LinkProblem(), "did not start") != NULL);
            HostNeverAnswersSession = false; Tap(KEY_CIRCLE); Next("Settings"); break;
        case 29:
            if (Since() < 100) return;
            Tap(KEY_TRIANGLE); Next("Settings screen"); part = 0; break;
        case 30:
            AFTER(100);
            /* Down to the PS button and try it, down to the last row, open it, move to the last button, change it, back, back */
            if (FakeFrames % 2) return;
            part++;
            if (part == 6) Shot("settings");
            if (part <= 7) Tap(KEY_DOWN);
            else if (part == 8) Tap(KEY_PS);
            else if (part == 9) { Shot("ps"); CHECK(FakePsHeld); Tap(KEY_RIGHT); }
            else if (part <= 11) Tap(KEY_DOWN);
            else if (part == 12) { CHECK(!FakePsHeld); Tap(KEY_CROSS); }
            else if (part <= 13 + 18) { Tap(KEY_DOWN); }
            else if (part == 32) { Shot("buttons"); Tap(KEY_RIGHT); }
            else if (part == 33) Tap(KEY_CIRCLE);
            else if (part == 34) Tap(KEY_UP);
            else if (part == 35) Tap(KEY_CIRCLE);
            else {
                CHECK(strcmp(Actions[Settings.bindings[SPOT_CHORD]].id, "mouse-left") == 0);
                CHECK(Settings.psWay == 2);
                Next("Remote switch");
            }
            break;
        case 31:
            AFTER(100);
            Tap(KEY_SQUARE); Next("Remote on"); break;
        case 32:
            AFTER(200);
            Shot("remote");
            Tap(KEY_START); Next("Leaving"); break;
        default: break;
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    HostStart();
    AppMain();
    HostStop();
    CHECK(Step == 33 && FakeAbandoned);

    const Store before = Settings;
    StoreLoad();
    CHECK(memcmp(&before, &Settings, sizeof(before)) == 0);
    remove(DATA_DIR "/settings.new");
    rename(DATA_DIR "/settings.txt", DATA_DIR "/settings.new");
    StoreLoad();
    CHECK(memcmp(&before, &Settings, sizeof(before)) == 0);

    /* The folder of 0.10 and before moves along with everything in it, but never over a newer one */
    rename(DATA_DIR, "ux0:data/homestream");
    mkdir("ux0:data/homestream/tailscale", 0777);
    CHECK(StoreTakeOver() && access("ux0:data/homestream", F_OK) != 0);
    CHECK(access(DATA_DIR "/tailscale", F_OK) == 0 && access(DATA_DIR "/settings.new", F_OK) == 0);
    mkdir("ux0:data/homestream", 0777);
    CHECK(StoreTakeOver() && access("ux0:data/homestream", F_OK) == 0);
    printf(Failures == 0 ? "All good\n" : "%d failures\n", Failures);
    return Failures != 0;
}

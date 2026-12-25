#include "menus.h"

#include <stdio.h>

#include "actions.h"
#include "os.h"
#include "store.h"
#include "picture.h"
#include "ui.h"

enum { ROW_SIZE, ROW_BITRATE, ROW_FPS, ROW_SOUND, ROW_DELAY, ROW_MOUSE, ROW_REAR, ROW_PS, ROW_NUMBERS, ROW_BUTTONS, ROW_COUNT };

#define LIST_TOP 84
#define BUTTON_ROW 30
#define BUTTONS_VISIBLE 13

static bool OnButtons;
static int Row, Button, FirstButton;
/* While its row is selected, the PS button can be tried out */
static bool PsTaken;
static int PsSeen;

void MenusOpen(void) {
    OnButtons = false;
    Row = Button = FirstButton = 0;
}

/* The next or previous of a list of choices, round at the ends */
static void Step(int *value, const int *choices, int count, int direction) {
    int at = 0;
    while (at < count - 1 && choices[at] != *value) at++;
    *value = choices[(at + direction + count) % count];
}
#define STEP(value, direction, ...) \
    Step(value, (const int[]) {__VA_ARGS__}, sizeof((const int[]) {__VA_ARGS__}) / sizeof(int), direction)

static void Change(int direction) {
    switch (Row) {
        case ROW_SIZE:
            STEP(&Settings.width, direction, 960, 1280);
            Settings.height = Settings.width == 960 ? 544 : 720;
            break;
        case ROW_BITRATE:
            STEP(&Settings.megabits, direction, 1, 2, 3, 4, 5, 6, 8, 10, 12, 15);
            break;
        case ROW_FPS:
            STEP(&Settings.fps, direction, 30, 60);
            break;
        case ROW_SOUND:
            Settings.sound = !Settings.sound;
            break;
        case ROW_DELAY:
            STEP(&Settings.soundDelayMs, direction, 40, 80, 120, 160, 200, 300);
            break;
        case ROW_MOUSE:
            STEP(&Settings.frontScreen, direction, FRONT_OFF, FRONT_DIRECT, FRONT_SLOW, FRONT_MEDIUM, FRONT_FAST);
            break;
        case ROW_REAR:
            STEP(&Settings.rearPad, direction, REAR_OFF, REAR_SMALL, REAR_LARGE);
            break;
        case ROW_PS:
            Settings.psWay = (Settings.psWay - 1 + direction + PS_WAYS) % PS_WAYS + 1;
            /* Taken again in the new way by TryPsButton */
            PsTaken = false;
            break;
        case ROW_NUMBERS:
            Settings.showNumbers = !Settings.showNumbers;
            break;
        default:
            break;
    }
}

static int Move(int at, int count, uint32_t pressed) {
    if (pressed & KEY_UP) at = (at + count - 1) % count;
    if (pressed & KEY_DOWN) at = (at + 1) % count;
    return at;
}

static bool UpdateButtons(uint32_t pressed) {
    if (pressed & KEY_CIRCLE) return false;
    if (pressed & KEY_TRIANGLE) StoreDefaultBindings();
    Button = Move(Button, SPOT_COUNT, pressed);
    if (Button < FirstButton) FirstButton = Button;
    if (Button >= FirstButton + BUTTONS_VISIBLE) FirstButton = Button - BUTTONS_VISIBLE + 1;
    int *binding = &Settings.bindings[Button];
    if (pressed & KEY_LEFT) *binding = (*binding + ActionCount - 1) % ActionCount;
    if (pressed & (KEY_RIGHT | KEY_CROSS)) *binding = (*binding + 1) % ActionCount;
    return true;
}

static void TryPsButton(bool here, uint32_t pressed) {
    if (here && !PsTaken) {
        PsSeen = 0;
        OsHoldPsButton(Settings.psWay);
    } else if (here && (pressed & KEY_PS)) {
        PsSeen++;
    } else if (!here && PsTaken) {
        OsHoldPsButton(0);
    }
    PsTaken = here;
}

bool MenusUpdate(uint32_t pressed) {
    if (OnButtons) {
        OnButtons = UpdateButtons(pressed);
        return true;
    }
    if (pressed & KEY_CIRCLE) {
        TryPsButton(false, pressed);
        StoreSave();
        return false;
    }
    Row = Move(Row, ROW_COUNT, pressed);
    if (Row == ROW_BUTTONS) {
        OnButtons = (pressed & (KEY_CROSS | KEY_RIGHT)) != 0;
    } else if (pressed & KEY_LEFT) {
        Change(-1);
    } else if (pressed & (KEY_RIGHT | KEY_CROSS)) {
        Change(1);
    }
    TryPsButton(Row == ROW_PS, pressed);
    return true;
}

static void DrawButtons(void) {
    UiTitle("Buttons");
    for (int i = 0; i < BUTTONS_VISIBLE; i++) {
        const int spot = FirstButton + i;
        UiRow(LIST_TOP + i * BUTTON_ROW, BUTTON_ROW, spot == Button, Spots[spot].label,
              Actions[Settings.bindings[spot]].label);
    }
    /* How far down the list this is */
    const float track = BUTTONS_VISIBLE * BUTTON_ROW, part = track / SPOT_COUNT;
    vita2d_draw_rectangle(SCREEN_W - 26, LIST_TOP + part * (float) FirstButton, 4, part * BUTTONS_VISIBLE, FAINT);
    UiHints("Left / right: change      Triangle: reset all      Circle: back");
}

void MenusDraw(void) {
    if (OnButtons) {
        DrawButtons();
        return;
    }
    static const char *const labels[ROW_COUNT] = {
            "Picture size", "Data rate", "Frames per second", "Sound", "Sound delay", "Front touch screen",
            "Rear touch pad", "PS button",
            "Show numbers during a stream", "Buttons and rear pad"};
    static const char *const advice[ROW_COUNT] = {
            "960 x 544 is what the Vita's screen has. The larger size needs a very good connection.",
            "Lower it if the picture stutters or breaks up.",
            "30 is easier on a weak connection.",
            "Turning it off saves a little data.",
            "A longer delay hides gaps in the sound on a weak connection.",
            "Touch pad: slide to move the pointer, tap to click, tap and slide to drag. Less sensitive to stray touches.",
            "The small zones are four spots around the middle, away from where your fingers rest.",
            "",
            "Frame rate, data rate and errors, for finding out what is wrong.",
            "Choose what each button does. Hold L + R + Start for a second to quit a stream."};
    char value[ROW_COUNT][32];
    snprintf(value[ROW_SIZE], sizeof(value[0]), "%d x %d", Settings.width, Settings.height);
    snprintf(value[ROW_BITRATE], sizeof(value[0]), "%d Mbit/s", Settings.megabits);
    snprintf(value[ROW_FPS], sizeof(value[0]), "%d", Settings.fps);
    snprintf(value[ROW_SOUND], sizeof(value[0]), "%s", Settings.sound ? "On" : "Off");
    snprintf(value[ROW_DELAY], sizeof(value[0]), "%d ms", Settings.soundDelayMs);
    static const char *const front[] = {"Off", "Pointer jumps to the finger", "Touch pad, slow", "Touch pad, medium",
                                        "Touch pad, fast"};
    snprintf(value[ROW_MOUSE], sizeof(value[0]), "%s", front[Settings.frontScreen]);
    static const char *const rear[] = {"Off", "Small zones", "All of it"};
    snprintf(value[ROW_REAR], sizeof(value[0]), "%s", rear[Settings.rearPad]);
    snprintf(value[ROW_PS], sizeof(value[0]), "Way %d of %d", Settings.psWay, PS_WAYS);
    snprintf(value[ROW_NUMBERS], sizeof(value[0]), "%s", Settings.showNumbers ? "On" : "Off");
    snprintf(value[ROW_BUTTONS], sizeof(value[0]), "Open");

    UiTitle("Settings");
    for (int i = 0; i < ROW_COUNT; i++) UiRow(LIST_TOP - 6 + i * 35, 35, i == Row, labels[i], value[i]);
    char text[160];
    if (Row != ROW_PS) {
        snprintf(text, sizeof(text), "%s", advice[Row]);
    } else if (PsSeen == 0) {
        snprintf(text, sizeof(text), "Press the PS button briefly to try this way. If nothing happens here, change to the next.");
    } else {
        snprintf(text, sizeof(text), "Seen %d time%s. This way works on your Vita.", PsSeen, PsSeen == 1 ? "" : "s");
    }
    UiTextWrapped(MARGIN + 16, 462, SCREEN_W - 2 * MARGIN - 32, PsSeen > 0 && Row == ROW_PS ? ACCENT : FAINT, 1.0f, text);
    UiHints("Left / right: change      Circle: save and go back");
}

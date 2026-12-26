#include "play.h"

#include <math.h>
#include <string.h>

#include "actions.h"
#include "ihs/pad.h"
#include "journal.h"
#include "link.h"
#include "picture.h"
#include "store.h"
#include "ui.h"

#define QUIT_KEYS (KEY_L | KEY_R | KEY_START)
#define QUIT_HOLD_MS 1000
#define CHORD_KEYS (KEY_L | KEY_R | KEY_SELECT)
/* The computer first sees everything let go, and then a press that is always equally long. A very short one
 * was sometimes missed, and Steam takes a long one for something else. */
#define SHORTCUT_AFTER_MS 100
#define SHORTCUT_PRESS_MS 200
/* Steam's button together with another one means something else to Steam: with RT it takes a screenshot. A finger
 * on the rear pad is enough for that, so nothing else gets through until this long after the press. */
#define SHORTCUT_REST_MS 100
/* The PS button: longer than this is a long press, which is for the system */
#define PS_LONG_MS 500
/* Another press within this time belongs to the same series */
#define PS_SERIES_MS 350
/* How long the assigned action is held down */
#define PS_ACTION_MS 130
/* When the system had the button, wait this long after it is let go */
#define PS_RETURN_MS 1000
#define MAX_KEYS 8
/* A finger that moved less than this, in parts of the screen's width, is taken as resting in one place */
#define TOUCH_STILL 0.015f
/* The touch pad: a shorter touch in one place is a click, and another touch soon after it drags */
#define TAP_MS 250
#define CLICK_AFTER_MS 30
#define CLICK_MS 80
/* So many steps of a mouse for the whole width of the screen */
#define MOUSE_WIDTH 1280.0f
/* Touches are ignored this long after a button or stick was used */
#define HANDS_BUSY_MS 700
/* A stick counts as used from here on */
#define STICK_USED 0.25f
#define RIGHT_STICK_LONG_MS 5000
/* The four small zones of the rear pad lie around its middle, away from the edges where fingers rest.
 * How far they reach from the middle, and the gap that is left there, as parts of the width and height. */
#define REAR_SMALL_W 0.21f
#define REAR_SMALL_H 0.34f
#define REAR_GAP_W 0.03f
#define REAR_GAP_H 0.05f
/* More messages than this on their way, and movements are sent less often */
#define BUSY_MESSAGES 6

static struct {
    uint64_t quitSince;
    /* The menu during a stream: the row that is selected, and the keys it holds down for the computer */
    bool menu, menuSure;
    int menuRow, menuAction;
    uint64_t menuActionUntil;
    uint32_t menuKeys;
    /* Keys that belong to the menu until they are let go */
    uint32_t swallowed;
    /* L + R + Select was pressed, and not all of them are up again */
    bool chord;
    /* An action that is pressed on its own, and when that was asked for, or 0 */
    int shortcut;
    uint64_t shortcutAt;
    /* What was held back during it, for the log */
    uint32_t heldKeys;
    unsigned heldSpots;
    bool heldSticks;
    /* PS button */
    bool psDown, psWithSystem;
    int psPresses;
    uint64_t psSince, psUpSince, psActionUntil;
    int psAction;
    /* What the computer believes is held down */
    uint8_t mouse;
    uint8_t keys[MAX_KEYS];
    int keyCount;
    bool touching;
    /* Where the finger came down, and whether it has moved away from there */
    float touchX, touchY;
    bool touchMoved;
    /* Where it was last, and since when it is there */
    float slideX, slideY;
    uint64_t touchSince;
    /* Taken for an accident, until it is lifted */
    bool touchIgnored;
    unsigned touchesIgnored;
    uint64_t handsUntil;
    /* A movement that still has to be sent, in parts of the picture */
    float moveX, moveY;
    bool dragging, tapOnly;
    uint64_t clickFrom, clickUntil;
    uint64_t rightSince;
    int rightReports;
    /* Fingers on the rear pad and the place where each of them first touched it, or -1 */
    struct {
        int id, spot;
    } rear[MAX_FINGERS];
    int rearCount;
} Now;

typedef struct Wanted {
    PadState pad;
    uint8_t mouse;
    uint8_t keys[MAX_KEYS];
    int keyCount;
} Wanted;

typedef struct MenuRow {
    const char *label, *does;
    /* From the action table, or NULL to end the stream */
    const char *action;
    /* Asks again */
    bool risky;
} MenuRow;

static const MenuRow MenuRows[] = {
        {"Enter", "Says yes to a message", "enter", false},
        {"Escape", "Says no, or closes a message", "escape", false},
        {"Tab", "Goes to the next button of a message", "tab", false},
        {"Space", "Presses that button", "space", false},
        {"Next window", "Alt + Tab", "switch-window", false},
        {"Close window", "Alt + F4", "close-window", true},
        {"Full screen", "Alt + Enter", "full-screen", false},
        {"Steam menu", "", "steam", false},
        {"Steam overlay", "Shift + Tab", "overlay", false},
        {"End the stream", "The game goes on", NULL, false},
};
#define MENU_ROWS ((int) (sizeof(MenuRows) / sizeof(MenuRows[0])))

static bool HasPsActions(void) {
    return Settings.bindings[SPOT_PS_ONCE] || Settings.bindings[SPOT_PS_TWICE] || Settings.bindings[SPOT_PS_THRICE];
}

void PlayBegin(void) {
    memset(&Now, 0, sizeof(Now));
    OsHoldPsButton(HasPsActions() ? Settings.psWay : 0);
}

void PlayEnd(void) {
    if (Now.touchesIgnored > 0) Journal("Touch screen: %u touches ignored, buttons or sticks were in use", Now.touchesIgnored);
    OsHoldPsButton(0);
}

static void Add(Wanted *wanted, int actionIndex) {
    const ActionInfo *action = &Actions[actionIndex];
    wanted->pad.buttons |= action->pad;
    if (action->leftTrigger) wanted->pad.leftTrigger = INT16_MAX;
    if (action->rightTrigger) wanted->pad.rightTrigger = INT16_MAX;
    wanted->mouse |= action->mouse;
    for (int i = 0; i < 2; i++) {
        const uint8_t key = action->keys[i];
        if (key == 0 || memchr(wanted->keys, key, (size_t) wanted->keyCount) != NULL) continue;
        if (wanted->keyCount < MAX_KEYS) wanted->keys[wanted->keyCount++] = key;
    }
}

static void StartShortcut(int action, uint64_t now) {
    if (Now.shortcutAt != 0) return;
    Now.shortcut = action;
    Now.shortcutAt = now;
    Now.heldKeys = 0;
    Now.heldSpots = 0;
    Now.heldSticks = false;
}

/* @return whether everything else has to wait */
static bool UpdateShortcut(Wanted *wanted, uint64_t now) {
    if (Now.shortcutAt == 0) return false;
    const uint64_t since = now - Now.shortcutAt;
    if (since >= SHORTCUT_AFTER_MS + SHORTCUT_PRESS_MS + SHORTCUT_REST_MS) {
        Now.shortcutAt = 0;
        if (Now.heldKeys != 0 || Now.heldSpots != 0 || Now.heldSticks) {
            Journal("Held back during the shortcut: buttons 0x%x, rear pad%s%s%s%s%s, sticks %s", (unsigned) Now.heldKeys,
                    Now.heldSpots == 0 ? " no" : "", Now.heldSpots & 1 ? " top left" : "",
                    Now.heldSpots & 2 ? " top right" : "", Now.heldSpots & 4 ? " bottom left" : "",
                    Now.heldSpots & 8 ? " bottom right" : "", Now.heldSticks ? "yes" : "no");
        }
        return false;
    }
    if (since >= SHORTCUT_AFTER_MS && since < SHORTCUT_AFTER_MS + SHORTCUT_PRESS_MS) Add(wanted, Now.shortcut);
    return true;
}

static bool IsSteamButton(int action) {
    return (Actions[action].pad & PAD_GUIDE) != 0;
}

/* @return the action to hold down right now, or 0 */
static int PsButton(bool down, uint64_t now) {
    if (!HasPsActions()) return 0;
    if (Now.psWithSystem) {
        if (down) {
            Now.psUpSince = now;
        } else if (now - Now.psUpSince > PS_RETURN_MS) {
            Now.psWithSystem = false;
            OsHoldPsButton(Settings.psWay);
        }
        return 0;
    }
    if (down && !Now.psDown) {
        Now.psSince = now;
    } else if (down && now - Now.psSince > PS_LONG_MS) {
        /* Still held, so the system sees the press from here on */
        Now.psWithSystem = true;
        Now.psPresses = 0;
        Now.psDown = false;
        Now.psUpSince = now;
        OsHoldPsButton(0);
        return 0;
    } else if (!down && Now.psDown) {
        Now.psPresses++;
        Now.psUpSince = now;
    }
    Now.psDown = down;

    /* Don't wait for presses that nothing is assigned to */
    int most = 3;
    while (most > 1 && Settings.bindings[SPOT_PS_ONCE + most - 1] == 0) most--;
    if (Now.psPresses > 0 && !down && (Now.psPresses >= most || now - Now.psUpSince > PS_SERIES_MS)) {
        const int presses = Now.psPresses < most ? Now.psPresses : most;
        Now.psAction = Settings.bindings[SPOT_PS_ONCE + presses - 1];
        if (IsSteamButton(Now.psAction)) {
            StartShortcut(Now.psAction, now);
        } else {
            Now.psActionUntil = now + PS_ACTION_MS;
        }
        Journal("PS button: %d x, does \"%s\"", presses, Actions[Now.psAction].label);
        Now.psPresses = 0;
    }
    return now < Now.psActionUntil ? Now.psAction : 0;
}

static int16_t Axis(float value) {
    if (value >= 1) return INT16_MAX;
    if (value <= -1) return INT16_MIN;
    return (int16_t) (value * INT16_MAX);
}

static float Within(float value) {
    return value < 0 ? 0 : value > 1 ? 1 : value;
}

/* A finger is never quite still, and would drag what it only meant to click */
static bool HasMoved(const Finger *finger) {
    const float x = finger->x - Now.touchX, y = (finger->y - Now.touchY) * SCREEN_H / SCREEN_W;
    if (x * x + y * y > TOUCH_STILL * TOUCH_STILL) Now.touchMoved = true;
    return Now.touchMoved;
}

static void Click(uint64_t now) {
    /* Not at once: some programs need to see the pointer arrive first */
    Now.clickFrom = now + CLICK_AFTER_MS;
    Now.clickUntil = Now.clickFrom + CLICK_MS;
}

/* The pointer goes where the finger is, and the left button is held down */
static void TouchDirect(IHS_Session *session, const Finger *finger, Wanted *wanted, bool busy, bool tapped,
                        uint64_t now) {
    float left, top, width, height;
    PictureArea(&left, &top, &width, &height);
    const float x = Within((Now.slideX * SCREEN_W - left) / width);
    const float y = Within((Now.slideY * SCREEN_H - top) / height);
    float oldX, oldY;
    const bool visible = LinkPointer(&oldX, &oldY);
    /* A game without a pointer turns the camera with the mouse, and a jump to the finger would spin it. So there
     * only a tap counts, which also brings the pointer back in menus. */
    if (finger != NULL && !Now.touching) Now.tapOnly = !visible;
    if (Now.tapOnly) {
        if (!tapped) return;
        IHS_SessionSendMousePosition(session, x, y);
        LinkMovePointer(x, y);
        Click(now);
        return;
    }
    if (finger == NULL) return;
    if (!Now.touching || (!busy && Now.touchMoved && (x != oldX || y != oldY))) {
        IHS_SessionSendMousePosition(session, x, y);
        LinkMovePointer(x, y);
    }
    /* Not in the frame of the first touch, see Click */
    if (Now.touching) wanted->mouse |= IHS_MOUSE_BUTTON_LEFT;
}

/* Like the touch pad of a laptop */
static void TouchPad(IHS_Session *session, const Finger *finger, Wanted *wanted, bool busy, bool tapped,
                     float slidX, float slidY, uint64_t now) {
    static const float speeds[] = {[FRONT_SLOW] = 0.5f, [FRONT_MEDIUM] = 1.0f, [FRONT_FAST] = 1.8f};
    float x, y;
    const bool visible = LinkPointer(&x, &y);
    if (finger != NULL && !Now.touching) Now.dragging = Now.clickUntil != 0 && now < Now.clickUntil + TAP_MS;
    if (finger == NULL) Now.dragging = false;
    if (tapped) Click(now);
    if (Now.dragging) wanted->mouse |= IHS_MOUSE_BUTTON_LEFT;

    Now.moveX += slidX * speeds[Settings.frontScreen];
    Now.moveY += slidY * speeds[Settings.frontScreen];
    /* What is left at the end always goes out, or the pointer would stop short */
    if ((Now.moveX == 0 && Now.moveY == 0) || (busy && finger != NULL)) return;
    if (visible) {
        x = Within(x + Now.moveX);
        y = Within(y + Now.moveY);
        IHS_SessionSendMousePosition(session, x, y);
        LinkMovePointer(x, y);
        Now.moveX = Now.moveY = 0;
    } else {
        /* In a game that turns the camera with the mouse, only the movement means something */
        const int dx = (int) (Now.moveX * MOUSE_WIDTH), dy = (int) (Now.moveY * MOUSE_WIDTH * SCREEN_H / SCREEN_W);
        if (dx != 0 || dy != 0) IHS_SessionSendMouseMovement(session, dx, dy);
        Now.moveX -= (float) dx / MOUSE_WIDTH;
        Now.moveY -= (float) dy / (MOUSE_WIDTH * SCREEN_H / SCREEN_W);
        if (finger == NULL) Now.moveX = Now.moveY = 0;
    }
}

/* Whether the hands are on the buttons and sticks, so that a touch on the screen is most likely an accident */
static bool HandsBusy(const Controls *controls, uint64_t now) {
    if ((controls->keys & ~(uint32_t) KEY_PS) != 0 || fabsf(controls->leftX) > STICK_USED ||
        fabsf(controls->leftY) > STICK_USED || fabsf(controls->rightX) > STICK_USED ||
        fabsf(controls->rightY) > STICK_USED) {
        Now.handsUntil = now + HANDS_BUSY_MS;
    }
    return now < Now.handsUntil;
}

static void Touch(IHS_Session *session, const Controls *controls, Wanted *wanted, bool busy, uint64_t now) {
    const bool handsBusy = HandsBusy(controls, now);
    if (Settings.frontScreen == FRONT_OFF) return;
    const Finger *finger = controls->frontCount > 0 ? &controls->front[0] : NULL;
    bool cancelled = false;
    if (finger == NULL) {
        Now.touchIgnored = false;
    } else if (handsBusy && !Now.touchIgnored) {
        Now.touchIgnored = cancelled = true;
        Now.touchesIgnored++;
    }
    if (Now.touchIgnored) finger = NULL;

    float slidX = 0, slidY = 0;
    if (finger != NULL) {
        if (!Now.touching) {
            Now.touchX = finger->x;
            Now.touchY = finger->y;
            Now.touchMoved = false;
            Now.touchSince = now;
        } else if (HasMoved(finger)) {
            slidX = finger->x - Now.slideX;
            slidY = finger->y - Now.slideY;
        }
        Now.slideX = finger->x;
        Now.slideY = finger->y;
    }
    const bool tapped = finger == NULL && Now.touching && !cancelled && !Now.touchMoved && !Now.dragging &&
                        now - Now.touchSince < TAP_MS;
    if (Settings.frontScreen == FRONT_DIRECT) {
        TouchDirect(session, finger, wanted, busy, tapped, now);
    } else {
        TouchPad(session, finger, wanted, busy, tapped, slidX, slidY, now);
    }
    if (now >= Now.clickFrom && now < Now.clickUntil) wanted->mouse |= IHS_MOUSE_BUTTON_LEFT;
    Now.touching = finger != NULL;
}

/* For finding out from the log whether a stick doesn't return to the middle */
static void WatchRightStick(const Controls *controls, uint64_t now) {
    if (controls->rightX == 0) {
        Now.rightSince = 0;
    } else if (Now.rightSince == 0) {
        Now.rightSince = now;
    } else if (now - Now.rightSince > RIGHT_STICK_LONG_MS && Now.rightReports < 20) {
        Journal("Right stick: not in the middle for %d s, now at %d%%", RIGHT_STICK_LONG_MS / 1000,
                (int) (controls->rightX * 100));
        Now.rightReports++;
        Now.rightSince = now;
    }
}

static void SendMouse(IHS_Session *session, uint8_t wanted) {
    static const IHS_StreamInputMouseButton buttons[] = {IHS_MOUSE_BUTTON_LEFT, IHS_MOUSE_BUTTON_RIGHT};
    for (int i = 0; i < 2; i++) {
        if (!((wanted ^ Now.mouse) & buttons[i])) continue;
        if (wanted & buttons[i]) {
            IHS_SessionSendMouseDown(session, buttons[i]);
        } else {
            IHS_SessionSendMouseUp(session, buttons[i]);
        }
    }
    Now.mouse = wanted;
}

static void SendKeys(IHS_Session *session, const Wanted *wanted) {
    /* Let go in reverse order, so that Shift or Alt goes last */
    for (int i = Now.keyCount - 1; i >= 0; i--) {
        if (memchr(wanted->keys, Now.keys[i], (size_t) wanted->keyCount) == NULL) {
            IHS_SessionSendKeyUp(session, Now.keys[i]);
        }
    }
    for (int i = 0; i < wanted->keyCount; i++) {
        if (memchr(Now.keys, wanted->keys[i], (size_t) Now.keyCount) == NULL) {
            IHS_SessionSendKeyDown(session, wanted->keys[i]);
        }
    }
    memcpy(Now.keys, wanted->keys, sizeof(Now.keys));
    Now.keyCount = wanted->keyCount;
}

/* @return the place on the rear pad that something is assigned to, or -1 */
static int RearSpot(const Finger *finger) {
    const float x = finger->x - 0.5f, y = finger->y - 0.5f;
    if (Settings.rearPad == REAR_SMALL && (fabsf(x) < REAR_GAP_W || fabsf(x) > REAR_SMALL_W ||
                                           fabsf(y) < REAR_GAP_H || fabsf(y) > REAR_SMALL_H)) {
        return -1;
    }
    return SPOT_REAR_TOP_LEFT + (x >= 0) + (y >= 0) * 2;
}

/* A finger counts for the place where it came down. One that rests elsewhere and slides doesn't press anything. */
static void Rear(const Controls *controls, Wanted *wanted, bool alone) {
    const int before = Now.rearCount;
    __typeof__(Now.rear) old;
    memcpy(old, Now.rear, sizeof(old));
    Now.rearCount = Settings.rearPad == REAR_OFF ? 0 : controls->rearCount;
    for (int i = 0; i < Now.rearCount; i++) {
        const Finger *finger = &controls->rear[i];
        int known = 0;
        while (known < before && old[known].id != finger->id) known++;
        Now.rear[i].id = finger->id;
        Now.rear[i].spot = known < before ? old[known].spot : RearSpot(finger);
        if (alone && Now.rear[i].spot >= 0) {
            /* Until this finger is lifted, or it would press something in the menu that just opened */
            Now.heldSpots |= 1u << (Now.rear[i].spot - SPOT_REAR_TOP_LEFT);
            Now.rear[i].spot = -1;
        }
        if (Now.rear[i].spot >= 0) Add(wanted, Settings.bindings[Now.rear[i].spot]);
    }
}

/* @return true to end the stream */
static bool UpdateMenu(uint32_t keys, Wanted *wanted, uint64_t now) {
    const uint32_t pressed = keys & ~Now.menuKeys;
    Now.menuKeys = keys;
    if (now < Now.menuActionUntil) Add(wanted, Now.menuAction);
    if (pressed & (KEY_UP | KEY_DOWN)) {
        Now.menuRow = (Now.menuRow + (pressed & KEY_UP ? MENU_ROWS - 1 : 1)) % MENU_ROWS;
        Now.menuSure = false;
    }
    if (pressed & KEY_CIRCLE) {
        Now.menu = false;
        Now.swallowed = keys;
    } else if ((pressed & KEY_CROSS) && now >= Now.menuActionUntil) {
        const MenuRow *row = &MenuRows[Now.menuRow];
        if (row->action == NULL) return true;
        if (row->risky && !Now.menuSure) {
            Now.menuSure = true;
            return false;
        }
        Now.menuSure = false;
        Now.menuAction = ActionByName(row->action);
        if (IsSteamButton(Now.menuAction)) {
            StartShortcut(Now.menuAction, now);
        } else {
            Now.menuActionUntil = now + PS_ACTION_MS;
        }
        Journal("Menu: \"%s\"", row->label);
    }
    return false;
}

void PlayDrawMenu(void) {
    if (!Now.menu) return;
    const int left = 40, top = 40, width = 440, line = 38;
    vita2d_draw_rectangle((float) left, (float) top, (float) width, (float) (line * MENU_ROWS + 66), RGBA8(0x24, 0x1a, 0x24, 0xe8));
    for (int i = 0; i < MENU_ROWS; i++) {
        const int y = top + 10 + i * line;
        const bool here = i == Now.menuRow;
        if (here) vita2d_draw_rectangle((float) left, (float) y, (float) width, (float) line, ACCENT);
        UiText(left + 16, y + 26, here ? ON_ACCENT : INK, 1.0f, MenuRows[i].label);
        UiTextRight(left + width - 16, y + 26, here ? ON_ACCENT : FAINT, 0.9f, MenuRows[i].does);
    }
    UiText(left + 16, top + line * MENU_ROWS + 44, Now.menuSure ? ALARM : FAINT, 1.0f,
           Now.menuSure ? "Unsaved progress is lost. Cross: close it" : "Cross: send      Circle: back to the game");
}

bool PlayUpdate(IHS_Session *session, const Controls *controls) {
    static const struct {
        uint32_t key;
        Spot spot;
    } buttons[] = {
            {KEY_CROSS, SPOT_CROSS}, {KEY_CIRCLE, SPOT_CIRCLE}, {KEY_SQUARE, SPOT_SQUARE},
            {KEY_TRIANGLE, SPOT_TRIANGLE}, {KEY_UP, SPOT_UP}, {KEY_DOWN, SPOT_DOWN}, {KEY_LEFT, SPOT_LEFT},
            {KEY_RIGHT, SPOT_RIGHT}, {KEY_L, SPOT_L}, {KEY_R, SPOT_R}, {KEY_SELECT, SPOT_SELECT},
            {KEY_START, SPOT_START},
    };
    const uint64_t now = OsMillis();
    Wanted wanted;
    memset(&wanted, 0, sizeof(wanted));

    uint32_t keys = controls->keys;
    if ((keys & QUIT_KEYS) == QUIT_KEYS) {
        if (Now.quitSince == 0) Now.quitSince = now;
        if (now - Now.quitSince >= QUIT_HOLD_MS) return true;
        /* A game shouldn't open its menu on the way out */
        keys &= ~(uint32_t) QUIT_KEYS;
    } else if (Now.quitSince != 0) {
        /* Let go early */
        Now.quitSince = 0;
        Now.menu = !Now.menu;
        Now.menuSure = false;
        Now.menuKeys = Now.swallowed = keys;
    }
    Now.swallowed &= controls->keys;
    keys &= ~Now.swallowed;
    static const Controls untouched;
    if (Now.menu) {
        if (UpdateMenu(keys, &wanted, now)) return true;
        controls = &untouched;
        keys = 0;
    }

    if (Settings.bindings[SPOT_CHORD] != 0) {
        if ((keys & CHORD_KEYS) == CHORD_KEYS) {
            if (!Now.chord) {
                Journal("L + R + Select: \"%s\"", Actions[Settings.bindings[SPOT_CHORD]].label);
                StartShortcut(Settings.bindings[SPOT_CHORD], now);
            }
            Now.chord = true;
        } else if ((keys & CHORD_KEYS) == 0) {
            Now.chord = false;
        }
        /* The last one to be let go shouldn't do anything in the menu that just opened */
        if (Now.chord) keys &= ~(uint32_t) CHORD_KEYS;
    }
    const bool alone = UpdateShortcut(&wanted, now);
    if (alone) {
        /* These don't count until they are let go, like the fingers in Rear */
        Now.heldKeys |= keys;
        Now.swallowed |= keys;
        keys = 0;
    }

    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        if (keys & buttons[i].key) Add(&wanted, Settings.bindings[buttons[i].spot]);
    }
    Rear(controls, &wanted, alone);
    Add(&wanted, PsButton((controls->keys & KEY_PS) != 0, now));
    const bool busy = IHS_SessionUnconfirmedMessages(session) > BUSY_MESSAGES;
    Touch(session, controls, &wanted, busy, now);
    WatchRightStick(controls, now);

    if (alone) {
        if (controls->leftX != 0 || controls->leftY != 0 || controls->rightX != 0 || controls->rightY != 0) Now.heldSticks = true;
    } else {
        wanted.pad.leftX = Axis(controls->leftX);
        wanted.pad.leftY = Axis(controls->leftY);
        wanted.pad.rightX = Axis(controls->rightX);
        wanted.pad.rightY = Axis(controls->rightY);
    }
    PadSet(session, &wanted.pad, busy, now);
    SendMouse(session, wanted.mouse);
    SendKeys(session, &wanted);
    return false;
}

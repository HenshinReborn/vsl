#include "actions.h"

#include <string.h>

#include "store.h"

#define PAD(id, label, bit) {id, label, bit, 0, 0, 0, {0, 0}}
#define KEYS(id, label, first, second) {id, label, 0, 0, 0, 0, {first, second}}

enum { USB_ENTER = 40, USB_ESCAPE = 41, USB_TAB = 43, USB_SPACE = 44, USB_F4 = 61, USB_SHIFT = 225, USB_ALT = 226 };

const ActionInfo Actions[] = {
        PAD("none", "Nothing", 0),
        PAD("a", "A", PAD_A),
        PAD("b", "B", PAD_B),
        PAD("x", "X", PAD_X),
        PAD("y", "Y", PAD_Y),
        PAD("lb", "LB", PAD_LEFT_SHOULDER),
        PAD("rb", "RB", PAD_RIGHT_SHOULDER),
        {"lt", "LT", 0, 1, 0, 0, {0, 0}},
        {"rt", "RT", 0, 0, 1, 0, {0, 0}},
        PAD("l3", "Left stick click", PAD_LEFT_STICK),
        PAD("r3", "Right stick click", PAD_RIGHT_STICK),
        PAD("up", "D-pad up", PAD_UP),
        PAD("down", "D-pad down", PAD_DOWN),
        PAD("left", "D-pad left", PAD_LEFT),
        PAD("right", "D-pad right", PAD_RIGHT),
        PAD("back", "Back", PAD_BACK),
        PAD("start", "Start", PAD_START),
        PAD("steam", "Steam menu", PAD_GUIDE),
        {"mouse-left", "Left mouse button", 0, 0, 0, 1, {0, 0}},
        {"mouse-right", "Right mouse button", 0, 0, 0, 2, {0, 0}},
        KEYS("escape", "Escape key", USB_ESCAPE, 0),
        KEYS("enter", "Enter key", USB_ENTER, 0),
        KEYS("space", "Space key", USB_SPACE, 0),
        KEYS("tab", "Tab key", USB_TAB, 0),
        KEYS("overlay", "Steam overlay (Shift+Tab)", USB_SHIFT, USB_TAB),
        KEYS("switch-window", "Next window (Alt+Tab)", USB_ALT, USB_TAB),
        KEYS("full-screen", "Full screen (Alt+Enter)", USB_ALT, USB_ENTER),
        KEYS("close-window", "Close window (Alt+F4)", USB_ALT, USB_F4),
};
const int ActionCount = sizeof(Actions) / sizeof(Actions[0]);

const SpotInfo Spots[SPOT_COUNT] = {
        [SPOT_CROSS] = {"cross", "Cross", "a"},
        [SPOT_CIRCLE] = {"circle", "Circle", "b"},
        [SPOT_SQUARE] = {"square", "Square", "x"},
        [SPOT_TRIANGLE] = {"triangle", "Triangle", "y"},
        [SPOT_UP] = {"up", "Up", "up"},
        [SPOT_DOWN] = {"down", "Down", "down"},
        [SPOT_LEFT] = {"left", "Left", "left"},
        [SPOT_RIGHT] = {"right", "Right", "right"},
        [SPOT_L] = {"l", "L", "lb"},
        [SPOT_R] = {"r", "R", "rb"},
        [SPOT_SELECT] = {"select", "Select", "back"},
        [SPOT_START] = {"start", "Start", "start"},
        [SPOT_REAR_TOP_LEFT] = {"rear-top-left", "Rear pad, top left", "lt"},
        [SPOT_REAR_TOP_RIGHT] = {"rear-top-right", "Rear pad, top right", "rt"},
        [SPOT_REAR_BOTTOM_LEFT] = {"rear-bottom-left", "Rear pad, bottom left", "l3"},
        [SPOT_REAR_BOTTOM_RIGHT] = {"rear-bottom-right", "Rear pad, bottom right", "r3"},
        [SPOT_PS_ONCE] = {"ps-once", "PS button, once", "steam"},
        [SPOT_PS_TWICE] = {"ps-twice", "PS button, twice", "overlay"},
        [SPOT_PS_THRICE] = {"ps-thrice", "PS button, 3 times", "switch-window"},
        [SPOT_CHORD] = {"l-r-select", "L + R + Select together", "steam"},
};

int ActionByName(const char *id) {
    for (int i = 0; i < ActionCount; i++) {
        if (strcmp(Actions[i].id, id) == 0) return i;
    }
    return 0;
}

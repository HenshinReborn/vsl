/* VSL: play games from your own PC on a PS Vita, at home or away. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "ihs/pad.h"
#include "journal.h"
#include "link.h"
#include "menus.h"
#include "os.h"
#include "picture.h"
#include "play.h"
#include "remote.h"
#include "sound.h"
#include "store.h"
#include "ui.h"
#include "wifi.h"

#ifndef VERSION
#define VERSION "dev"
#endif

/* Room for the Rust tunnel, ihslib and FreeType. Read by the C library when it starts. */
unsigned int _newlib_heap_size_user = 80 * 1024 * 1024;
unsigned int sceUserMainThreadStackSize = 1024 * 1024;

#define FLUSH_EVERY_MS 1000
#define ADDRESS_EVERY_MS 2000
/* Without a new picture for this long, say what is going on. A still screen is normal and brings
 * next to no data, so the message depends on how much arrives. */
#define FROZEN_MS 3000
#define FROZEN_KILOBITS 400

static bool Quit, InMenus;
static uint64_t SelectedId;

static void UpdateHome(uint32_t pressed) {
    IHS_HostInfo hosts[MAX_HOSTS];
    const int count = LinkGetHosts(hosts, MAX_HOSTS);
    if (pressed & KEY_START) Quit = true;
    if (pressed & KEY_SQUARE) RemoteToggle();
    if (RemoteNeedsLogin()) return;
    if (pressed & KEY_TRIANGLE) {
        MenusOpen();
        InMenus = true;
        return;
    }
    if (count == 0) return;
    /* The list can change at any moment, so the choice is a computer and not a line */
    int at = 0;
    while (at < count && hosts[at].clientId != SelectedId) at++;
    if (at == count) at = 0;
    if (pressed & KEY_UP) at = (at + count - 1) % count;
    if (pressed & KEY_DOWN) at = (at + 1) % count;
    SelectedId = hosts[at].clientId;
    if (pressed & KEY_CROSS) LinkConnect(&hosts[at]);
}

static void DrawStatus(void) {
    static uint64_t checkedAt;
    static char address[32];
    static bool online;
    const uint64_t now = OsMillis();
    if (checkedAt == 0 || now - checkedAt > ADDRESS_EVERY_MS) {
        checkedAt = now;
        online = OsAddress(address, sizeof(address));
    }
    UiTextRight(SCREEN_W - MARGIN, 53, online ? FAINT : ALARM, 1.0f, online ? address : "Wi-Fi is off");
}

static void DrawHome(void) {
    UiTitle("VSL");
    UiText(MARGIN + 100, 53, FAINT, 1.0f, "An unofficial Steam streaming client for the PS Vita");
    DrawStatus();
    if (RemoteNeedsLogin()) {
        RemoteDrawLogin(UiFont());
        UiHints("Square: cancel      Start: quit");
        return;
    }
    IHS_HostInfo hosts[MAX_HOSTS];
    const int count = LinkGetHosts(hosts, MAX_HOSTS);
    if (count == 0) {
        UiText(MARGIN + 16, 130, INK, 1.2f, "Looking for your computer...");
        int y = UiTextWrapped(MARGIN + 16, 172, 800, FAINT, 1.0f,
                              "Steam has to be running there, with Remote Play switched on in its settings.");
        UiTextWrapped(MARGIN + 16, y + 6, 800, FAINT, 1.0f,
                      RemoteEnabled() ? "Away from home, the bridge program has to be running there too."
                                      : "The Vita and the computer have to be on the same network.");
    }
    for (int i = 0; i < count; i++) {
        const bool selected = hosts[i].clientId == SelectedId || (i == 0 && SelectedId == 0);
        const char *note = hosts[i].gamesRunning ? "In a game" : LinkIsRemote(&hosts[i]) ? "Away from home" : "At home";
        UiRow(92 + i * 40, 40, selected, hosts[i].hostname, note);
    }

    char remote[128];
    const bool trouble = RemoteStatusText(remote, sizeof(remote));
    vita2d_draw_rectangle(MARGIN, 424, SCREEN_W - 2 * MARGIN, 54, PANEL);
    UiText(MARGIN + 16, 457, trouble ? ALARM : INK, 1.0f, remote);
    UiHints(RemoteEnabled() ? "Cross: play    Square: remote off    Triangle: settings    Start: quit"
                            : "Cross: play    Square: play away from home    Triangle: settings    Start: quit");
}

static void DrawWaiting(void) {
    char text[128];
    UiTitle(LinkHostName());
    switch (LinkGetState()) {
        case LINK_PAIRING:
            UiTextMiddle(170, INK, 1.2f, "Type this PIN into Steam on the computer:");
            UiTextMiddle(270, ACCENT, 3.0f, LinkPin());
            UiTextMiddle(340, FAINT, 1.0f, "This is only needed once for each computer.");
            break;
        case LINK_PROBLEM:
            UiTextWrapped(MARGIN + 20, 220, SCREEN_W - 2 * MARGIN - 40, INK, 1.2f, LinkProblem());
            break;
        case LINK_RETURNING:
            UiTextMiddle(250, INK, 1.2f, WifiIsUp() ? "The connection was lost. Going back to the game..."
                                                    : "The Vita's Wi-Fi is gone. Waiting for it to return...");
            UiTextMiddle(290, FAINT, 1.0f, "The game is still running on the computer.");
            break;
        case LINK_ENDING:
            UiTextMiddle(270, INK, 1.2f, "Ending the stream...");
            break;
        default:
            snprintf(text, sizeof(text), "Connecting to %.64s...", LinkHostName());
            UiTextMiddle(270, INK, 1.2f, text);
            UiTextMiddle(330, FAINT, 1.0f, "L + R + Select: Steam menu      L + R + Start: more, or hold to end the stream");
            break;
    }
    if (LinkGetState() != LINK_ENDING) {
        UiHints(LinkGetState() == LINK_PROBLEM ? "Circle: back" : "Circle: cancel");
    }
}

static void DrawPointer(void) {
    float x, y, left, top, width, height;
    if (!LinkPointer(&x, &y)) return;
    PictureArea(&left, &top, &width, &height);
    x = left + x * width;
    y = top + y * height;
    /* An arrow head, dark around light, built from lines */
    for (int i = 0; i < 18; i++) vita2d_draw_rectangle(x - 1, y - 1 + (float) i, 3 + (float) i * 0.7f, 1, PAPER);
    for (int i = 2; i < 15; i++) vita2d_draw_rectangle(x, y + (float) i, (float) i * 0.7f - 0.5f, 1, INK);
}

static void DrawStream(void) {
    PictureNumbers picture;
    SoundNumbers sound;
    LinkNumbers link;
    char text[192];
    const bool visible = PictureDraw();
    PictureGetNumbers(&picture);
    SoundGetNumbers(&sound);
    LinkGetNumbers(&link);
    if (!visible) UiTextMiddle(260, INK, 1.2f, "Waiting for the picture...");
    DrawPointer();
    PlayDrawMenu();

    const bool silent = picture.ageMs > FROZEN_MS && link.packets == 0;
    const bool frozen = picture.ageMs > FROZEN_MS && (!visible || link.kilobits > FROZEN_KILOBITS);
    if (silent || frozen) {
        if (!WifiIsUp()) {
            snprintf(text, sizeof(text), "The Vita's Wi-Fi is gone. Waiting for it to return...");
        } else if (silent) {
            snprintf(text, sizeof(text), "Nothing arrives from the computer. Is the network still there?");
        } else {
            snprintf(text, sizeof(text), "No picture for %u s. Receiving %d kbit/s in %d packets, %u decoding errors.",
                     picture.ageMs / 1000, link.kilobits, link.packets, picture.errors);
        }
        vita2d_draw_rectangle(0, 500, SCREEN_W, 44, RGBA8(0x24, 0x1a, 0x24, 0xd0));
        UiText(MARGIN, 529, ALARM, 1.0f, text);
    } else if (Settings.showNumbers) {
        snprintf(text, sizeof(text), "%dx%d  %d fps  %d ms  %d kbit/s  errors %u  sound %d ms, %u gaps%s",
                 picture.width, picture.height, picture.fps, picture.decodeMs, link.kilobits, picture.errors,
                 sound.bufferedMs, sound.gaps, PadInUse() ? "" : "  no gamepad yet");
        vita2d_draw_rectangle(0, 0, SCREEN_W, 30, RGBA8(0x24, 0x1a, 0x24, 0xb0));
        UiText(12, 22, INK, 1.0f, text);
    }
}

static void LogStream(void) {
    static uint64_t last;
    const uint64_t now = OsMillis();
    if (now - last < 5000) return;
    last = now;
    PictureNumbers picture;
    SoundNumbers sound;
    LinkNumbers link;
    PictureGetNumbers(&picture);
    SoundGetNumbers(&sound);
    LinkGetNumbers(&link);
    Journal("Stream: %d fps, decoding %d ms, %u errors, %d kbit/s, %d packets/s (%d messages, %d repeats, %d confirmations), round trip %d ms, sound %d ms, %u gaps, pad %s, Wi-Fi %d%%",
            picture.fps, picture.decodeMs, picture.errors, link.kilobits, link.packets, link.messages,
            link.repeats, link.confirmations, link.roundTrip, sound.bufferedMs, sound.gaps,
            PadInUse() ? "in use" : "not opened", WifiSignal());
}

int main(void) {
    const bool tookOver = StoreTakeOver();
    OsMakeDirs();
    JournalOpen();
    Journal("VSL " VERSION);
    if (!tookOver) Journal("The folder of the old app can't be moved: error %d", errno);
    StoreLoad();
    if (!UiOpen()) Journal("No font");
    const bool network = OsStart();
    if (!network) Journal("The network can't be started");
    if (network) {
        RemoteInit();
        LinkOpen();
    }

    Controls controls;
    uint32_t before = ~0u;
    bool playing = false;
    uint64_t flushedAt = 0;
    while (!Quit) {
        OsReadControls(&controls);
        const uint32_t pressed = controls.keys & ~before;
        before = controls.keys;
        if (network) {
            WifiUpdate(&controls);
            RemoteUpdate();
            LinkUpdate();
        }

        const LinkState state = LinkGetState();
        IHS_Session *session = LinkSession();
        if (playing != (session != NULL)) {
            playing = !playing;
            if (playing) {
                PlayBegin();
            } else {
                PlayEnd();
            }
        }
        if (state != LINK_IDLE) OsStayAwake();
        if (session != NULL) {
            if (PlayUpdate(session, &controls)) LinkCancel();
            LogStream();
        } else if (state != LINK_IDLE) {
            if (pressed & KEY_CIRCLE) LinkCancel();
        } else if (InMenus) {
            InMenus = MenusUpdate(pressed);
        } else {
            UpdateHome(pressed);
        }

        vita2d_start_drawing();
        vita2d_clear_screen();
        if (LinkGetState() == LINK_STREAMING) {
            DrawStream();
        } else if (LinkGetState() != LINK_IDLE) {
            DrawWaiting();
        } else if (InMenus) {
            MenusDraw();
        } else {
            DrawHome();
        }
        vita2d_end_drawing();
        vita2d_swap_buffers();

        const uint64_t now = OsMillis();
        if (now - flushedAt > FLUSH_EVERY_MS) {
            flushedAt = now;
            JournalFlush();
        }
    }

    Journal("Bye");
    if (network) {
        LinkClose();
        RemoteStop();
    }
    OsStop();
    UiClose();
    JournalClose();
    OsAbandon();
    return 0;
}

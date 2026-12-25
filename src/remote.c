#include "remote.h"

#include <stdio.h>
#include <string.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>

#include "ihs/net.h"
#include "journal.h"
#include "os.h"
#include "vsl_tunnel.h"
#include "wifi.h"

/* Keeps the sign-in, so it outlives the app */
#define STATE_DIR DATA_DIR "/tailscale"
/* Exists while remote streaming is switched on. */
#define FLAG_PATH DATA_DIR "/remote.on"
#define DEVICE_HOSTNAME "vsl-vita"

#define RETRY_US (5 * 1000000ull)
#define STATUS_INTERVAL_US 250000ull
#define MAX_PEERS 32
/* The largest QR code there is */
#define QR_MAX (177 * 177)

#define COLOR_TEXT RGBA8(0xff, 0xff, 0xff, 0xff)
#define COLOR_DIM RGBA8(0x9a, 0xa4, 0xb5, 0xff)
#define COLOR_BLACK RGBA8(0, 0, 0, 0xff)


static bool Enabled;
static TunnelStatus Status;
static int PeersOnline, PeersTotal;
static uint64_t LastStatus, LastStart;
static unsigned WifiSeen;
static char QRText[sizeof(Status.loginUrl)];
static uint8_t QRModules[QR_MAX];
static size_t QRSize;

static void Start(uint64_t now) {
    LastStart = now;
    sceIoMkdir(STATE_DIR, 0777);
    /* False while the previous connection is still winding down; the next attempt gets it */
    if (TunnelStart(STATE_DIR, DEVICE_HOSTNAME, NULL, NULL)) Journal("Remote: connecting to Tailscale");
}

void RemoteInit(void) {
    SceIoStat stat;
    Enabled = sceIoGetstat(FLAG_PATH, &stat) >= 0;
    NetUseTunnel(Enabled);
}

void RemoteStop(void) {
    NetUseTunnel(false);
    if (Enabled) TunnelStop();
}

bool RemoteEnabled(void) {
    return Enabled;
}

void RemoteRestart(void) {
    if (!Enabled) return;
    Journal("Remote: connecting anew");
    TunnelStop();
    /* RemoteUpdate starts it again as soon as it has wound down */
    LastStart = 0;
}

void RemoteToggle(void) {
    Enabled = !Enabled;
    NetUseTunnel(Enabled);
    if (Enabled) {
        SceUID fd = sceIoOpen(FLAG_PATH, SCE_O_WRONLY | SCE_O_CREAT, 0666);
        if (fd >= 0) sceIoClose(fd);
        LastStart = 0;
    } else {
        sceIoRemove(FLAG_PATH);
        TunnelStop();
        Journal("Remote: switched off");
    }
    LastStatus = 0;
}

static const char *StateName(int state) {
    switch (state) {
        case TUNNEL_OFF:
            return "off";
        case TUNNEL_CONNECTING:
            return "connecting";
        case TUNNEL_NEEDS_LOGIN:
            return "waiting for sign-in";
        case TUNNEL_ONLINE:
            return "online";
        default:
            return "failed";
    }
}

void RemoteUpdate(void) {
    if (!Enabled) return;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (LastStatus != 0 && now - LastStatus < STATUS_INTERVAL_US) return;
    LastStatus = now;

    /* The tunnel doesn't notice by itself that its connections are gone */
    if (WifiSeen != WifiReturns()) {
        WifiSeen = WifiReturns();
        RemoteRestart();
    }

    TunnelStatus status;
    TunnelGetStatus(&status);
    if (status.state != Status.state) {
        Journal("Remote: %s%s%s", StateName(status.state), status.error[0] != '\0' ? ": " : "", status.error);
    }
    Status = status;

    /* A failure while it still runs is for the library to sort out; Start does nothing then */
    if ((status.state == TUNNEL_OFF || status.state == TUNNEL_FAILED) &&
        (LastStart == 0 || now - LastStart > RETRY_US)) {
        Start(now);
    }

    TunnelPeer peers[MAX_PEERS];
    PeersTotal = (int) TunnelGetPeers(peers, MAX_PEERS);
    PeersOnline = 0;
    for (int i = 0; i < PeersTotal; i++) {
        if (peers[i].online) PeersOnline++;
    }
    if (strcmp(QRText, status.loginUrl) != 0) {
        memcpy(QRText, status.loginUrl, sizeof(QRText));
        QRSize = QRText[0] != '\0' ? TunnelQR(QRText, QRModules, sizeof(QRModules)) : 0;
    }
}

bool RemoteNeedsLogin(void) {
    return Enabled && Status.state == TUNNEL_NEEDS_LOGIN && QRText[0] != '\0';
}

bool RemoteStatusText(char *text, size_t size) {
    if (!Enabled) {
        snprintf(text, size, "Remote: off");
        return false;
    }
    switch (Status.state) {
        case TUNNEL_ONLINE:
            snprintf(text, size, "Remote: on, %d of %d devices online", PeersOnline, PeersTotal);
            return PeersOnline == 0;
        case TUNNEL_NEEDS_LOGIN:
            snprintf(text, size, "Remote: getting sign-in code...");
            return false;
        case TUNNEL_FAILED:
            snprintf(text, size, "Remote: %.95s", Status.error[0] != '\0' ? Status.error : "connection failed");
            return true;
        default:
            snprintf(text, size, "Remote: connecting...");
            return false;
    }
}

void RemoteDrawLogin(vita2d_pgf *font) {
    const int side = 290, left = 48, top = 112;
    if (QRSize > 0) {
        /* Codes need a light margin of four modules */
        const int module = side / (int) (QRSize + 8);
        const int total = module * (int) (QRSize + 8);
        vita2d_draw_rectangle(left, top, total, total, COLOR_TEXT);
        for (size_t y = 0; y < QRSize; y++) {
            /* Runs of dark modules in one go: this is drawn every frame */
            for (size_t x = 0; x < QRSize;) {
                size_t end = x;
                while (end < QRSize && QRModules[y * QRSize + end]) end++;
                if (end > x) {
                    vita2d_draw_rectangle(left + module * (float) (x + 4), top + module * (float) (y + 4),
                                          module * (float) (end - x), module, COLOR_BLACK);
                    x = end;
                } else {
                    x++;
                }
            }
        }
    }
    const int x = left + side + 28;
    vita2d_pgf_draw_text(font, x, 146, COLOR_TEXT, 1.2f, "Sign in to Tailscale");
    vita2d_pgf_draw_text(font, x, 188, COLOR_DIM, 1.0f, "1. Scan the code with your phone.");
    vita2d_pgf_draw_text(font, x, 216, COLOR_DIM, 1.0f, "2. Sign in with the account your PC's network uses.");
    vita2d_pgf_draw_text(font, x, 244, COLOR_DIM, 1.0f, "3. Approve the device. This screen then closes.");
    vita2d_pgf_draw_text(font, x, 292, COLOR_DIM, 1.0f, "Or open this address:");
    vita2d_pgf_draw_text(font, x, 320, COLOR_TEXT, 1.0f, QRText);
    vita2d_pgf_draw_text(font, x, 368, COLOR_DIM, 1.0f, "Only needed once.");
}

bool RemoteIsAddress(const uint8_t ip[4]) {
    return ip[0] == 100 && (ip[1] & 0xc0) == 0x40;
}

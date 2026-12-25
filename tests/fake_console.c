#include "fake.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "ihs/net.h"
#include "ihs_buffer.h"
#include "journal.h"
#include "picture.h"
#include "remote.h"
#include "vita2d.h"

Controls FakeControls;
bool FakeAbandoned, FakePsHeld, FakeNeedsLogin;
unsigned FakeFrames;
int FakeSoundPeak;
bool FakeSoundOverwritten;

/* ---- os.h ---- */
bool OsStart(void) { return true; }
void OsStop(void) {}
uint64_t OsMillis(void) {
    static uint64_t start;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    const uint64_t now = (uint64_t) t.tv_sec * 1000 + (uint64_t) t.tv_nsec / 1000000;
    uint64_t expected = 0;
    __atomic_compare_exchange_n(&start, &expected, now - 1000, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return now - __atomic_load_n(&start, __ATOMIC_SEQ_CST);
}
void OsRandom(void *out, size_t size) { if (getrandom(out, size, 0) < 0) abort(); }
void OsReadControls(Controls *out) { *out = FakeControls; }
void OsHoldPsButton(int way) { FakePsHeld = way != 0; }
bool FakeWifiGone;
int OsWifiReason(void) { return 0; }
bool OsWifi(int *signal) { *signal = 70; return !FakeWifiGone; }
void OsStayAwake(void) {}
bool OsAddress(char *out, size_t size) { snprintf(out, size, "192.168.1.23"); return true; }
void OsMakeDirs(void) { mkdir(DATA_DIR, 0777); }
void OsAbandon(void) { FakeAbandoned = true; }
int OsAudioOpen(int frames) { return frames; }
void OsAudioWrite(int port, const int16_t *samples) {
    static const int16_t *playing;
    static int16_t copy[4096];
    const size_t size = (size_t) port * 4;
    if (playing != NULL && memcmp(playing, copy, size) != 0) FakeSoundOverwritten = true;
    playing = samples;
    memcpy(copy, samples, size);
    int peak = 0;
    for (int i = 0; i < port * 2; i++) if (abs(samples[i]) > peak) peak = abs(samples[i]);
    if (peak > __atomic_load_n(&FakeSoundPeak, __ATOMIC_RELAXED)) __atomic_store_n(&FakeSoundPeak, peak, __ATOMIC_RELAXED);
    usleep((useconds_t) (port * 1000000LL / 48000));
}
void OsAudioClose(int port) { (void) port; }

/* ---- Network: ihslib's own code for PCs, with these two in between ---- */
static pthread_mutex_t NetGuard = PTHREAD_MUTEX_INITIALIZER;
static NetNumbers Net;
void NetUseTunnel(bool use) { (void) use; }
void NetGetNumbers(NetNumbers *out) { pthread_mutex_lock(&NetGuard); *out = Net; pthread_mutex_unlock(&NetGuard); }
ssize_t TestSendTo(int fd, const void *data, size_t size, int flags, const struct sockaddr *to, socklen_t length) {
    struct sockaddr_in address = *(const struct sockaddr_in *) to;
    if (address.sin_addr.s_addr == INADDR_BROADCAST) address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return sendto(fd, data, size, flags, (struct sockaddr *) &address, length);
}
ssize_t TestRecvFrom(int fd, void *data, size_t size, int flags, struct sockaddr *from, socklen_t *length) {
    const ssize_t got = recvfrom(fd, data, size, flags, from, length);
    if (got > 0 && ntohs(((struct sockaddr_in *) from)->sin_port) != 27036) {
        pthread_mutex_lock(&NetGuard);
        Net.packets++;
        Net.bytes += (uint32_t) got;
        Net.lastPacket = OsMillis();
        pthread_mutex_unlock(&NetGuard);
    }
    return got;
}

/* ---- remote.h ---- */
static bool RemoteOn;
void RemoteInit(void) {}
void RemoteStop(void) {}
void RemoteToggle(void) { RemoteOn = !RemoteOn; }
void RemoteUpdate(void) {}
unsigned FakeTunnelRestarts;
void RemoteRestart(void) { FakeTunnelRestarts++; }
bool RemoteEnabled(void) { return RemoteOn; }
bool RemoteNeedsLogin(void) { return RemoteOn && FakeNeedsLogin; }
bool RemoteStatusText(char *text, size_t size) {
    snprintf(text, size, RemoteOn ? "Remote: on, 2 of 3 devices online" : "Remote: off");
    return false;
}
void RemoteDrawLogin(vita2d_pgf *font) { (void) font; }

/* ---- picture.h: checks what arrives instead of decoding it ---- */
static pthread_mutex_t PictureGuard = PTHREAD_MUTEX_INITIALIZER;
static PictureNumbers Pictures;
static uint64_t LastPicture;
static uint32_t Expected;
static int Count;
bool PictureReserve(int w, int h) { (void) w; (void) h; memset(&Pictures, 0, sizeof(Pictures)); LastPicture = OsMillis(); Count = 0; return true; }
void PictureRelease(void) {}
static int VideoStart(IHS_Session *s, const IHS_StreamVideoConfig *c, void *x) {
    (void) s; (void) x;
    pthread_mutex_lock(&PictureGuard);
    Pictures.width = (int) c->width; Pictures.height = (int) c->height; Expected = 0;
    pthread_mutex_unlock(&PictureGuard);
    return 0;
}
static IHS_StreamVideoSubmitResult VideoSubmit(IHS_Session *s, IHS_Buffer *data, IHS_StreamVideoFrameFlag f, void *x) {
    (void) s; (void) f; (void) x;
    const uint8_t *bytes = IHS_BufferPointer(data);
    /* The host sends a start code, the size, and then bytes that count up */
    uint32_t size;
    memcpy(&size, bytes + 5, 4);
    bool right = data->size == size && bytes[3] == 1;
    for (size_t i = 9; right && i < size; i++) right = bytes[i] == (uint8_t) (i % 251);
    pthread_mutex_lock(&PictureGuard);
    if (right) Count++; else Pictures.errors++;
    LastPicture = OsMillis();
    pthread_mutex_unlock(&PictureGuard);
    return IHS_StreamVideoSubmitOK;
}
static void VideoStop(IHS_Session *s, void *x) { (void) s; (void) x; }
const IHS_StreamVideoCallbacks PictureCallbacks = {.start = VideoStart, .submit = VideoSubmit, .stop = VideoStop};
bool PictureDraw(void) {
    pthread_mutex_lock(&PictureGuard);
    const bool any = Count > 0;
    pthread_mutex_unlock(&PictureGuard);
    if (any) vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(60, 90, 120, 255));
    return any;
}
void PictureArea(float *x, float *y, float *w, float *h) { *x = *y = 0; *w = 960; *h = 544; }
void PictureGetNumbers(PictureNumbers *out) {
    pthread_mutex_lock(&PictureGuard);
    Pictures.ageMs = (unsigned) (OsMillis() - LastPicture);
    Pictures.fps = Count;
    *out = Pictures;
    pthread_mutex_unlock(&PictureGuard);
}

/* ---- vita2d ---- */
static uint8_t Screen[544][960][3];
static unsigned ClearColor;
static FT_Library Library;
static FT_Face Face;
void vita2d_init(void) {
    if (FT_Init_FreeType(&Library) || FT_New_Face(Library, "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 0, &Face)) abort();
}
void vita2d_fini(void) { FT_Done_Face(Face); FT_Done_FreeType(Library); }
void vita2d_set_clear_color(unsigned c) { ClearColor = c; }
void vita2d_set_vblank_wait(int e) { (void) e; }
void vita2d_wait_rendering_done(void) {}
void vita2d_start_drawing(void) {}
static void Dot(int x, int y, unsigned color, unsigned cover) {
    if (x < 0 || y < 0 || x >= 960 || y >= 544) return;
    const unsigned alpha = (color >> 24) * cover / 255;
    for (int i = 0; i < 3; i++) {
        const unsigned c = color >> (8 * i) & 255;
        Screen[y][x][i] = (uint8_t) ((Screen[y][x][i] * (255 - alpha) + c * alpha) / 255);
    }
}
void vita2d_draw_rectangle(float x, float y, float w, float h, unsigned color) {
    for (int j = (int) (y + .5f); j < (int) (y + h + .5f); j++)
        for (int i = (int) (x + .5f); i < (int) (x + w + .5f); i++) Dot(i, j, color, 255);
}
void vita2d_clear_screen(void) { vita2d_draw_rectangle(0, 0, 960, 544, ClearColor); }
void vita2d_end_drawing(void) {}
void vita2d_swap_buffers(void) { FakeFrames++; TestFrame(); usleep(16000); }
vita2d_pgf *vita2d_load_default_pgf(void) { return (vita2d_pgf *) &Face; }
void vita2d_free_pgf(vita2d_pgf *f) { (void) f; }
static int Text(int x, int y, unsigned color, float scale, const char *text, bool draw) {
    int at = x;
    /* DejaVu is wider than the console's font, so what fits here fits there */
    FT_Set_Pixel_Sizes(Face, 0, (FT_UInt) (17 * scale));
    for (; *text != '\0'; text++) {
        FT_Load_Char(Face, (FT_ULong) (uint8_t) *text, FT_LOAD_RENDER);
        const FT_GlyphSlot g = Face->glyph;
        if (draw) for (unsigned j = 0; j < g->bitmap.rows; j++) for (unsigned i = 0; i < g->bitmap.width; i++)
            Dot(at + g->bitmap_left + (int) i, y - g->bitmap_top + (int) j, color, g->bitmap.buffer[j * (unsigned) g->bitmap.pitch + i]);
        at += (int) (g->advance.x >> 6);
    }
    if (draw && at > 960) { fprintf(stderr, "TEXT TOO WIDE: ends at %d\n", at); }
    return at - x;
}
int vita2d_pgf_draw_text(vita2d_pgf *f, int x, int y, unsigned c, float s, const char *t) { (void) f; return Text(x, y, c, s, t, true); }
int vita2d_pgf_text_width(vita2d_pgf *f, float s, const char *t) { (void) f; return Text(0, 0, 0, s, t, false); }
void FakeScreenshot(const char *path) {
    FILE *file = fopen(path, "wb");
    fprintf(file, "P6 960 544 255\n");
    fwrite(Screen, 1, sizeof(Screen), file);
    fclose(file);
}

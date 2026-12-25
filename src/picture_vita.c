#include "picture.h"

#include <malloc.h>
#include <pthread.h>
#include <string.h>

#include <psp2/kernel/sysmem.h>
#include <psp2/sysmodule.h>
#include <psp2/videodec.h>
#include <vita2d.h>

#include "h264.h"
#include "journal.h"
#include "os.h"

#define ALIGN(x, to) (((x) + (to) - 1) & ~((to) - 1))
/* One being decoded into, the newest one, the one on screen, and the one the GPU may still read */
#define SLOTS 4
/* After this many failures in a row the decoder is made anew */
#define ERRORS_BEFORE_RESET 3

static vita2d_texture *Slots[SLOTS];
/* The size of the picture in each of them */
static int SlotW[SLOTS], SlotH[SLOTS];
static int RoomW, RoomH;

static pthread_mutex_t Guard = PTHREAD_MUTEX_INITIALIZER;
/* Slot numbers, or -1. Changed only with the guard held. */
static int Newest = -1, Shown = -1, ShownBefore = -1;
static PictureNumbers Numbers;
static uint64_t LastPicture, SecondStart;
static int SecondCount, SecondDecodeMs;

/* Used only by the session's video thread */
static SceAvcdecCtrl Decoder;
static SceUID DecoderBlock = -1;
static bool LibraryReady, DecoderReady;
static int StreamW, StreamH, FailuresInRow;
static uint8_t *Packet;
static size_t PacketRoom;

bool PictureReserve(int width, int height) {
    PictureRelease();
    RoomW = ALIGN(width, 16);
    RoomH = ALIGN(height, 16);
    for (int i = 0; i < SLOTS; i++) {
        Slots[i] = vita2d_create_empty_texture_format(RoomW, RoomH, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8);
        if (Slots[i] == NULL) {
            Journal("Picture: no memory for %dx%d", RoomW, RoomH);
            PictureRelease();
            return false;
        }
        vita2d_texture_set_filters(Slots[i], SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    }
    memset(&Numbers, 0, sizeof(Numbers));
    LastPicture = SecondStart = OsMillis();
    SecondCount = SecondDecodeMs = 0;
    return true;
}

void PictureRelease(void) {
    vita2d_wait_rendering_done();
    for (int i = 0; i < SLOTS; i++) {
        if (Slots[i] != NULL) vita2d_free_texture(Slots[i]);
        Slots[i] = NULL;
    }
    Newest = Shown = ShownBefore = -1;
}

static void CloseDecoder(void) {
    if (DecoderReady) sceAvcdecDeleteDecoder(&Decoder);
    if (DecoderBlock >= 0) sceKernelFreeMemBlock(DecoderBlock);
    if (LibraryReady) sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC);
    DecoderReady = LibraryReady = false;
    DecoderBlock = -1;
}

static int TryDecoder(int references) {
    SceVideodecQueryInitInfoHwAvcdec init = {
            .size = sizeof(init),
            .horizontal = ALIGN(StreamW, 16),
            .vertical = ALIGN(StreamH, 16),
            .numOfRefFrames = references,
            .numOfStreams = 1,
    };
    int result = sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC, &init);
    if (result < 0) return result;
    LibraryReady = true;

    SceAvcdecQueryDecoderInfo query = {init.horizontal, init.vertical, init.numOfRefFrames};
    SceAvcdecDecoderInfo need = {0};
    result = sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC, &query, &need);
    if (result < 0) return result;

    memset(&Decoder, 0, sizeof(Decoder));
    Decoder.frameBuf.size = need.frameMemSize;
    /* The decoder is a separate chip and needs memory in one physical piece */
    DecoderBlock = sceKernelAllocMemBlock("vsl-decoder", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW,
                                          ALIGN(need.frameMemSize, 1024 * 1024), NULL);
    if (DecoderBlock < 0) return DecoderBlock;
    result = sceKernelGetMemBlockBase(DecoderBlock, &Decoder.frameBuf.pBuf);
    if (result < 0) return result;
    result = sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC, &Decoder, &query);
    if (result < 0) return result;
    DecoderReady = true;
    return 0;
}

static bool SetSize(int width, int height) {
    if (width <= 0 || height <= 0 || ALIGN(width, 16) > RoomW || ALIGN(height, 16) > RoomH) {
        Journal("Picture: %dx%d can't be shown, there is room for %dx%d", width, height, RoomW, RoomH);
        return false;
    }
    StreamW = width;
    StreamH = height;
    return true;
}

static bool OpenDecoder(void) {
    /* More reference frames suit more encoders, but there may not be memory for them */
    for (int references = 5; references >= 1; references--) {
        const int result = TryDecoder(references);
        if (result >= 0) {
            Journal("Picture: decoder ready for %dx%d, %d reference frames", StreamW, StreamH, references);
            return true;
        }
        Journal("Picture: %d reference frames failed (0x%08x)", references, (unsigned) result);
        CloseDecoder();
    }
    return false;
}

static int Start(IHS_Session *session, const IHS_StreamVideoConfig *config, void *context) {
    (void) session;
    (void) context;
    Journal("Picture: codec %d, %ux%u", (int) config->codec, (unsigned) config->width, (unsigned) config->height);
    FailuresInRow = 0;
    if (config->codec != IHS_StreamVideoCodecH264 || !SetSize((int) config->width, (int) config->height)) return -1;
    if (!OpenDecoder()) return -1;
    pthread_mutex_lock(&Guard);
    Newest = -1;
    Numbers.width = StreamW;
    Numbers.height = StreamH;
    pthread_mutex_unlock(&Guard);
    return 0;
}

static int FreeSlot(void) {
    pthread_mutex_lock(&Guard);
    int slot = 0;
    while (slot == Newest || slot == Shown || slot == ShownBefore) slot++;
    pthread_mutex_unlock(&Guard);
    return slot;
}

static void Publish(int slot, uint64_t startedAt) {
    const uint64_t now = OsMillis();
    pthread_mutex_lock(&Guard);
    Newest = slot;
    SlotW[slot] = StreamW;
    SlotH[slot] = StreamH;
    LastPicture = now;
    SecondCount++;
    SecondDecodeMs += (int) (now - startedAt);
    pthread_mutex_unlock(&Guard);
}

/* Steam streams only the window in front, and doesn't announce it when another one has a different size. A game's
 * small message box turns the picture into one of 222x120, and closing it back into 960x540. */
static void FollowSize(const uint8_t *data, size_t size) {
    int width, height;
    if (!H264PictureSize(data, size, &width, &height) || (width == StreamW && height == StreamH)) return;
    if (!SetSize(width, height)) return;
    Journal("Picture: the size changes to %dx%d", width, height);
    CloseDecoder();
    FailuresInRow = 0;
}

static bool RoomForPacket(size_t size) {
    if (size <= PacketRoom) return true;
    free(Packet);
    PacketRoom = ALIGN(size, 256 * 1024);
    Packet = memalign(256, PacketRoom);
    if (Packet == NULL) PacketRoom = 0;
    return Packet != NULL;
}

static IHS_StreamVideoSubmitResult Submit(IHS_Session *session, IHS_Buffer *data, IHS_StreamVideoFrameFlag flags,
                                          void *context) {
    (void) session;
    (void) flags;
    (void) context;
    if (data->size == 0) return IHS_StreamVideoSubmitOK;
    FollowSize(IHS_BufferPointer(data), data->size);
    if (!DecoderReady && !OpenDecoder()) return IHS_StreamVideoSubmitError;
    if (!RoomForPacket(data->size)) return IHS_StreamVideoSubmitReportLost;
    memcpy(Packet, IHS_BufferPointer(data), data->size);

    const uint64_t startedAt = OsMillis();
    const int slot = FreeSlot();
    vita2d_texture *texture = Slots[slot];
    SceAvcdecAu input = {
            .pts = {0xffffffff, 0xffffffff},
            .dts = {0xffffffff, 0xffffffff},
            .es = {Packet, data->size},
    };
    SceAvcdecPicture picture = {.size = sizeof(picture)};
    picture.frame.pixelType = SCE_AVCDEC_PIXELFORMAT_RGBA8888;
    picture.frame.framePitch = vita2d_texture_get_stride(texture) / 4;
    picture.frame.frameWidth = ALIGN(StreamW, 16);
    picture.frame.frameHeight = ALIGN(StreamH, 16);
    picture.frame.opt.rgba.alpha = 0xff;
    picture.frame.pPicture[0] = vita2d_texture_get_datap(texture);
    SceAvcdecPicture *pictures[] = {&picture};
    SceAvcdecArrayPicture output = {.numOfElm = 1, .pPicture = pictures};

    const int result = sceAvcdecDecode(&Decoder, &input, &output);
    if (result < 0) {
        FailuresInRow++;
        pthread_mutex_lock(&Guard);
        const unsigned errors = ++Numbers.errors;
        pthread_mutex_unlock(&Guard);
        if (errors <= 10) {
            Journal("Picture: decoding %u bytes failed (0x%08x)", (unsigned) data->size, (unsigned) result);
        }
        if (FailuresInRow >= ERRORS_BEFORE_RESET) {
            CloseDecoder();
            FailuresInRow = 0;
        }
        return IHS_StreamVideoSubmitReportLost;
    }
    FailuresInRow = 0;
    /* None is normal too: the decoder may hold a picture back until the next one */
    if (output.numOfOutput > 0) Publish(slot, startedAt);
    return IHS_StreamVideoSubmitOK;
}

static void Stop(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    CloseDecoder();
    free(Packet);
    Packet = NULL;
    PacketRoom = 0;
    Journal("Picture: stopped, %u errors", Numbers.errors);
}

const IHS_StreamVideoCallbacks PictureCallbacks = {.start = Start, .submit = Submit, .stop = Stop};

void PictureArea(float *x, float *y, float *w, float *h) {
    pthread_mutex_lock(&Guard);
    const float width = Numbers.width > 0 ? (float) Numbers.width : SCREEN_W;
    const float height = Numbers.height > 0 ? (float) Numbers.height : SCREEN_H;
    pthread_mutex_unlock(&Guard);
    float scale = SCREEN_W / width;
    if (height * scale > SCREEN_H) scale = SCREEN_H / height;
    *w = width * scale;
    *h = height * scale;
    *x = (SCREEN_W - *w) / 2;
    *y = (SCREEN_H - *h) / 2;
}

bool PictureDraw(void) {
    float x, y, w, h;
    pthread_mutex_lock(&Guard);
    if (Newest >= 0 && Newest != Shown) {
        ShownBefore = Shown;
        Shown = Newest;
        Numbers.width = SlotW[Shown];
        Numbers.height = SlotH[Shown];
    }
    const int slot = Shown;
    const float width = (float) Numbers.width, height = (float) Numbers.height;
    pthread_mutex_unlock(&Guard);
    if (slot < 0 || width <= 0) return false;
    PictureArea(&x, &y, &w, &h);
    vita2d_draw_texture_part_scale(Slots[slot], x, y, 0, 0, width, height, w / width, h / height);
    return true;
}

void PictureGetNumbers(PictureNumbers *out) {
    const uint64_t now = OsMillis();
    pthread_mutex_lock(&Guard);
    if (now - SecondStart >= 1000) {
        Numbers.fps = (int) ((uint64_t) SecondCount * 1000 / (now - SecondStart));
        Numbers.decodeMs = SecondCount > 0 ? SecondDecodeMs / SecondCount : 0;
        SecondStart = now;
        SecondCount = SecondDecodeMs = 0;
    }
    Numbers.ageMs = (unsigned) (now - LastPicture);
    *out = Numbers;
    pthread_mutex_unlock(&Guard);
}

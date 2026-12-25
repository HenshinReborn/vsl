#include "sound.h"

#include <pthread.h>
#include <string.h>

#include <opus/opus.h>

#include "journal.h"
#include "os.h"
#include "store.h"

#define RATE 48000
/* Sample pairs per block handed to the speakers */
#define BLOCK 1024
/* One second. A power of two, so that positions can simply keep counting up. */
#define RING 65536
/* The longest packet Opus has: 120 ms */
#define PACKET_MAX 5760

static OpusDecoder *Decoder;
static pthread_t Player;
static pthread_mutex_t Guard = PTHREAD_MUTEX_INITIALIZER;
static bool Running;
static int16_t Ring[RING][2];
/* Total sample pairs written and read */
static uint32_t Head, Tail;
/* Collecting sound before playing it, at the start and after a gap */
static bool Filling;
static unsigned Gaps;

static void *Play(void *unused) {
    (void) unused;
    /* While one block is filled, the speakers are still playing the one before */
    static int16_t blocks[2][BLOCK][2] __attribute__((aligned(64)));
    int turn = 0;
    const int port = OsAudioOpen(BLOCK);
    if (port < 0) {
        Journal("Sound: can't open the output (0x%08x)", (unsigned) port);
        return NULL;
    }
    for (;;) {
        int16_t (*block)[2] = blocks[turn];
        turn = !turn;
        pthread_mutex_lock(&Guard);
        if (!Running) {
            pthread_mutex_unlock(&Guard);
            break;
        }
        const uint32_t ready = Head - Tail;
        const uint32_t wanted = (uint32_t) Settings.soundDelayMs * (RATE / 1000);
        if (Filling && ready >= wanted) Filling = false;
        if (!Filling && ready < BLOCK) {
            Filling = true;
            Gaps++;
        }
        if (Filling) {
            memset(block, 0, sizeof(blocks[0]));
        } else {
            /* After a burst there may be much more than needed, which would stay as a delay */
            if (ready > wanted * 2 + BLOCK * 4) Tail = Head - wanted;
            for (int i = 0; i < BLOCK; i++, Tail++) memcpy(block[i], Ring[Tail % RING], sizeof(block[i]));
        }
        pthread_mutex_unlock(&Guard);
        /* Blocks until there is room, which sets the pace of this loop */
        OsAudioWrite(port, &block[0][0]);
    }
    OsAudioClose(port);
    return NULL;
}

static int Start(IHS_Session *session, const IHS_StreamAudioConfig *config, void *context) {
    (void) session;
    (void) context;
    Journal("Sound: codec %d, %u Hz, %u channels", (int) config->codec, (unsigned) config->frequency,
            (unsigned) config->channels);
    /* Returning an error would end the whole stream. Playing on without sound is better. */
    if (config->codec != IHS_StreamAudioCodecOpus) return 0;
    int error = 0;
    /* Opus converts to the wanted rate and channels by itself */
    Decoder = opus_decoder_create(RATE, 2, &error);
    if (Decoder == NULL) {
        Journal("Sound: no decoder (%s)", opus_strerror(error));
        return 0;
    }
    Head = Tail = 0;
    Gaps = 0;
    Filling = Running = true;
    if (pthread_create(&Player, NULL, Play, NULL) != 0) {
        Running = false;
        opus_decoder_destroy(Decoder);
        Decoder = NULL;
    }
    return 0;
}

static int Submit(IHS_Session *session, IHS_Buffer *data, void *context) {
    (void) session;
    (void) context;
    /* Always called by the one sound thread of the session */
    static int16_t packet[PACKET_MAX][2];
    if (Decoder == NULL || data->size == 0) return 0;
    const int count = opus_decode(Decoder, IHS_BufferPointer(data), (opus_int32) data->size, &packet[0][0],
                                  PACKET_MAX, 0);
    if (count <= 0) return 0;
    pthread_mutex_lock(&Guard);
    if (Head - Tail + (uint32_t) count > RING) Tail = Head + (uint32_t) count - RING;
    for (int i = 0; i < count; i++, Head++) memcpy(Ring[Head % RING], packet[i], sizeof(packet[i]));
    pthread_mutex_unlock(&Guard);
    return 0;
}

static void Stop(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    if (Decoder == NULL) return;
    pthread_mutex_lock(&Guard);
    Running = false;
    pthread_mutex_unlock(&Guard);
    pthread_join(Player, NULL);
    opus_decoder_destroy(Decoder);
    Decoder = NULL;
    Journal("Sound: stopped, %u gaps", Gaps);
}

const IHS_StreamAudioCallbacks SoundCallbacks = {.start = Start, .submit = Submit, .stop = Stop};

void SoundGetNumbers(SoundNumbers *out) {
    pthread_mutex_lock(&Guard);
    out->bufferedMs = Running ? (int) ((Head - Tail) / (RATE / 1000)) : 0;
    out->gaps = Gaps;
    pthread_mutex_unlock(&Guard);
}

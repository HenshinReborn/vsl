/* Sound from the stream: Opus in, a buffer that rides out Wi-Fi hiccups, and the speakers. */
#pragma once

#include <stdbool.h>

#include <ihslib/audio.h>

extern const IHS_StreamAudioCallbacks SoundCallbacks;

typedef struct SoundNumbers {
    int bufferedMs;
    /* Times the buffer ran dry */
    unsigned gaps;
} SoundNumbers;

void SoundGetNumbers(SoundNumbers *out);

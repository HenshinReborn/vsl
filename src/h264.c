#include "h264.h"

/* The parameter sets come before the picture itself, so there is no need to look further */
#define LOOK_IN 512
#define MAX_SIDE 8192

typedef struct Bits {
    const uint8_t *data;
    size_t size, at;
    int zeros;
    unsigned current, left;
    bool ended;
} Bits;

static unsigned Bit(Bits *in) {
    if (in->left == 0) {
        /* After two zero bytes, a 3 is only there to keep start codes unique */
        if (in->zeros >= 2 && in->at < in->size && in->data[in->at] == 3) {
            in->at++;
            in->zeros = 0;
        }
        if (in->at >= in->size) {
            in->ended = true;
            return 0;
        }
        in->current = in->data[in->at++];
        in->zeros = in->current == 0 ? in->zeros + 1 : 0;
        in->left = 8;
    }
    return in->current >> --in->left & 1;
}

static uint32_t Fixed(Bits *in, int count) {
    uint32_t value = 0;
    while (count-- > 0) value = value << 1 | Bit(in);
    return value;
}

/* The standard calls it ue(v) */
static uint32_t Number(Bits *in) {
    int zeros = 0;
    while (Bit(in) == 0) {
        if (in->ended || ++zeros > 31) {
            in->ended = true;
            return 0;
        }
    }
    return (uint32_t) ((1u << zeros) - 1 + Fixed(in, zeros));
}

/* se(v) */
static int32_t SignedNumber(Bits *in) {
    const uint32_t value = Number(in);
    return value & 1 ? (int32_t) (value / 2 + 1) : -(int32_t) (value / 2);
}

static void SkipScalingList(Bits *in, int count) {
    int last = 8, next = 8;
    for (int i = 0; i < count && !in->ended; i++) {
        if (next != 0) next = (last + SignedNumber(in)) & 255;
        if (next != 0) last = next;
    }
}

static bool ReadSize(Bits *in, int *width, int *height) {
    const uint32_t profile = Fixed(in, 8);
    Fixed(in, 16);
    Number(in);
    uint32_t chroma = 1;
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 ||
        profile == 86 || profile == 118 || profile == 128) {
        chroma = Number(in);
        if (chroma > 3) return false;
        if (chroma == 3) Fixed(in, 1);
        Number(in);
        Number(in);
        Fixed(in, 1);
        if (Fixed(in, 1)) {
            for (int i = 0; i < (chroma == 3 ? 12 : 8); i++) {
                if (Fixed(in, 1)) SkipScalingList(in, i < 6 ? 16 : 64);
            }
        }
    }
    Number(in);
    const uint32_t order = Number(in);
    if (order == 0) {
        Number(in);
    } else if (order == 1) {
        Fixed(in, 1);
        SignedNumber(in);
        SignedNumber(in);
        const uint32_t cycle = Number(in);
        if (cycle > 255) return false;
        for (uint32_t i = 0; i < cycle; i++) SignedNumber(in);
    }
    Number(in);
    Fixed(in, 1);
    const uint32_t columns = Number(in), rows = Number(in);
    if (columns >= MAX_SIDE / 16 || rows >= MAX_SIDE / 16) return false;
    const uint32_t framesOnly = Fixed(in, 1);
    if (!framesOnly) Fixed(in, 1);
    Fixed(in, 1);
    uint32_t w = (columns + 1) * 16, h = (rows + 1) * 16 * (2 - framesOnly);
    if (Fixed(in, 1)) {
        const uint32_t left = Number(in), right = Number(in), top = Number(in), bottom = Number(in);
        const uint32_t unitX = chroma == 1 || chroma == 2 ? 2 : 1;
        const uint32_t unitY = (chroma == 1 ? 2 : 1) * (2 - framesOnly);
        if (left >= MAX_SIDE || right >= MAX_SIDE || top >= MAX_SIDE || bottom >= MAX_SIDE) return false;
        if ((left + right) * unitX >= w || (top + bottom) * unitY >= h) return false;
        w -= (left + right) * unitX;
        h -= (top + bottom) * unitY;
    }
    if (in->ended) return false;
    *width = (int) w;
    *height = (int) h;
    return true;
}

bool H264PictureSize(const uint8_t *data, size_t size, int *width, int *height) {
    const size_t end = size < LOOK_IN ? size : LOOK_IN;
    for (size_t i = 0; i + 4 < end; i++) {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
        const int kind = data[i + 3] & 31;
        if (kind == 7) {
            Bits in = {.data = data + i + 4, .size = size - i - 4};
            return ReadSize(&in, width, height);
        }
        /* From here on it is the picture */
        if (kind == 1 || kind == 5) return false;
    }
    return false;
}

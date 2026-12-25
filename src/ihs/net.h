#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Whether sockets may also use the Tailscale tunnel */
void NetUseTunnel(bool use);

typedef struct NetNumbers {
    /* Totals since the app started */
    uint32_t packets, bytes;
    /* When the last packet arrived, on the clock of OsMillis */
    uint64_t lastPacket;
} NetNumbers;

/** Only counts traffic of a stream, not the search for computers */
void NetGetNumbers(NetNumbers *out);

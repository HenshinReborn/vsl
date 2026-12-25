/* The connection to computers: finding them, pairing, and running a stream. Everything here is called
 * on the main thread; what ihslib reports from its own threads is picked up in LinkUpdate. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <ihslib.h>

#define MAX_HOSTS 8

typedef enum LinkState {
    LINK_IDLE,
    /* Waiting for the computer to agree to a stream */
    LINK_ASKING,
    /* Showing a PIN that has to be typed in on the computer */
    LINK_PAIRING,
    LINK_STARTING,
    LINK_STREAMING,
    LINK_ENDING,
    /* The connection was lost. Waiting for the computer to be found again, to go on by itself */
    LINK_RETURNING,
    /* Something went wrong: LinkProblem says what, LinkCancel goes back to idle */
    LINK_PROBLEM,
} LinkState;

typedef struct LinkNumbers {
    /* Over the last second */
    int kilobits, packets;
    /* Of those packets: control messages, how many of them were sent again, and confirmations */
    int messages, repeats, confirmations;
    /* Milliseconds to the computer and back */
    int roundTrip;
} LinkNumbers;

bool LinkOpen(void);
void LinkClose(void);
void LinkUpdate(void);

LinkState LinkGetState(void);
int LinkGetHosts(IHS_HostInfo *out, int max);
bool LinkIsRemote(const IHS_HostInfo *host);

void LinkConnect(const IHS_HostInfo *host);
/** Stops whatever is going on, or ends the stream */
void LinkCancel(void);

const char *LinkHostName(void);
const char *LinkPin(void);
const char *LinkProblem(void);
void LinkGetNumbers(LinkNumbers *out);

/** NULL unless streaming */
IHS_Session *LinkSession(void);

/** Where the computer's mouse pointer is, 0 to 1 across the picture. @return false while hidden */
bool LinkPointer(float *x, float *y);
void LinkMovePointer(float x, float y);

/*
 * Part of VSL. Fills in for a backend of ihslib (https://github.com/mariotaku/ihslib) and is
 * under the same licence: LGPL-3.0-or-later.
 *
 * UDP on the Vita's own network calls, with a second way out through the built-in Tailscale client:
 *  - the socket that searches for computers uses both ways, and asks every Tailscale device by name,
 *    since there is no broadcast there;
 *  - any other socket talks to one computer, and moves to the tunnel for good with the first packet
 *    it sends to a Tailscale address.
 */
#include "net.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>

#include "../journal.h"
#include "../os.h"
#include "ihs_buffer.h"
#include "ihs_udp.h"
#include "vsl_tunnel.h"

/* Larger than the 2 KB that ihslib reads into */
#define DATAGRAM 2048
/* A key frame arrives as one burst of well over a hundred packets */
#define RECEIVE_BUFFER (512 * 1024)
#define SEARCH_POLL_US 20000
#define DEFAULT_WAIT_US 100000
#define MOST_PEERS 32

struct IHS_UDPSocket {
    int local;
    bool searching;
    uint32_t waitUs;
    /* Held while sending, and while `tunnel` is opened or closed */
    pthread_mutex_t guard;
    TunnelSocket *tunnel;
    uint16_t tunnelPort;
    volatile bool onTunnel;
};

static volatile bool TunnelWanted;
static pthread_mutex_t NumbersGuard = PTHREAD_MUTEX_INITIALIZER;
static NetNumbers Numbers;

void NetUseTunnel(bool use) {
    TunnelWanted = use;
}

void NetGetNumbers(NetNumbers *out) {
    pthread_mutex_lock(&NumbersGuard);
    *out = Numbers;
    pthread_mutex_unlock(&NumbersGuard);
}

/* Tailscale hands out 100.64.0.0/10 */
static bool IsTunnelAddress(const uint8_t ip[4]) {
    return ip[0] == 100 && ip[1] >= 64 && ip[1] < 128;
}

/* Only the receiving thread calls this once the socket is in use */
static void KeepTunnel(IHS_UDPSocket *s) {
    const bool wanted = TunnelWanted;
    if (s->tunnel == NULL ? !wanted : wanted && TunnelSocketAlive(s->tunnel)) return;
    pthread_mutex_lock(&s->guard);
    if (s->tunnel != NULL) TunnelSocketClose(s->tunnel);
    /* The same port again after a reconnect: the computer answers to the one it knows */
    s->tunnel = wanted ? TunnelSocketOpen(s->tunnelPort) : NULL;
    pthread_mutex_unlock(&s->guard);
}

IHS_UDPSocket *IHS_UDPSocketOpen(bool broadcast) {
    static uint16_t portStep;
    IHS_UDPSocket *s = calloc(1, sizeof(IHS_UDPSocket));
    if (s == NULL) return NULL;
    pthread_mutex_init(&s->guard, NULL);
    s->searching = broadcast;
    s->local = sceNetSocket("vsl", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP);
    if (s->local < 0) Journal("Net: can't open a socket (0x%08x)", (unsigned) s->local);
    int size = RECEIVE_BUFFER;
    sceNetSetsockopt(s->local, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVBUF, &size, sizeof(size));
    if (broadcast) {
        int on = 1;
        sceNetSetsockopt(s->local, SCE_NET_SOL_SOCKET, SCE_NET_SO_BROADCAST, &on, sizeof(on));
    }
    /* Never without a limit, so that the thread notices when it should end */
    IHS_UDPSocketSetRecvTimeout(s, DEFAULT_WAIT_US);
    portStep = (uint16_t) ((portStep + 1) % 1000);
    s->tunnelPort = (uint16_t) (43000 + OsMillis() % 1000 * 10 + portStep % 10);
    KeepTunnel(s);
    return s;
}

void IHS_UDPSocketClose(IHS_UDPSocket *s) {
    if (s->tunnel != NULL) TunnelSocketClose(s->tunnel);
    if (s->local >= 0) sceNetSocketClose(s->local);
    pthread_mutex_destroy(&s->guard);
    free(s);
}

static void Arrived(IHS_UDPSocket *s, IHS_UDPPacket *packet, int length, const void *ip, uint16_t port) {
    packet->buffer.size = (size_t) length;
    packet->address.ip.family = IHS_IPAddressFamilyIPv4;
    memcpy(packet->address.ip.v4.data, ip, 4);
    packet->address.port = port;
    if (s->searching) return;
    pthread_mutex_lock(&NumbersGuard);
    Numbers.packets++;
    Numbers.bytes += (uint32_t) length;
    Numbers.lastPacket = OsMillis();
    pthread_mutex_unlock(&NumbersGuard);
}

/* Both return 1 for a packet and 0 for none. A Wi-Fi dropout must not end the thread, so there is no
 * failure: link.c notices when nothing arrives any more. */
static int FromLocal(IHS_UDPSocket *s, IHS_UDPPacket *packet, int flags) {
    SceNetSockaddrIn from = {0};
    unsigned int fromSize = sizeof(from);
    const int length = sceNetRecvfrom(s->local, IHS_BufferPointer(&packet->buffer), DATAGRAM, flags,
                                      (SceNetSockaddr *) &from, &fromSize);
    if (length > 0) {
        Arrived(s, packet, length, &from.sin_addr.s_addr, sceNetNtohs(from.sin_port));
        return 1;
    }
    if (length < 0 && flags == 0 && length != (int) SCE_NET_ERROR_EAGAIN) sceKernelDelayThread(10000);
    return 0;
}

static int FromTunnel(IHS_UDPSocket *s, IHS_UDPPacket *packet, uint32_t waitUs) {
    uint8_t ip[4];
    uint16_t port;
    if (s->tunnel == NULL) {
        sceKernelDelayThread(waitUs);
        return 0;
    }
    const int length = TunnelSocketReceive(s->tunnel, IHS_BufferPointer(&packet->buffer), DATAGRAM, waitUs, ip,
                                           &port);
    if (length <= 0) return 0;
    Arrived(s, packet, length, ip, port);
    return 1;
}

int IHS_UDPSocketReceive(IHS_UDPSocket *s, IHS_UDPPacket *packet) {
    IHS_BufferEnsureMaxSize(&packet->buffer, DATAGRAM);
    KeepTunnel(s);
    if (s->onTunnel) return FromTunnel(s, packet, s->waitUs);
    if (s->searching && s->tunnel != NULL) {
        return FromLocal(s, packet, SCE_NET_MSG_DONTWAIT) || FromTunnel(s, packet, SEARCH_POLL_US);
    }
    return FromLocal(s, packet, 0);
}

bool IHS_UDPSocketSend(IHS_UDPSocket *s, const IHS_UDPPacket *packet) {
    static const uint8_t everyone[4] = {255, 255, 255, 255};
    const uint8_t *ip = packet->address.ip.v4.data;
    const void *data = IHS_BufferPointer(&packet->buffer);
    const size_t size = packet->buffer.size;
    const uint16_t port = packet->address.port;
    if (packet->address.ip.family != IHS_IPAddressFamilyIPv4) return false;

    bool sent;
    pthread_mutex_lock(&s->guard);
    if (TunnelWanted && IsTunnelAddress(ip)) {
        if (!s->searching) s->onTunnel = true;
        sent = s->tunnel != NULL && TunnelSocketSend(s->tunnel, ip, port, data, size);
    } else {
        SceNetSockaddrIn to = {0};
        to.sin_len = sizeof(to);
        to.sin_family = SCE_NET_AF_INET;
        to.sin_port = sceNetHtons(port);
        memcpy(&to.sin_addr.s_addr, ip, 4);
        sent = sceNetSendto(s->local, data, size, 0, (SceNetSockaddr *) &to, sizeof(to)) >= 0;
        if (s->searching && s->tunnel != NULL && memcmp(ip, everyone, 4) == 0) {
            TunnelPeer peers[MOST_PEERS];
            const size_t count = TunnelGetPeers(peers, MOST_PEERS);
            for (size_t i = 0; i < count; i++) {
                if (peers[i].online) sent |= TunnelSocketSend(s->tunnel, peers[i].ip, port, data, size);
            }
        }
    }
    pthread_mutex_unlock(&s->guard);
    return sent;
}

bool IHS_UDPSocketSetBlocking(IHS_UDPSocket *s, bool blocking) {
    int instant = !blocking;
    return sceNetSetsockopt(s->local, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &instant, sizeof(instant)) >= 0;
}

bool IHS_UDPSocketSetRecvTimeout(IHS_UDPSocket *s, uint32_t timeoutUs) {
    int limit = (int) timeoutUs;
    s->waitUs = timeoutUs;
    return sceNetSetsockopt(s->local, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &limit, sizeof(limit)) >= 0;
}

char *IHS_IPAddressToString(const IHS_IPAddress *address) {
    char text[16] = "?";
    const uint8_t *ip = address->v4.data;
    if (address->family == IHS_IPAddressFamilyIPv4) {
        snprintf(text, sizeof(text), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    }
    return strdup(text);
}

bool IHS_IPAddressFromString(IHS_IPAddress *address, const char *text) {
    unsigned part[4];
    char end;
    if (sscanf(text, "%3u.%3u.%3u.%3u%c", &part[0], &part[1], &part[2], &part[3], &end) != 4) return false;
    address->family = IHS_IPAddressFamilyIPv4;
    for (int i = 0; i < 4; i++) {
        if (part[i] > 255) return false;
        address->v4.data[i] = (uint8_t) part[i];
    }
    return true;
}

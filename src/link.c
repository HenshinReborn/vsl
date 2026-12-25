#include "link.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ihs/net.h"
#include "ihs/pad.h"
#include "journal.h"
#include "os.h"
#include "picture.h"
#include "remote.h"
#include "sound.h"
#include "store.h"
#include "wifi.h"

#define DEVICE_NAME "PS Vita"
#define SEARCH_EVERY_MS 2000
/* A computer that stays silent this long is taken off the list */
#define HOST_GONE_MS 10000
/* Prefer the home network as long as the computer still answers there */
#define HOME_ANSWER_MS 5000
#define START_LIMIT_MS 20000
/* Steam itself waits for about 15 seconds */
#define SILENCE_LIMIT_MS 14000
/* The tunnel may have lost its way before that, so it is renewed in time to save the stream */
#define SILENCE_TUNNEL_MS 4500
/* But not again before the last renewal can have worked. That takes about 7 s on a real Vita. */
#define TUNNEL_WAIT_MS 15000
/* After a lost connection, how long to try to get back, and how long to wait between two attempts */
#define RETURN_LIMIT_MS 90000
#define RETURN_PAUSE_MS 2000
/* If the computer isn't found on the way back, the tunnel may be stuck */
#define RETURN_TUNNEL_MS 15000
/* Ending politely, then less politely */
#define END_LIMIT_MS 3000
#define PAD_ANNOUNCE_MS 2000
/* Steam asks a dozen questions after opening the pad, one after the other. Don't get in between. */
#define PAD_SETUP_MS 20000

/* In ihslib, but not in its public headers: ends a session without waiting for the computer */
void IHS_SessionInterrupt(IHS_Session *session);

typedef struct SeenHost {
    IHS_HostInfo info;
    uint64_t at;
} SeenHost;

/* What ihslib's threads have reported and the main thread hasn't looked at yet */
typedef struct Mail {
    bool granted, refused, paired, pairingFailed, connected, finished;
    IHS_StreamingResult refusal;
    IHS_AuthorizationResult pairingResult;
    IHS_SessionInfo session;
    uint64_t steamId;
} Mail;

static pthread_mutex_t Guard = PTHREAD_MUTEX_INITIALIZER;
static Mail Inbox;
static SeenHost Hosts[MAX_HOSTS];
static int HostCount;
static bool PointerVisible;
static float PointerX, PointerY;

/* Main thread only */
static IHS_Client *Client;
static IHS_Session *Session;
static IHS_HIDProvider *Pad;
static LinkState State;
static uint64_t StateSince;
static IHS_HostInfo Target;
static char Pin[5];
static char Problem[160];
/* Pairing is tried once per connection, or a computer that keeps refusing would loop */
static bool HasPaired;
/* Set when a stream is ended because of a problem, which is shown afterwards */
static bool ProblemAfterEnd;
/* Getting back into a stream that was lost, until then. 0 if not. */
static uint64_t ReturnUntil;
static uint64_t TunnelSince;
static unsigned WifiSeen;
static uint64_t LastAnnounce, LastNumbers;
static bool Interrupted;
static NetNumbers NumbersBefore;
static IHS_SessionPacketCounts CountsBefore;
static LinkNumbers Numbers;

static void SetState(LinkState state) {
    State = state;
    StateSince = OsMillis();
}

static void Fail(const char *text) {
    Journal("Link: %s", text);
    if (ReturnUntil != 0 && OsMillis() < ReturnUntil) {
        /* Steam may still be busy with the old stream */
        SetState(LINK_RETURNING);
        return;
    }
    ReturnUntil = 0;
    snprintf(Problem, sizeof(Problem), "%s", text);
    SetState(LINK_PROBLEM);
}

bool LinkIsRemote(const IHS_HostInfo *host) {
    /* The range Tailscale gives out */
    const uint8_t *ip = host->address.ip.v4.data;
    return ip[0] == 100 && ip[1] >= 64 && ip[1] < 128;
}

/* ---- Called by ihslib on its own threads ---- */

static void FromIhslib(IHS_LogLevel level, const char *tag, const char *message) {
    /* While the computer sets up the pad, every step is of interest */
    const bool pad = strcmp(tag, "HID") == 0 && (level <= IHS_LogLevelDebug || !PadInUse());
    /* Comes every second until the PIN is typed in */
    const bool waiting = strcmp(tag, "Authorization") == 0 && strstr(message, "result=5 ") != NULL;
    const bool useful = pad || (level <= IHS_LogLevelInfo && !waiting);
    if (useful) Journal("ihslib %s: %s", tag, message);
}

static void OnFound(IHS_Client *client, const IHS_HostInfo *host, void *context) {
    (void) client;
    (void) context;
    const uint64_t now = OsMillis();
    pthread_mutex_lock(&Guard);
    int i = 0;
    while (i < HostCount && Hosts[i].info.clientId != host->clientId) i++;
    const bool known = i < HostCount;
    const bool detour = known && LinkIsRemote(host) && !LinkIsRemote(&Hosts[i].info) &&
                        now - Hosts[i].at < HOME_ANSWER_MS;
    if (!detour && i < MAX_HOSTS) {
        Hosts[i].info = *host;
        Hosts[i].at = now;
        if (!known) HostCount++;
    }
    pthread_mutex_unlock(&Guard);
    if (!known) {
        const uint8_t *ip = host->address.ip.v4.data;
        Journal("Link: found %s at %u.%u.%u.%u", host->hostname, ip[0], ip[1], ip[2], ip[3]);
    }
}

static void OnPaired(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId, void *context) {
    (void) client;
    (void) host;
    (void) context;
    pthread_mutex_lock(&Guard);
    Inbox.paired = true;
    Inbox.steamId = steamId;
    pthread_mutex_unlock(&Guard);
}

static void OnPairingFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_AuthorizationResult result,
                            void *context) {
    (void) client;
    (void) host;
    (void) context;
    pthread_mutex_lock(&Guard);
    Inbox.pairingFailed = true;
    Inbox.pairingResult = result;
    pthread_mutex_unlock(&Guard);
}

static void OnGranted(IHS_Client *client, const IHS_HostInfo *host, const IHS_SocketAddress *address,
                      const uint8_t *key, size_t keySize, void *context) {
    (void) client;
    (void) host;
    (void) context;
    pthread_mutex_lock(&Guard);
    memset(&Inbox.session, 0, sizeof(Inbox.session));
    Inbox.session.address = *address;
    Inbox.session.sessionKeyLen = keySize < sizeof(Inbox.session.sessionKey) ? keySize
                                                                             : sizeof(Inbox.session.sessionKey);
    memcpy(Inbox.session.sessionKey, key, Inbox.session.sessionKeyLen);
    Inbox.granted = true;
    pthread_mutex_unlock(&Guard);
}

static void OnRefused(IHS_Client *client, const IHS_HostInfo *host, IHS_StreamingResult result, void *context) {
    (void) client;
    (void) host;
    (void) context;
    pthread_mutex_lock(&Guard);
    Inbox.refused = true;
    Inbox.refusal = result;
    pthread_mutex_unlock(&Guard);
}

static void OnConfiguring(IHS_Session *session, IHS_SessionConfig *config, void *context) {
    (void) session;
    (void) context;
    config->enableAudio = Settings.sound;
    config->enableHevc = false;
    config->maxWidth = Settings.width;
    config->maxHeight = Settings.height;
    config->maxFramerate = (uint32_t) Settings.fps;
    config->maxBitrateKbps = Settings.megabits * 1000;
}

static void OnConnected(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Guard);
    Inbox.connected = true;
    pthread_mutex_unlock(&Guard);
}

static void OnFinished(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Guard);
    Inbox.finished = true;
    pthread_mutex_unlock(&Guard);
}

static bool OnSetCursor(IHS_Session *session, uint64_t id, void *context) {
    (void) session;
    (void) id;
    (void) context;
    /* The picture of the pointer isn't used, so there is no need to ask for it */
    return true;
}

static void OnShowCursor(IHS_Session *session, float x, float y, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Guard);
    PointerVisible = true;
    PointerX = x;
    PointerY = y;
    pthread_mutex_unlock(&Guard);
}

static void OnHideCursor(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Guard);
    PointerVisible = false;
    pthread_mutex_unlock(&Guard);
}

static const IHS_ClientDiscoveryCallbacks SearchCallbacks = {.discovered = OnFound};
static const IHS_ClientAuthorizationCallbacks PairingCallbacks = {.success = OnPaired, .failed = OnPairingFailed};
static const IHS_ClientStreamingCallbacks RequestCallbacks = {.success = OnGranted, .failed = OnRefused};
static const IHS_StreamSessionCallbacks SessionCallbacks = {
        .configuring = OnConfiguring,
        .connected = OnConnected,
        .finalized = OnFinished,
};
static const IHS_StreamInputCallbacks InputCallbacks = {
        .setCursor = OnSetCursor,
        .showCursor = OnShowCursor,
        .hideCursor = OnHideCursor,
};

/* ---- Main thread ---- */

bool LinkOpen(void) {
    const IHS_ClientConfig config = {Settings.deviceId, Settings.deviceKey, DEVICE_NAME};
    IHS_Init();
    Client = IHS_ClientCreate(&config);
    if (Client == NULL) return false;
    IHS_ClientSetLogFunction(Client, FromIhslib);
    IHS_ClientSetDiscoveryCallbacks(Client, &SearchCallbacks, NULL);
    IHS_ClientSetAuthorizationCallbacks(Client, &PairingCallbacks, NULL);
    IHS_ClientSetStreamingCallbacks(Client, &RequestCallbacks, NULL);
    IHS_ClientStartDiscovery(Client, SEARCH_EVERY_MS);
    SetState(LINK_IDLE);
    return true;
}

static void UseKeyOf(const IHS_HostInfo *host) {
    const PairedHost *paired = StoreFindPaired(host->clientId);
    IHS_ClientSetSecretKey(Client, paired != NULL ? paired->key : Settings.deviceKey);
}

static void Ask(void) {
    IHS_StreamingRequest request;
    memset(&request, 0, sizeof(request));
    request.streamingEnable.video = true;
    request.streamingEnable.audio = Settings.sound;
    request.streamingEnable.input = true;
    request.maxResolution.x = Settings.width;
    request.maxResolution.y = Settings.height;
    request.audioChannelCount = 2;
    /* So that Big Picture is there again when a game ends */
    request.streamingInterface = IHS_StreamInterfaceBigPicture;

    pthread_mutex_lock(&Guard);
    memset(&Inbox, 0, sizeof(Inbox));
    pthread_mutex_unlock(&Guard);
    UseKeyOf(&Target);
    if (!IHS_ClientStreamingRequest(Client, &Target, &request)) {
        Fail("The last request is still running. Please try again in a moment.");
        return;
    }
    SetState(LINK_ASKING);
}

void LinkConnect(const IHS_HostInfo *host) {
    if (State != LINK_IDLE) return;
    Target = *host;
    HasPaired = false;
    ReturnUntil = 0;
    Journal("Link: connecting to %s", Target.hostname);
    Ask();
}

static void Pair(void) {
    uint32_t number;
    OsRandom(&number, sizeof(number));
    snprintf(Pin, sizeof(Pin), "%04u", (unsigned) (number % 10000));
    HasPaired = true;
    /* A fresh start: the computer may have forgotten the key of an earlier pairing */
    IHS_ClientSetSecretKey(Client, Settings.deviceKey);
    if (!IHS_ClientAuthorizationRequest(Client, &Target, Pin)) {
        Fail("Pairing could not start. Please try again in a moment.");
        return;
    }
    SetState(LINK_PAIRING);
}

static const char *RefusalText(IHS_StreamingResult result) {
    switch (result) {
        case IHS_StreamingUnauthorized:
            return "The computer still doesn't accept this Vita after pairing.";
        case IHS_StreamingScreenLocked:
            return "The computer is locked. Sign in to Windows first.";
        case IHS_StreamingBusy:
            return "The computer is busy with another stream.";
        case IHS_StreamingDriversNotInstalled:
            return "Steam's streaming drivers are missing on the computer.";
        case IHS_StreamingDisabled:
            return "Remote Play is switched off in Steam's settings on the computer.";
        case IHS_StreamingBroadcastingActive:
            return "The computer is broadcasting, so it can't stream.";
        case IHS_StreamingVRActive:
            return "VR is active on the computer, so it can't stream.";
        case IHS_StreamingPINRequired:
            return "Steam asks for a security code. Remove it in Steam's Remote Play settings.";
        case IHS_StreamingGameLaunchFailed:
            return "The game could not be started.";
        case IHS_StreamingTimeout:
            return "The computer did not answer.";
        default:
            return NULL;
    }
}

static const char *PairingText(IHS_AuthorizationResult result) {
    switch (result) {
        case IHS_AuthorizationDenied:
            return "Pairing was refused, or the PIN was wrong. Connect again for a new PIN.";
        case IHS_AuthorizationNotLoggedIn:
            return "Nobody is signed in to Steam on the computer.";
        case IHS_AuthorizationOffline:
            return "Steam is offline on the computer.";
        case IHS_AuthorizationBusy:
            return "The computer is busy. Try again in a moment.";
        case IHS_AuthorizationTimedOut:
            return "Nobody typed in the PIN in time.";
        case IHS_AuthorizationCanceled:
            return "Pairing was cancelled on the computer.";
        default:
            return NULL;
    }
}

static void FailWith(const char *text, const char *what, int code) {
    char buffer[96];
    if (text == NULL) {
        snprintf(buffer, sizeof(buffer), "%s (Steam's code %d).", what, code);
        text = buffer;
    }
    Fail(text);
}

/* Everything but the thread that finished is still there and has to be taken down */
static void DropSession(void) {
    if (Session == NULL) return;
    IHS_SessionThreadedJoin(Session);
    IHS_SessionDestroy(Session);
    Session = NULL;
    PadProviderDestroy(Pad);
    Pad = NULL;
    PictureRelease();
    IHS_ClientStartDiscovery(Client, SEARCH_EVERY_MS);
    JournalFlush();
}

static void StartSession(const IHS_SessionInfo *granted) {
    const PairedHost *paired = StoreFindPaired(Target.clientId);
    const IHS_ClientConfig config = {Settings.deviceId, paired != NULL ? paired->key : Settings.deviceKey,
                                     DEVICE_NAME};
    IHS_SessionInfo info = *granted;
    info.steamId = paired != NULL ? paired->steamId : 0;

    if (!PictureReserve(PICTURE_MAX_W, PICTURE_MAX_H)) {
        Fail("There is not enough memory for the picture.");
        return;
    }
    IHS_ClientStopDiscovery(Client);
    pthread_mutex_lock(&Guard);
    PointerVisible = false;
    pthread_mutex_unlock(&Guard);
    ProblemAfterEnd = Interrupted = false;
    LastAnnounce = 0;
    LastNumbers = OsMillis();
    NetGetNumbers(&NumbersBefore);
    memset(&Numbers, 0, sizeof(Numbers));
    memset(&CountsBefore, 0, sizeof(CountsBefore));

    Session = IHS_SessionCreate(&config, &info);
    Pad = PadProviderCreate();
    IHS_SessionSetLogFunction(Session, FromIhslib);
    IHS_SessionSetSessionCallbacks(Session, &SessionCallbacks, NULL);
    IHS_SessionSetVideoCallbacks(Session, &PictureCallbacks, NULL);
    IHS_SessionSetAudioCallbacks(Session, &SoundCallbacks, NULL);
    IHS_SessionSetInputCallbacks(Session, &InputCallbacks, NULL);
    IHS_SessionHIDAddProvider(Session, Pad);
    SetState(LINK_STARTING);
    IHS_SessionConnect(Session);
}

static void EndSession(const char *problem) {
    if (State != LINK_STARTING && State != LINK_STREAMING) return;
    if (problem != NULL) {
        Journal("Link: %s", problem);
        snprintf(Problem, sizeof(Problem), "%s", problem);
        ProblemAfterEnd = true;
    }
    SetState(LINK_ENDING);
    IHS_SessionDisconnect(Session);
}

void LinkCancel(void) {
    ReturnUntil = 0;
    switch (State) {
        case LINK_PAIRING:
            IHS_ClientAuthorizationCancel(Client);
            SetState(LINK_IDLE);
            break;
        case LINK_ASKING:
            /* ihslib can't take a request back. If it is granted after all, the answer is ignored. */
        case LINK_PROBLEM:
        case LINK_RETURNING:
            SetState(LINK_IDLE);
            break;
        case LINK_ENDING:
            ProblemAfterEnd = false;
            break;
        case LINK_STARTING:
        case LINK_STREAMING:
            EndSession(NULL);
            break;
        default:
            break;
    }
}

static void ForgetSilentHosts(uint64_t now) {
    pthread_mutex_lock(&Guard);
    for (int i = 0; i < HostCount;) {
        if (now > Hosts[i].at + HOST_GONE_MS) {
            memmove(&Hosts[i], &Hosts[i + 1], sizeof(SeenHost) * (size_t) (HostCount - i - 1));
            HostCount--;
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&Guard);
}

static void WatchStream(uint64_t now) {
    NetNumbers net;
    NetGetNumbers(&net);
    if (now - LastNumbers >= 1000) {
        const uint32_t elapsed = (uint32_t) (now - LastNumbers);
        Numbers.kilobits = (int) ((uint64_t) (net.bytes - NumbersBefore.bytes) * 8 / elapsed);
        Numbers.packets = (int) ((uint64_t) (net.packets - NumbersBefore.packets) * 1000 / elapsed);
        IHS_SessionPacketCounts counts;
        IHS_SessionGetPacketCounts(Session, &counts);
        Numbers.messages = (int) ((uint64_t) (counts.messages - CountsBefore.messages) * 1000 / elapsed);
        Numbers.repeats = (int) ((uint64_t) (counts.repeats - CountsBefore.repeats) * 1000 / elapsed);
        Numbers.confirmations = (int) ((uint64_t) (counts.confirmations - CountsBefore.confirmations) * 1000 / elapsed);
        Numbers.roundTrip = (int) counts.roundTrip;
        CountsBefore = counts;
        NumbersBefore = net;
        LastNumbers = now;
    }
    const uint64_t heard = net.lastPacket > StateSince ? net.lastPacket : StateSince;
    if (now > heard + SILENCE_LIMIT_MS) {
        ReturnUntil = now + RETURN_LIMIT_MS;
        EndSession("The connection was lost.");
        return;
    }
    if (WifiSeen != WifiReturns()) {
        /* Then remote.c renews it */
        WifiSeen = WifiReturns();
        TunnelSince = now;
    }
    if (now > heard + SILENCE_TUNNEL_MS && WifiIsUp() && now - TunnelSince > TUNNEL_WAIT_MS) {
        TunnelSince = now;
        RemoteRestart();
    }
    /* This message or the answer to it can get lost for good, so it is repeated until it worked */
    const uint64_t every = PadIsOpen() ? PAD_SETUP_MS : PAD_ANNOUNCE_MS;
    if (!PadInUse() && (LastAnnounce == 0 || now - LastAnnounce >= every)) {
        IHS_SessionHIDNotifyDeviceChange(Session);
        LastAnnounce = now;
    }
}

/* Waits for the computer to answer again, and asks for a new stream then */
static void TryToReturn(uint64_t now) {
    if (now >= ReturnUntil) {
        Fail("The connection was lost, and the computer can't be found any more.");
        return;
    }
    if (!WifiIsUp()) TunnelSince = now;
    if (now - StateSince < RETURN_PAUSE_MS) return;
    bool found = false;
    pthread_mutex_lock(&Guard);
    for (int i = 0; i < HostCount; i++) {
        if (Hosts[i].info.clientId != Target.clientId || Hosts[i].at < StateSince) continue;
        Target = Hosts[i].info;
        found = true;
    }
    pthread_mutex_unlock(&Guard);
    if (found) {
        Journal("Link: going back to %s", Target.hostname);
        Ask();
    } else if (now - TunnelSince > RETURN_TUNNEL_MS) {
        TunnelSince = now;
        RemoteRestart();
    }
}

void LinkUpdate(void) {
    const uint64_t now = OsMillis();
    pthread_mutex_lock(&Guard);
    const Mail mail = Inbox;
    memset(&Inbox, 0, sizeof(Inbox));
    pthread_mutex_unlock(&Guard);

    switch (State) {
        case LINK_IDLE:
        case LINK_PROBLEM:
            ForgetSilentHosts(now);
            break;
        case LINK_RETURNING:
            ForgetSilentHosts(now);
            TryToReturn(now);
            break;
        case LINK_ASKING:
            if (mail.granted) {
                StartSession(&mail.session);
            } else if (mail.refused && mail.refusal == IHS_StreamingUnauthorized && !HasPaired) {
                Pair();
            } else if (mail.refused) {
                FailWith(RefusalText(mail.refusal), "The computer refused to stream", (int) mail.refusal);
            }
            break;
        case LINK_PAIRING:
            if (mail.paired) {
                uint8_t key[32];
                IHS_ClientGetSecretKey(Client, key);
                StoreRemember(Target.clientId, mail.steamId, key);
                Journal("Link: paired with %s", Target.hostname);
                Ask();
            } else if (mail.pairingFailed) {
                FailWith(PairingText(mail.pairingResult), "Pairing failed", (int) mail.pairingResult);
            }
            break;
        case LINK_STARTING:
        case LINK_STREAMING:
            if (mail.finished) {
                const bool started = State == LINK_STREAMING;
                DropSession();
                if (started) {
                    Journal("Link: the computer ended the stream");
                    SetState(LINK_IDLE);
                } else {
                    Fail("The computer closed the connection before the stream began.");
                }
            } else if (mail.connected && State == LINK_STARTING) {
                ReturnUntil = 0;
                SetState(LINK_STREAMING);
            } else if (State == LINK_STARTING && now - StateSince > START_LIMIT_MS) {
                EndSession("The stream did not start in time.");
            } else if (State == LINK_STREAMING) {
                WatchStream(now);
            }
            break;
        case LINK_ENDING:
            if (mail.finished) {
                DropSession();
                SetState(ReturnUntil != 0 ? LINK_RETURNING : ProblemAfterEnd ? LINK_PROBLEM : LINK_IDLE);
            } else if (now - StateSince > END_LIMIT_MS * 2) {
                Journal("Link: the session can't be ended, closing the app");
                JournalFlush();
                OsAbandon();
            } else if (now - StateSince > END_LIMIT_MS && !Interrupted) {
                Journal("Link: no goodbye from the computer, stopping anyway");
                Interrupted = true;
                IHS_SessionInterrupt(Session);
            }
            break;
    }
}

void LinkClose(void) {
    if (Client == NULL) return;
    if (State == LINK_PAIRING) IHS_ClientAuthorizationCancel(Client);
    IHS_ClientStopDiscovery(Client);
    IHS_ClientStop(Client);
    IHS_ClientThreadedJoin(Client);
    IHS_ClientDestroy(Client);
    Client = NULL;
    IHS_Quit();
}

LinkState LinkGetState(void) {
    return State;
}

int LinkGetHosts(IHS_HostInfo *out, int max) {
    pthread_mutex_lock(&Guard);
    const int count = HostCount < max ? HostCount : max;
    for (int i = 0; i < count; i++) out[i] = Hosts[i].info;
    pthread_mutex_unlock(&Guard);
    return count;
}

const char *LinkHostName(void) {
    return Target.hostname;
}

const char *LinkPin(void) {
    return Pin;
}

const char *LinkProblem(void) {
    return Problem;
}

void LinkGetNumbers(LinkNumbers *out) {
    *out = Numbers;
}

IHS_Session *LinkSession(void) {
    return State == LINK_STREAMING ? Session : NULL;
}

bool LinkPointer(float *x, float *y) {
    pthread_mutex_lock(&Guard);
    const bool visible = PointerVisible;
    *x = PointerX;
    *y = PointerY;
    pthread_mutex_unlock(&Guard);
    return visible;
}

void LinkMovePointer(float x, float y) {
    pthread_mutex_lock(&Guard);
    PointerX = x;
    PointerY = y;
    pthread_mutex_unlock(&Guard);
}

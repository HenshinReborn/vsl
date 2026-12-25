/* A computer with Steam, as far as the app can tell. Follows the messages that ihslib expects. */
#include "fake.h"

#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <opus/opus.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "client/authorization_kx.h"
#include "crypto.h"
#include "ihs_buffer.h"
#include "ihs_buffer_ext.h"
#include "link.h"
#include "protobuf/discovery.pb-c.h"
#include "protobuf/hiddevices.pb-c.h"
#include "protobuf/pb_utils.h"
#include "protobuf/remoteplay.pb-c.h"
#include "session/frame.h"
#include "session/packet.h"
#include "session/session_pri.h"

#define STEAM_ID 76561190000000001ull
#define SESSION_PORT 27031
/* The clocks of two machines never agree */
#define CLOCK_OFF 123456789u

HostSeen Seen;
volatile bool HostForgetsPairing, HostDeniesPin, HostSilent, HostNeverAnswersSession, HostLosesFirstPadList,
        HostStreams, HostHasTyped;
volatile int HostRefusal;
volatile unsigned HostLossPercent, HostUploadLossPercent, HostUploadDelayMs;
volatile bool HostUploadBlocked, HostClosesPad, HostMissesReports;
volatile unsigned HostSilentPercent, HostControlLossPercent;

static volatile bool Running, EndStream;
static volatile int PointerWish;
static pthread_t Thread;
static int Front, Back;
static bool Paired;
static uint8_t Secret[32];
static struct sockaddr_in Peer;
static IHS_Session Keys;
static bool Connected, Playing;
static uint8_t PeerConnection;
static uint16_t NextControl, NextVideo, NextAudio, VideoSequence, FrameId, AudioId, ExpectedControl;
static uint64_t SendSequence, ReceiveSequence, NextFrameAt, NextSoundAt;
static uint32_t Device;
static bool KeyFrame;
static OpusEncoder *Encoder;
/* What was sent to the Vita and isn't confirmed. Like Steam, it is sent again after a time that follows from the
 * timestamps in the confirmations, and a confirmation stands for all earlier packets too. */
static struct {
    size_t size;
    uint64_t at;
    uint8_t data[1200];
} Unconfirmed[256];
static uint16_t FirstUnconfirmed;
static unsigned ResendAfter;
/* Control packets that came too early, until the gap is filled */
static IHS_Buffer Waiting[256];
static bool IsWaiting[256];

static void SendFront(ERemoteClientBroadcastMsg type, const ProtobufCMessage *message) {
    static const uint8_t magic[8] = {0xff, 0xff, 0xff, 0xff, 0x21, 0x4c, 0x5f, 0xa0};
    IHS_Buffer out;
    IHS_BufferInit(&out, 2048, 4096);
    CMsgRemoteClientBroadcastHeader header = CMSG_REMOTE_CLIENT_BROADCAST_HEADER__INIT;
    PROTOBUF_C_SET_VALUE(header, client_id, 4242);
    PROTOBUF_C_SET_VALUE(header, msg_type, type);
    PROTOBUF_C_SET_VALUE(header, instance_id, 1);
    IHS_BufferAppendMem(&out, magic, 8);
    IHS_BufferAppendUInt32LE(&out, (uint32_t) protobuf_c_message_get_packed_size(&header.base));
    IHS_BufferAppendMessage(&out, &header.base);
    IHS_BufferAppendUInt32LE(&out, (uint32_t) protobuf_c_message_get_packed_size(message));
    IHS_BufferAppendMessage(&out, message);
    sendto(Front, IHS_BufferPointer(&out), out.size, 0, (struct sockaddr *) &Peer, sizeof(Peer));
    IHS_BufferClear(&out, true);
}

static void OnAuthorization(const CMsgRemoteDeviceAuthorizationRequest *request, uint64_t deviceId) {
    CMsgRemoteDeviceAuthorizationResponse response = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
    if (!HostHasTyped) {
        response.result = k_ERemoteDeviceAuthorizationInProgress;
        SendFront(k_ERemoteDeviceAuthorizationResponse, &response.base);
        return;
    }
    Seen.pairings++;
    if (HostDeniesPin) {
        response.result = k_ERemoteDeviceAuthorizationDenied;
        SendFront(k_ERemoteDeviceAuthorizationResponse, &response.base);
        return;
    }
    IHS_AuthorizationKeyExchange mine;
    IHS_AuthorizationKeyExchangeInit(&mine, LinkPin());
    uint8_t theirs[32], masked[32], id[8], token[128];
    for (int i = 0; i < 32; i++) theirs[i] = request->auth_key.data[i] ^ mine.pinHash[i];
    assert(IHS_CryptoKeyExchange(mine.privateKey, theirs, Secret) == 0);
    IHS_AuthorizationKeyExchangeMaskedKey(&mine, masked);
    IHS_WriteUInt64LE(id, deviceId);
    size_t tokenSize = sizeof(token);
    IHS_CryptoSymmetricEncrypt(id, 8, Secret, 32, token, &tokenSize);
    PROTOBUF_C_SET_VALUE(response, steamid, STEAM_ID);
    response.has_auth_key = response.has_device_token = true;
    response.auth_key = (ProtobufCBinaryData) {32, masked};
    response.device_token = (ProtobufCBinaryData) {tokenSize, token};
    SendFront(k_ERemoteDeviceAuthorizationResponse, &response.base);
    Paired = true;
    HostForgetsPairing = false;
}

static void ResetSession(void) {
    Connected = Playing = EndStream = false;
    FirstUnconfirmed = 0;
    ResendAfter = 100;
    NextControl = NextVideo = NextAudio = VideoSequence = FrameId = AudioId = 0;
    ExpectedControl = 0;
    SendSequence = ReceiveSequence = 0;
    Device = 0;
    KeyFrame = true;
    for (int i = 0; i < 256; i++) if (IsWaiting[i]) { IHS_BufferClear(&Waiting[i], true); IsWaiting[i] = false; }
}

static void OnFront(const uint8_t *data, size_t size) {
    static uint8_t challenge[16];
    uint32_t headerSize, bodySize;
    if (size < 16 || HostSilent) return;
    IHS_ReadUInt32LE(data + 8, &headerSize);
    CMsgRemoteClientBroadcastHeader *header = cmsg_remote_client_broadcast_header__unpack(NULL, headerSize, data + 12);
    IHS_ReadUInt32LE(data + 12 + headerSize, &bodySize);
    const uint8_t *body = data + 16 + headerSize;
    if (header->msg_type == k_ERemoteClientBroadcastMsgDiscovery) {
        CMsgRemoteClientBroadcastStatus status = CMSG_REMOTE_CLIENT_BROADCAST_STATUS__INIT;
        status.hostname = "LIVING-ROOM-PC";
        PROTOBUF_C_SET_VALUE(status, euniverse, 1);
        SendFront(k_ERemoteClientBroadcastMsgStatus, &status.base);
    } else if (header->msg_type == k_ERemoteDeviceAuthorizationRequest) {
        CMsgRemoteDeviceAuthorizationRequest *r = cmsg_remote_device_authorization_request__unpack(NULL, bodySize, body);
        OnAuthorization(r, header->client_id);
        cmsg_remote_device_authorization_request__free_unpacked(r, NULL);
    } else if (header->msg_type == k_ERemoteDeviceStreamingRequest) {
        CMsgRemoteDeviceStreamingRequest *r = cmsg_remote_device_streaming_request__unpack(NULL, bodySize, body);
        Seen.requests++;
        assert(r->stream_interface == k_EStreamInterfaceBigPicture);
        if (!Paired || HostForgetsPairing || HostRefusal != 0) {
            CMsgRemoteDeviceStreamingResponse no = CMSG_REMOTE_DEVICE_STREAMING_RESPONSE__INIT;
            no.request_id = r->request_id;
            no.result = HostRefusal != 0 ? HostRefusal : k_ERemoteDeviceStreamingUnauthorized;
            SendFront(k_ERemoteDeviceStreamingResponse, &no.base);
        } else {
            CMsgRemoteDeviceProofRequest proof = CMSG_REMOTE_DEVICE_PROOF_REQUEST__INIT;
            IHS_CryptoRandomBytes(challenge, 16);
            proof.challenge = (ProtobufCBinaryData) {16, challenge};
            PROTOBUF_C_SET_VALUE(proof, request_id, r->request_id);
            SendFront(k_ERemoteDeviceProofRequest, &proof.base);
        }
        cmsg_remote_device_streaming_request__free_unpacked(r, NULL);
    } else if (header->msg_type == k_ERemoteDeviceProofResponse) {
        CMsgRemoteDeviceProofResponse *r = cmsg_remote_device_proof_response__unpack(NULL, bodySize, body);
        uint8_t plain[64], sealed[128];
        size_t plainSize = sizeof(plain), sealedSize = sizeof(sealed);
        const bool right = IHS_CryptoSymmetricDecrypt(r->response.data, r->response.len, Secret, 32, plain, &plainSize) == 0 &&
                           plainSize == 16 && memcmp(plain, challenge, 16) == 0;
        CMsgRemoteDeviceStreamingResponse yes = CMSG_REMOTE_DEVICE_STREAMING_RESPONSE__INIT;
        yes.request_id = r->request_id;
        yes.result = right ? k_ERemoteDeviceStreamingSuccess : k_ERemoteDeviceStreamingFailed;
        ResetSession();
        memset(&Keys, 0, sizeof(Keys));
        Keys.info.sessionKeyLen = 32;
        IHS_CryptoRandomBytes(Keys.info.sessionKey, 32);
        IHS_CryptoSymmetricEncrypt(Keys.info.sessionKey, 32, Secret, 32, sealed, &sealedSize);
        yes.has_encrypted_session_key = true;
        yes.encrypted_session_key = (ProtobufCBinaryData) {sealedSize, sealed};
        PROTOBUF_C_SET_VALUE(yes, port, SESSION_PORT);
        SendFront(k_ERemoteDeviceStreamingResponse, &yes.base);
        cmsg_remote_device_proof_response__free_unpacked(r, NULL);
    }
    cmsg_remote_client_broadcast_header__free_unpacked(header, NULL);
}

static void SendBack(IHS_SessionPacketType type, int channel, uint16_t id, int16_t fragment, const void *data, size_t size) {
    IHS_SessionPacket packet;
    memset(&packet, 0, sizeof(packet));
    IHS_SessionPacketBodyInitialize(&packet.body, true);
    packet.header = (IHS_SessionPacketHeader) {.hasCrc = true, .type = type, .srcConnectionId = 77,
            .dstConnectionId = PeerConnection, .channelId = (IHS_SessionChannelId) channel, .fragmentId = fragment,
            .packetId = id, .sendTimestamp = IHS_SessionPacketTimestamp() + CLOCK_OFF};
    if (size > 0) IHS_BufferAppendMem(&packet.body, data, size);
    IHS_SessionPacketPopulateBuffer(&packet);
    IHS_Buffer whole = packet.body;
    IHS_BufferExtendSize(&whole);
    const bool lost = (unsigned) rand() % 100 < (channel >= 3 ? HostLossPercent :
                                                type == IHS_SessionPacketTypeReliable ? HostControlLossPercent : 0);
    if (!lost) sendto(Back, IHS_BufferPointer(&whole), whole.size, 0, (struct sockaddr *) &Peer, sizeof(Peer));
    IHS_BufferClear(&packet.body, true);
}

static void SendControl(EStreamControlMessage type, const ProtobufCMessage *message, bool sealed) {
    uint8_t plain[1024], out[1200];
    const size_t size = protobuf_c_message_pack(message, plain);
    size_t outSize = sizeof(out) - 1;
    out[0] = (uint8_t) type;
    if (sealed) {
        assert(IHS_SessionFrameEncrypt(&Keys, plain, size, out + 1, &outSize, SendSequence++) == 0);
    } else {
        memcpy(out + 1, plain, size);
        outSize = size;
    }
    const unsigned slot = NextControl % 256;
    assert((uint16_t) (NextControl - FirstUnconfirmed) < 256);
    Unconfirmed[slot].size = outSize + 1;
    Unconfirmed[slot].at = OsMillis();
    memcpy(Unconfirmed[slot].data, out, outSize + 1);
    Seen.messages++;
    SendBack(IHS_SessionPacketTypeReliable, 1, NextControl++, 0, out, outSize + 1);
}

static void SendAgain(void) {
    const uint64_t now = OsMillis();
    for (uint16_t id = FirstUnconfirmed; Connected && !HostSilent && id != NextControl; id++) {
        if (now - Unconfirmed[id % 256].at < ResendAfter) continue;
        Unconfirmed[id % 256].at = now;
        Seen.messageRepeats++;
        SendBack(IHS_SessionPacketTypeReliable, 1, id, 0, Unconfirmed[id % 256].data, Unconfirmed[id % 256].size);
    }
}

static void OnConfirmation(uint16_t id, const uint8_t *stamp) {
    uint32_t sent;
    IHS_ReadUInt32LE(stamp, &sent);
    /* A Vita that answers with its own clock instead makes this a random number */
    const uint32_t trip = (uint32_t) (((uint64_t) (IHS_SessionPacketTimestamp() + CLOCK_OFF - sent) * 1000) >> 16);
    ResendAfter = trip < 10000 ? trip + 50 : 2;
    if ((int16_t) (id - FirstUnconfirmed) >= 0 && (int16_t) (id - NextControl) < 0) FirstUnconfirmed = id + 1;
}

/* Data that is larger than a packet goes out in pieces; the first says how many follow */
static void SendData(int channel, uint16_t *next, const uint8_t *data, size_t size) {
    const size_t piece = 1200;
    const int more = (int) ((size - 1) / piece);
    for (int i = 0; i <= more; i++) {
        const size_t at = (size_t) i * piece;
        SendBack(i == 0 ? IHS_SessionPacketTypeUnreliable : IHS_SessionPacketTypeUnreliableFrag, channel, (*next)++,
                 (int16_t) (i == 0 ? more : i), data + at, size - at < piece ? size - at : piece);
    }
}

static size_t DataHeader(uint8_t *out, uint16_t id) {
    out[0] = k_EStreamDataPacket;
    IHS_WriteUInt16LE(out + 1, id);
    IHS_WriteUInt32LE(out + 3, IHS_SessionPacketTimestamp());
    IHS_WriteUInt16LE(out + 7, 0);
    IHS_WriteUInt32LE(out + 9, 0);
    return 13;
}

static void SendPicture(void) {
    static uint8_t out[65536], plain[65536];
    const uint32_t size = KeyFrame ? 40000 : 9 + (uint32_t) (rand() % 12000);
    memcpy(plain, "\0\0\0\1\x65", 5);
    memcpy(plain + 5, &size, 4);
    for (uint32_t i = 9; i < size; i++) plain[i] = (uint8_t) (i % 251);
    size_t at = DataHeader(out, FrameId++);
    IHS_WriteUInt16LE(out + at, VideoSequence++);
    /* Whole picture in one piece, encrypted */
    out[at + 2] = 0x08 | 0x20 | (KeyFrame ? 0x10 : 0);
    memset(out + at + 3, 0, 4);
    at += 7;
    static const uint8_t none[16];
    size_t sealed = sizeof(out) - at;
    assert(IHS_CryptoSymmetricEncryptWithIV(plain, size, none, 16, Keys.info.sessionKey, 32, false, out + at, &sealed) == 0);
    SendData(3, &NextVideo, out, at + sealed);
    KeyFrame = false;
    Seen.frames++;
}

static void SendSound(void) {
    static double phase;
    int16_t samples[960][2];
    uint8_t out[1500];
    for (int i = 0; i < 960; i++, phase += 440 * 2 * M_PI / 48000) samples[i][0] = samples[i][1] = (int16_t) (12000 * sin(phase));
    const size_t at = DataHeader(out, AudioId++);
    const int size = opus_encode(Encoder, &samples[0][0], 960, out + at, (opus_int32) (sizeof(out) - at));
    SendData(4, &NextAudio, out, at + (size_t) size);
}

static void ToPad(CHIDMessageToRemote *hid) {
    uint8_t packed[256];
    CRemoteHIDMsg message = CREMOTE_HIDMSG__INIT;
    message.has_data = true;
    message.data = (ProtobufCBinaryData) {chidmessage_to_remote__pack(hid, packed), packed};
    SendControl(k_EStreamControlRemoteHID, &message.base, true);
}

static void OnPad(const CRemoteHIDMsg *wrapped) {
    CHIDMessageFromRemote *m = chidmessage_from_remote__unpack(NULL, wrapped->data.len, wrapped->data.data);
    assert(m != NULL);
    if (m->command_case == CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST) {
        Seen.padLists++;
        assert(m->update_device_list->n_devices == 1);
        if (!(HostLosesFirstPadList && Seen.padLists == 1) && Device == 0) {
            CHIDMessageToRemote hid = CHIDMESSAGE_TO_REMOTE__INIT;
            CHIDMessageToRemote__DeviceOpen open = CHIDMESSAGE_TO_REMOTE__DEVICE_OPEN__INIT;
            PROTOBUF_C_SET_VALUE(hid, request_id, 1);
            open.info = m->update_device_list->devices[0];
            hid.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_OPEN;
            hid.device_open = &open;
            ToPad(&hid);
        }
    } else if (m->command_case == CHIDMESSAGE_FROM_REMOTE__COMMAND_RESPONSE && m->response->request_id == 1) {
        assert(m->response->result >= 0);
        Device = (uint32_t) m->response->result;
        CHIDMessageToRemote hid = CHIDMESSAGE_TO_REMOTE__INIT;
        CHIDMessageToRemote__DeviceGetFeatureReport feature = CHIDMESSAGE_TO_REMOTE__DEVICE_GET_FEATURE_REPORT__INIT;
        uint8_t number = 4;
        PROTOBUF_C_SET_VALUE(hid, request_id, 2);
        PROTOBUF_C_SET_VALUE(feature, device, Device);
        PROTOBUF_C_SET_VALUE(feature, length, 64);
        feature.has_report_number = true;
        feature.report_number = (ProtobufCBinaryData) {1, &number};
        hid.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_GET_FEATURE_REPORT;
        hid.device_get_feature_report = &feature;
        ToPad(&hid);
        CHIDMessageToRemote__DeviceStartInputReports start = CHIDMESSAGE_TO_REMOTE__DEVICE_START_INPUT_REPORTS__INIT;
        PROTOBUF_C_SET_VALUE(hid, request_id, 3);
        PROTOBUF_C_SET_VALUE(start, device, Device);
        PROTOBUF_C_SET_VALUE(start, length, 48);
        hid.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_START_INPUT_REPORTS;
        hid.device_start_input_reports = &start;
        ToPad(&hid);
    } else if (m->command_case == CHIDMESSAGE_FROM_REMOTE__COMMAND_RESPONSE && m->response->request_id == 2) {
        assert(m->response->data.len == 21 && m->response->data.data[0] == 4 && m->response->data.data[3] == 31);
    } else if (m->command_case == CHIDMESSAGE_FROM_REMOTE__COMMAND_REPORTS) {
        for (size_t d = 0; d < m->reports->n_device_reports; d++) {
            for (size_t i = 0; i < m->reports->device_reports[d]->n_reports; i++) {
                const CHIDDeviceInputReport *report = m->reports->device_reports[d]->reports[i];
                Seen.reports++;
                if (HostMissesReports) continue;
                if (report->has_full_report) {
                    assert(report->full_report.len == 48);
                    memcpy(Seen.pad, report->full_report.data, 48);
                } else {
                    /* A bit for each byte that changed, then those bytes */
                    size_t next = (report->delta_report_size + 7) / 8;
                    for (size_t b = 0; b < report->delta_report_size; b++) {
                        if (report->delta_report.data[b / 8] >> (b % 8) & 1) Seen.pad[b] = report->delta_report.data[next++];
                    }
                    assert(report->has_delta_report_crc && next == report->delta_report.len);
                }
            }
        }
    }
    chidmessage_from_remote__free_unpacked(m, NULL);
}

static void OnControl(EStreamControlMessage type, const uint8_t *data, size_t size) {
    switch ((int) type) {
        case k_EStreamControlClientHandshake: {
            CServerHandshakeMsg m = CSERVER_HANDSHAKE_MSG__INIT;
            CStreamingServerHandshakeInfo info = CSTREAMING_SERVER_HANDSHAKE_INFO__INIT;
            PROTOBUF_C_SET_VALUE(info, mtu, 1500);
            m.info = &info;
            SendControl(k_EStreamControlServerHandshake, &m.base, false);
            break;
        }
        case k_EStreamControlAuthenticationRequest: {
            CAuthenticationRequestMsg *r = cauthentication_request_msg__unpack(NULL, size, data);
            Seen.steamIdRight = r->steamid == STEAM_ID;
            cauthentication_request_msg__free_unpacked(r, NULL);
            CAuthenticationResponseMsg yes = CAUTHENTICATION_RESPONSE_MSG__INIT;
            PROTOBUF_C_SET_VALUE(yes, result, CAUTHENTICATION_RESPONSE_MSG__AUTHENTICATION_RESULT__SUCCEEDED);
            SendControl(k_EStreamControlAuthenticationResponse, &yes.base, false);
            CNegotiationInitMsg m = CNEGOTIATION_INIT_MSG__INIT;
            EStreamAudioCodec sound[] = {k_EStreamAudioCodecOpus};
            EStreamVideoCodec picture[] = {k_EStreamVideoCodecH264, k_EStreamVideoCodecHEVC};
            m.n_supported_audio_codecs = 1;
            m.supported_audio_codecs = sound;
            m.n_supported_video_codecs = 2;
            m.supported_video_codecs = picture;
            PROTOBUF_C_SET_VALUE(m, supports_remote_hid, true);
            SendControl(k_EStreamControlNegotiationInit, &m.base, true);
            break;
        }
        case k_EStreamControlNegotiationSetConfig: {
            CNegotiationSetConfigMsg *m = cnegotiation_set_config_msg__unpack(NULL, size, data);
            assert(m->config->selected_video_codec == k_EStreamVideoCodecH264 && m->config->enable_remote_hid);
            Seen.width = m->streaming_client_config->maximum_resolution_x;
            Seen.height = m->streaming_client_config->maximum_resolution_y;
            Seen.kbps = m->streaming_client_config->maximum_bitrate_kbps;
            cnegotiation_set_config_msg__free_unpacked(m, NULL);
            CNegotiationSetConfigMsg back = CNEGOTIATION_SET_CONFIG_MSG__INIT;
            CNegotiatedConfig config = CNEGOTIATED_CONFIG__INIT;
            back.config = &config;
            SendControl(k_EStreamControlNegotiationSetConfig, &back.base, true);
            break;
        }
        case k_EStreamControlNegotiationComplete: {
            CStartAudioDataMsg sound = CSTART_AUDIO_DATA_MSG__INIT;
            sound.channel = 4;
            PROTOBUF_C_SET_VALUE(sound, codec, k_EStreamAudioCodecOpus);
            PROTOBUF_C_SET_VALUE(sound, frequency, 48000);
            PROTOBUF_C_SET_VALUE(sound, channels, 2);
            SendControl(k_EStreamControlStartAudioData, &sound.base, true);
            CStartVideoDataMsg picture = CSTART_VIDEO_DATA_MSG__INIT;
            picture.channel = 3;
            PROTOBUF_C_SET_VALUE(picture, codec, k_EStreamVideoCodecH264);
            PROTOBUF_C_SET_VALUE(picture, width, 960);
            PROTOBUF_C_SET_VALUE(picture, height, 544);
            SendControl(k_EStreamControlStartVideoData, &picture.base, true);
            CShowCursorMsg cursor = CSHOW_CURSOR_MSG__INIT;
            PROTOBUF_C_SET_VALUE(cursor, x_normalized, 0.25f);
            PROTOBUF_C_SET_VALUE(cursor, y_normalized, 0.5f);
            SendControl(k_EStreamControlShowCursor, &cursor.base, true);
            Playing = true;
            NextFrameAt = NextSoundAt = OsMillis() + 100;
            break;
        }
        case k_EStreamControlRemoteHID: {
            CRemoteHIDMsg *m = cremote_hidmsg__unpack(NULL, size, data);
            OnPad(m);
            cremote_hidmsg__free_unpacked(m, NULL);
            break;
        }
        case k_EStreamControlInputKeyDown: {
            CInputKeyDownMsg *m = cinput_key_down_msg__unpack(NULL, size, data);
            Seen.keysDown[Seen.down++ % 16] = m->scancode;
            cinput_key_down_msg__free_unpacked(m, NULL);
            break;
        }
        case k_EStreamControlInputKeyUp: {
            CInputKeyUpMsg *m = cinput_key_up_msg__unpack(NULL, size, data);
            Seen.keysUp[Seen.up++ % 16] = m->scancode;
            cinput_key_up_msg__free_unpacked(m, NULL);
            break;
        }
        case k_EStreamControlInputMouseMotion: {
            CInputMouseMotionMsg *m = cinput_mouse_motion_msg__unpack(NULL, size, data);
            if (m->has_dx) {
                Seen.mouseMovedX += m->dx;
            } else {
                Seen.mouseX = m->x_normalized;
                Seen.mouseY = m->y_normalized;
            }
            cinput_mouse_motion_msg__free_unpacked(m, NULL);
            break;
        }
        case k_EStreamControlInputMouseDown: Seen.mouseDown++; break;
        case k_EStreamControlInputMouseUp: Seen.mouseUp++; break;
        default: break;
    }
}

static void OnControlPacket(IHS_Buffer *body) {
    const EStreamControlMessage type = *IHS_BufferPointer(body);
    IHS_BufferOffsetBy(body, 1);
    if (type == k_EStreamControlClientHandshake || type == k_EStreamControlAuthenticationRequest) {
        OnControl(type, IHS_BufferPointer(body), body->size);
        return;
    }
    IHS_Buffer plain;
    IHS_BufferInit(&plain, 1024, 1024 * 1024);
    uint64_t actual;
    assert(IHS_SessionFrameDecrypt(&Keys, body, &plain, ReceiveSequence++, &actual) == IHS_SessionFrameDecryptOK);
    OnControl(type, IHS_BufferPointer(&plain), plain.size);
    IHS_BufferClear(&plain, true);
}

static void OnBack(const uint8_t *data, size_t size) {
    if (HostNeverAnswersSession || HostSilent) return;
    IHS_Buffer buffer;
    IHS_BufferInit(&buffer, 2048, 4096);
    IHS_BufferAppendMem(&buffer, data, size);
    IHS_SessionPacket packet;
    assert(IHS_SessionPacketParse(&packet, &buffer) == IHS_SessionPacketResultOK);
    const uint16_t id = packet.header.packetId;
    if (packet.header.type == IHS_SessionPacketTypeConnect) {
        PeerConnection = packet.header.srcConnectionId;
        if (!Connected) Seen.sessions++;
        Connected = true;
        SendBack(IHS_SessionPacketTypeConnectACK, 0, 0, 0, NULL, 0);
    } else if (packet.header.type == IHS_SessionPacketTypeDisconnect) {
        if (Connected) Seen.disconnects++;
        Connected = Playing = false;
    } else if (packet.header.type == IHS_SessionPacketTypeReliable && packet.header.channelId == 1 && Connected) {
        uint8_t stamp[4];
        IHS_WriteUInt32LE(stamp, packet.header.sendTimestamp);
        if ((uint16_t) (id - ExpectedControl) < 128 && !IsWaiting[id % 256]) {
            IHS_BufferTransferOwnership(&packet.body, &Waiting[id % 256]);
            IsWaiting[id % 256] = true;
        }
        while (IsWaiting[ExpectedControl % 256]) {
            IHS_Buffer *body = &Waiting[ExpectedControl % 256];
            OnControlPacket(body);
            IHS_BufferClear(body, true);
            IsWaiting[ExpectedControl++ % 256] = false;
        }
        if (id * 7919u % 100 >= HostSilentPercent && ExpectedControl > 0) {
            SendBack(IHS_SessionPacketTypeACK, 1, (uint16_t) (ExpectedControl - 1), 0, stamp, 4);
        }
    } else if (packet.header.type == IHS_SessionPacketTypeACK && packet.header.channelId == 1) {
        OnConfirmation(id, IHS_BufferPointer(&packet.body));
    } else if (packet.header.type == IHS_SessionPacketTypeUnreliable && packet.header.channelId == 3) {
        Seen.keyRequests++;
        KeyFrame = true;
    }
    IHS_SessionPacketClear(&packet, true);
}

/* Packets on their way here */
static struct {
    uint64_t due;
    size_t size;
    uint8_t data[1600];
} Travelling[2048];
static unsigned TravelHead, TravelTail;

static void Depart(const uint8_t *data, size_t size) {
    Seen.uploads++;
    Seen.uploadBytes += (unsigned) size;
    if (data[1] > 0) Seen.repeats++;
    if (HostUploadBlocked || (unsigned) rand() % 100 < HostUploadLossPercent || size > 1600) return;
    if (TravelHead - TravelTail == 2048) return;
    const unsigned i = TravelHead++ % 2048;
    Travelling[i].due = OsMillis() + HostUploadDelayMs;
    Travelling[i].size = size;
    memcpy(Travelling[i].data, data, size);
}

static void Arrive(void) {
    while (TravelTail != TravelHead && Travelling[TravelTail % 2048].due <= OsMillis()) {
        OnBack(Travelling[TravelTail % 2048].data, Travelling[TravelTail % 2048].size);
        TravelTail++;
    }
}

static void *Run(void *unused) {
    uint8_t data[4096];
    while (Running) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(Front, &set);
        FD_SET(Back, &set);
        struct timeval wait = {0, 4000};
        if (select((Front > Back ? Front : Back) + 1, &set, NULL, NULL, &wait) > 0) {
            socklen_t length = sizeof(Peer);
            if (FD_ISSET(Front, &set)) {
                const ssize_t got = recvfrom(Front, data, sizeof(data), 0, (struct sockaddr *) &Peer, &length);
                if (got > 0) OnFront(data, (size_t) got);
            }
            if (FD_ISSET(Back, &set)) {
                length = sizeof(Peer);
                const ssize_t got = recvfrom(Back, data, sizeof(data), 0, (struct sockaddr *) &Peer, &length);
                if (got > 0) Depart(data, (size_t) got);
            }
        }
        Arrive();
        SendAgain();
        if (HostClosesPad && Playing) {
            CHIDMessageToRemote hid = CHIDMESSAGE_TO_REMOTE__INIT;
            CHIDMessageToRemote__DeviceClose shut = CHIDMESSAGE_TO_REMOTE__DEVICE_CLOSE__INIT;
            PROTOBUF_C_SET_VALUE(shut, device, Device);
            hid.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_CLOSE;
            hid.device_close = &shut;
            ToPad(&hid);
            Device = 0;
            memset(Seen.pad, 0, sizeof(Seen.pad));
            HostClosesPad = false;
        }
        if (PointerWish != 0) {
            CShowCursorMsg show = CSHOW_CURSOR_MSG__INIT;
            PROTOBUF_C_SET_VALUE(show, x_normalized, 0.5f);
            PROTOBUF_C_SET_VALUE(show, y_normalized, 0.5f);
            CHideCursorMsg hide = CHIDE_CURSOR_MSG__INIT;
            if (PointerWish > 0) SendControl(k_EStreamControlShowCursor, &show.base, true);
            else SendControl(k_EStreamControlHideCursor, &hide.base, true);
            PointerWish = 0;
        }
        if (EndStream && Connected) {
            SendBack(IHS_SessionPacketTypeDisconnect, 0, 0, 0, NULL, 0);
            Connected = Playing = false;
        }
        if (!Playing || !HostStreams || HostSilent) continue;
        const uint64_t now = OsMillis();
        if (now >= NextFrameAt) { SendPicture(); NextFrameAt += 33; }
        while (now >= NextSoundAt) { SendSound(); NextSoundAt += 20; }
    }
    return unused;
}

static int Listen(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_DGRAM, 0), on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    const struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(fd, (const struct sockaddr *) &address, sizeof(address)) != 0) { perror("bind"); exit(1); }
    return fd;
}

void HostStart(void) {
    int error;
    Encoder = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &error);
    Front = Listen(27036);
    Back = Listen(SESSION_PORT);
    HostStreams = true;
    Running = true;
    pthread_create(&Thread, NULL, Run, NULL);
}
void HostStop(void) {
    Running = false;
    pthread_join(Thread, NULL);
    ResetSession();
    close(Front);
    close(Back);
    opus_encoder_destroy(Encoder);
}
void HostShowPointer(bool visible) { PointerWish = visible ? 1 : -1; }
void HostEndStream(void) { EndStream = true; }

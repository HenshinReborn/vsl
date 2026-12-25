/*
 * Every controller is player 1.
 *
 * Goes next to a game's .exe as xinput1_3.dll. Single player games mostly listen to the first
 * controller slot only, which other pads that are plugged in may have taken already. This merges
 * all four slots into the first one, so whichever pad is used controls the game.
 *
 * Steam delivers its own controllers (a streamed one, for example) by rewriting the start of the
 * XInput functions in the DLLs it finds. That may hit this DLL, the real one, or both. So:
 *  - the exported functions only pass on to the real DLL, and are free for Steam to rewrite;
 *  - the game is pointed at the Merged* functions, which are not exported and which Steam doesn't
 *    know. They read each slot both ways and combine the results.
 *
 * Pads can also show up in DirectInput, the older interface, and a game that uses both may settle
 * on one there. So game controllers are left out of what DirectInput lists. Keyboards and mice stay.
 *
 * It also keeps the game on the real graphics card: see gfx.h.
 *
 * To remove it, delete the file. It only ever writes anypad.log, in the same folder.
 */
#define CINTERFACE
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <stdarg.h>
#include <stdio.h>

typedef struct { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; } GAMEPAD;
typedef struct { DWORD dwPacketNumber; GAMEPAD Gamepad; } STATE;
typedef struct { WORD wLeftMotorSpeed, wRightMotorSpeed; } VIBRATION;
typedef struct { BYTE Type, SubType; WORD Flags; GAMEPAD Gamepad; VIBRATION Vibration; } CAPABILITIES;

#define SLOTS 4
#define RETRY_MS 2000
#define NOT_CONNECTED ERROR_DEVICE_NOT_CONNECTED

enum { GET_STATE, SET_STATE, GET_CAPS, ENABLE, GET_AUDIO, GET_BATTERY, GET_KEY, GET_STATE_EX, WAIT_GUIDE, CANCEL_GUIDE, POWER_OFF, FN_COUNT };
static const struct { const char *name; WORD ordinal; } Names[FN_COUNT] = {
    {"XInputGetState", 2}, {"XInputSetState", 3}, {"XInputGetCapabilities", 4}, {"XInputEnable", 5},
    {"XInputGetDSoundAudioDeviceGuids", 6}, {"XInputGetBatteryInformation", 7}, {"XInputGetKeystroke", 8},
    {NULL, 100}, {NULL, 101}, {NULL, 102}, {NULL, 103}};
static FARPROC Real[FN_COUNT];
static HMODULE Self;
static volatile LONG Loaded;
static CRITICAL_SECTION Lock;
static char LogPath[MAX_PATH];

static void Log(const char *fmt, ...) {
    char line[256];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = wsprintfA(line, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list args;
    va_start(args, fmt);
    n += wvsprintfA(line + n, fmt, args);
    va_end(args);
    lstrcpyA(line + n, "\r\n");
    HANDLE f = CreateFileA(LogPath, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(f, line, n + 2, &written, NULL);
    CloseHandle(f);
}

/* Not done in DllMain, where loading a DLL isn't allowed */
static void LoadReal(void) {
    if (Loaded) return;
    EnterCriticalSection(&Lock);
    if (!Loaded) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH - 20);
        lstrcatA(path, "\\xinput1_3.dll");
        HMODULE real = LoadLibraryA(path);
        for (int i = 0; i < FN_COUNT && real != NULL; i++) {
            Real[i] = GetProcAddress(real, Names[i].name != NULL ? Names[i].name : (LPCSTR) (ULONG_PTR) Names[i].ordinal);
        }
        Log(real != NULL ? "real xinput1_3.dll loaded" : "ERROR: real xinput1_3.dll not found");
        Loaded = 1;
    }
    LeaveCriticalSection(&Lock);
}

#define PASS(index, type, args, missing) \
    LoadReal();                          \
    return Real[index] != NULL ? ((type) Real[index]) args : (missing)

typedef DWORD (WINAPI *StateFn)(DWORD, STATE *);
typedef DWORD (WINAPI *VibrationFn)(DWORD, VIBRATION *);
typedef DWORD (WINAPI *CapsFn)(DWORD, DWORD, CAPABILITIES *);
typedef void (WINAPI *EnableFn)(BOOL);
typedef DWORD (WINAPI *AudioFn)(DWORD, GUID *, GUID *);
typedef DWORD (WINAPI *BatteryFn)(DWORD, BYTE, void *);
typedef DWORD (WINAPI *KeyFn)(DWORD, DWORD, void *);
typedef DWORD (WINAPI *GuideFn)(DWORD, DWORD, void *);
typedef DWORD (WINAPI *SlotFn)(DWORD);

/* Exported */
DWORD WINAPI PassGetState(DWORD i, STATE *s) { PASS(GET_STATE, StateFn, (i, s), NOT_CONNECTED); }
DWORD WINAPI PassSetState(DWORD i, VIBRATION *v) { PASS(SET_STATE, VibrationFn, (i, v), NOT_CONNECTED); }
DWORD WINAPI PassGetCapabilities(DWORD i, DWORD f, CAPABILITIES *c) { PASS(GET_CAPS, CapsFn, (i, f, c), NOT_CONNECTED); }
void WINAPI PassEnable(BOOL e) { LoadReal(); if (Real[ENABLE] != NULL) ((EnableFn) Real[ENABLE])(e); }
DWORD WINAPI PassGetAudio(DWORD i, GUID *a, GUID *b) { PASS(GET_AUDIO, AudioFn, (i, a, b), NOT_CONNECTED); }
DWORD WINAPI PassGetBattery(DWORD i, BYTE t, void *b) { PASS(GET_BATTERY, BatteryFn, (i, t, b), NOT_CONNECTED); }
DWORD WINAPI PassGetKeystroke(DWORD i, DWORD r, void *k) { PASS(GET_KEY, KeyFn, (i, r, k), NOT_CONNECTED); }
DWORD WINAPI PassGetStateEx(DWORD i, STATE *s) { PASS(GET_STATE_EX, StateFn, (i, s), NOT_CONNECTED); }
DWORD WINAPI PassWaitGuide(DWORD i, DWORD f, void *p) { PASS(WAIT_GUIDE, GuideFn, (i, f, p), NOT_CONNECTED); }
DWORD WINAPI PassCancelGuide(DWORD i) { PASS(CANCEL_GUIDE, SlotFn, (i), NOT_CONNECTED); }
DWORD WINAPI PassPowerOff(DWORD i) { PASS(POWER_OFF, SlotFn, (i), NOT_CONNECTED); }

/* What the game gets */

/* Called through a pointer the compiler can't see through, so that Steam's changes to it count */
static volatile StateFn ViaExport[2] = {PassGetState, PassGetStateEx};
static volatile VibrationFn VibrateViaExport = PassSetState;

static struct { BOOL connected, used; DWORD retryAt; } Slots[SLOTS][2];
static DWORD Packet;
static int PressesLogged;
static DWORD AskedFor[SLOTS];
static HWND Front;
static GAMEPAD Last;

static int Abs(int v) { return v < 0 ? -v : v; }

static void MergeStick(SHORT *x, SHORT *y, SHORT x2, SHORT y2) {
    if (Abs(x2) + Abs(y2) > Abs(*x) + Abs(*y)) {
        *x = x2;
        *y = y2;
    }
}

static BOOL Active(const GAMEPAD *g) {
    return g->wButtons != 0 || g->bLeftTrigger > 100 || g->bRightTrigger > 100 || Abs(g->sThumbLX) > 20000 ||
           Abs(g->sThumbLY) > 20000 || Abs(g->sThumbRX) > 20000 || Abs(g->sThumbRY) > 20000;
}

/* Which window has the focus: games ignore input while it is not theirs */
static void LogFront(void) {
    HWND front = GetForegroundWindow();
    if (front == Front) return;
    Front = front;
    DWORD process = 0;
    GetWindowThreadProcessId(front, &process);
    if (process == GetCurrentProcessId()) {
        Log("game window is in front");
    } else {
        char type[80] = "?";
        GetClassNameA(front, type, sizeof(type));
        Log("ANOTHER WINDOW is in front: process %d, type %s", (int) process, type);
    }
}

static DWORD Merge(DWORD index, STATE *out, int ex) {
    if (out == NULL) return ERROR_INVALID_PARAMETER;
    ZeroMemory(out, sizeof(*out));
    if (index < SLOTS && AskedFor[index]++ == 0) Log("game reads player %d", (int) index + 1);
    if (index != 0) return NOT_CONNECTED;
    LoadReal();
    EnterCriticalSection(&Lock);
    LogFront();
    const DWORD now = GetTickCount();
    GAMEPAD all;
    ZeroMemory(&all, sizeof(all));
    for (int slot = 0; slot < SLOTS; slot++) {
        for (int way = 0; way < 2; way++) {
            /* Asking for a pad that isn't there takes long, so only do that now and then */
            if (!Slots[slot][way].connected && Slots[slot][way].retryAt != 0 &&
                (LONG) (now - Slots[slot][way].retryAt) < 0) continue;
            StateFn get = way == 0 ? ViaExport[ex] : (StateFn) Real[ex ? GET_STATE_EX : GET_STATE];
            STATE s;
            ZeroMemory(&s, sizeof(s));
            const BOOL connected = get != NULL && get(slot, &s) == ERROR_SUCCESS;
            if (connected != Slots[slot][way].connected) {
                Log("slot %d %s (%s)", slot, connected ? "connected" : "gone", way == 0 ? "through Steam" : "directly");
                Slots[slot][way].connected = connected;
            }
            if (!connected) {
                Slots[slot][way].retryAt = (now + RETRY_MS + slot * 170 + way * 80) | 1;
                continue;
            }
            const GAMEPAD *g = &s.Gamepad;
            if (!Slots[slot][way].used && Active(g)) {
                Slots[slot][way].used = TRUE;
                Log("first input from slot %d (%s)", slot, way == 0 ? "through Steam" : "directly");
            }
            all.wButtons |= g->wButtons;
            if (g->bLeftTrigger > all.bLeftTrigger) all.bLeftTrigger = g->bLeftTrigger;
            if (g->bRightTrigger > all.bRightTrigger) all.bRightTrigger = g->bRightTrigger;
            MergeStick(&all.sThumbLX, &all.sThumbLY, g->sThumbLX, g->sThumbLY);
            MergeStick(&all.sThumbRX, &all.sThumbRY, g->sThumbRX, g->sThumbRY);
        }
    }
    if ((all.wButtons & ~Last.wButtons) != 0 && PressesLogged < 60) {
        PressesLogged++;
        Log("pressed: buttons %04x", all.wButtons);
    }
    const BYTE *a = (const BYTE *) &all, *b = (const BYTE *) &Last;
    for (size_t i = 0; i < sizeof(all); i++) {
        if (a[i] == b[i]) continue;
        Packet++;
        Last = all;
        break;
    }
    out->dwPacketNumber = Packet;
    out->Gamepad = all;
    LeaveCriticalSection(&Lock);
    /* Always there, also while no pad is: the game never has a controller to miss */
    return ERROR_SUCCESS;
}

static DWORD WINAPI MergedGetState(DWORD i, STATE *s) { return Merge(i, s, 0); }
static DWORD WINAPI MergedGetStateEx(DWORD i, STATE *s) { return Merge(i, s, 1); }

static DWORD WINAPI MergedSetState(DWORD index, VIBRATION *v) {
    if (index != 0) return NOT_CONNECTED;
    for (int slot = 0; slot < SLOTS; slot++) {
        VIBRATION copy = *v;
        if (Slots[slot][0].connected) VibrateViaExport(slot, &copy);
    }
    return ERROR_SUCCESS;
}

static DWORD WINAPI MergedGetCapabilities(DWORD index, DWORD flags, CAPABILITIES *c) {
    (void) flags;
    if (c == NULL) return ERROR_INVALID_PARAMETER;
    static DWORD asked;
    if (index < SLOTS && !(asked & (1u << index))) {
        asked |= 1u << index;
        Log("game asks what player %d has", (int) index + 1);
    }
    ZeroMemory(c, sizeof(*c));
    if (index != 0) return NOT_CONNECTED;
    c->Type = c->SubType = 1; /* gamepad */
    c->Gamepad.wButtons = 0xf3ff;
    c->Gamepad.bLeftTrigger = c->Gamepad.bRightTrigger = 0xff;
    c->Gamepad.sThumbLX = c->Gamepad.sThumbLY = c->Gamepad.sThumbRX = c->Gamepad.sThumbRY = (SHORT) 0xffc0;
    c->Vibration.wLeftMotorSpeed = c->Vibration.wRightMotorSpeed = 0xff;
    return ERROR_SUCCESS;
}

static void WINAPI LoggedEnable(BOOL enable) {
    Log("game switches controllers %s", enable ? "on" : "off");
    PassEnable(enable);
}

static DWORD WINAPI LoggedGetBattery(DWORD i, BYTE t, void *b) {
    static LONG once;
    if (InterlockedIncrement(&once) == 1) Log("game asks for the battery");
    return PassGetBattery(i, t, b);
}

static DWORD WINAPI LoggedGetKeystroke(DWORD i, DWORD r, void *k) {
    static LONG once;
    if (InterlockedIncrement(&once) == 1) Log("game reads keystrokes, player %d", (int) i + 1);
    return PassGetKeystroke(i, r, k);
}

static const struct { void *exported, *merged; const char *name; WORD ordinal; } Redirects[] = {
    {PassGetState, MergedGetState, "XInputGetState", 2},
    {PassSetState, MergedSetState, "XInputSetState", 3},
    {PassGetCapabilities, MergedGetCapabilities, "XInputGetCapabilities", 4},
    {PassGetStateEx, MergedGetStateEx, NULL, 100},
    {PassEnable, LoggedEnable, "XInputEnable", 5},
    {PassGetBattery, LoggedGetBattery, "XInputGetBatteryInformation", 7},
    {PassGetKeystroke, LoggedGetKeystroke, "XInputGetKeystroke", 8},
};
#define REDIRECTS ((int) (sizeof(Redirects) / sizeof(Redirects[0])))

/* DirectInput */

typedef HRESULT (WINAPI *CreateFn)(HINSTANCE, DWORD, REFIID, void **, IUnknown *);
static CreateFn RealCreate;

static BOOL IsController(DWORD type) {
    type &= 0xff;
    return type >= DI8DEVTYPE_JOYSTICK && type <= DI8DEVTYPE_1STPERSON;
}

/* The A and W versions differ only in the strings, so each needs its own set */
#define HIDE_CONTROLLERS(X, NAME_FORMAT)                                                                          \
    typedef struct { LPDIENUMDEVICESCALLBACK##X callback; void *context; } List##X;                               \
    static HRESULT (WINAPI *RealEnum##X)(IDirectInput8##X *, DWORD, LPDIENUMDEVICESCALLBACK##X, void *, DWORD);   \
    static BOOL CALLBACK Filter##X(const DIDEVICEINSTANCE##X *d, void *context) {                                 \
        const List##X *list = context;                                                                            \
        static int logged;                                                                                        \
        if (IsController(d->dwDevType)) {                                                                         \
            if (logged++ < 12) Log("hidden from DirectInput: " NAME_FORMAT, d->tszProductName);                   \
            return DIENUM_CONTINUE;                                                                               \
        }                                                                                                         \
        return list->callback(d, list->context);                                                                  \
    }                                                                                                             \
    static HRESULT WINAPI Enum##X(IDirectInput8##X *di, DWORD type, LPDIENUMDEVICESCALLBACK##X callback,          \
                                  void *context, DWORD flags) {                                                   \
        List##X list = {callback, context};                                                                       \
        static int logged;                                                                                        \
        if (logged++ < 4) Log("game lists DirectInput devices, type %d", (int) type);                             \
        return RealEnum##X(di, type, callback != NULL ? Filter##X : NULL, &list, flags);                          \
    }                                                                                                             \
    static void Hide##X(IDirectInput8##X *di) {                                                                   \
        void **entry = (void **) &di->lpVtbl->EnumDevices;                                                        \
        if (*entry == (void *) Enum##X) return;                                                                   \
        RealEnum##X = di->lpVtbl->EnumDevices;                                                                    \
        Log("DirectInput controllers will be hidden: %s", Replace(entry, (void *) Enum##X) ? "ok" : "FAILED");    \
    }

static BOOL Replace(void **entry, void *value);
HIDE_CONTROLLERS(A, "%s")
HIDE_CONTROLLERS(W, "%ls")

static const GUID DirectInputA = {0xBF798030, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
static const GUID DirectInputW = {0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};

static HRESULT WINAPI Create(HINSTANCE instance, DWORD version, REFIID id, void **out, IUnknown *outer) {
    const HRESULT result = RealCreate(instance, version, id, out, outer);
    if (SUCCEEDED(result) && out != NULL && *out != NULL) {
        if (memcmp(id, &DirectInputA, sizeof(GUID)) == 0) {
            HideA(*out);
        } else if (memcmp(id, &DirectInputW, sizeof(GUID)) == 0) {
            HideW(*out);
        } else {
            Log("unknown DirectInput version");
        }
    } else {
        Log("DirectInput failed: %08x", (unsigned) result);
    }
    return result;
}

#include "gfx.h"

/* For a game that looks the functions up itself instead of importing them */
static FARPROC WINAPI RedirectedGetProcAddress(HMODULE module, LPCSTR name) {
    if (module == Self) {
        for (int i = 0; i < REDIRECTS; i++) {
            const BOOL same = HIWORD((DWORD) (ULONG_PTR) name) == 0
                              ? LOWORD((DWORD) (ULONG_PTR) name) == Redirects[i].ordinal
                              : Redirects[i].name != NULL && lstrcmpA(name, Redirects[i].name) == 0;
            if (same) {
                Log("game looked up function %d", Redirects[i].ordinal);
                return (FARPROC) Redirects[i].merged;
            }
        }
    }
    FARPROC found = GetProcAddress(module, name);
    if (found != NULL && HIWORD((DWORD) (ULONG_PTR) name) != 0 && lstrcmpA(name, "DirectInput8Create") == 0) {
        Log("game looked up DirectInput");
        if (RealCreate == NULL) RealCreate = (CreateFn) found;
        return (FARPROC) Create;
    }
    if (found != NULL && HIWORD((DWORD) (ULONG_PTR) name) != 0) {
        void *ours = GraphicsFor(name, (void *) found);
        if (ours != NULL) {
            Log("game looked up %s", name);
            return (FARPROC) ours;
        }
    }
    return found;
}

static BOOL Replace(void **entry, void *value) {
    DWORD old;
    if (!VirtualProtect(entry, sizeof(void *), PAGE_READWRITE, &old)) return FALSE;
    *entry = value;
    VirtualProtect(entry, sizeof(void *), old, &old);
    return TRUE;
}

/* Points the game's own references to the exported functions at the merging ones */
static int Redirect(void) {
    BYTE *base = (BYTE *) GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *) (base + ((IMAGE_DOS_HEADER *) base)->e_lfanew);
    const DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (rva == 0) return 0;
    void *lookup = (void *) GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetProcAddress");
    HMODULE dinput = GetModuleHandleA("dinput8.dll");
    void *create = dinput != NULL ? (void *) GetProcAddress(dinput, "DirectInput8Create") : NULL;
    int count = 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *) (base + rva); d->Name != 0; d++) {
        for (void **entry = (void **) (base + d->FirstThunk); *entry != NULL; entry++) {
            for (int i = 0; i < REDIRECTS; i++) {
                if (*entry == Redirects[i].exported && Replace(entry, Redirects[i].merged)) {
                    count++;
                    break;
                }
            }
            if (create != NULL && *entry == create) {
                RealCreate = (CreateFn) create;
                if (Replace(entry, (void *) Create)) count++;
            }
            if (*entry == lookup) Replace(entry, (void *) RedirectedGetProcAddress);
        }
    }
    return count + RedirectGraphics(base);
}

/* A packed game may fill in its references only after it started */
static DWORD WINAPI Watch(void *unused) {
    (void) unused;
    /* Often at first, so as to be in time for the start of 3D */
    for (int i = 0; i < 2000; i++) {
        const int count = Redirect();
        if (count > 0) Log("%d functions redirected late", count);
        Sleep(i < 1500 ? 10 : 100);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved) {
    (void) reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        Self = self;
        InitializeCriticalSection(&Lock);
        DisableThreadLibraryCalls(self);
        GetModuleFileNameA(self, LogPath, MAX_PATH - 1);
        char *slash = LogPath;
        for (char *p = LogPath; *p != '\0'; p++) {
            if (*p == '\\') slash = p + 1;
        }
        lstrcpyA(slash, "anypad.log");
        DeleteFileA(LogPath);
        Log("anypad 3 started, %d functions redirected", Redirect());
        HANDLE t = CreateThread(NULL, 0, Watch, NULL, 0, NULL);
        if (t != NULL) CloseHandle(t);
    }
    return TRUE;
}

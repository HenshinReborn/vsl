/*
 * Keeps the game on the real graphics card.
 *
 * Windows also lists "Microsoft Basic Render Driver", which draws on the processor. Some games end
 * up on it when a screen is connected to a chip without a proper driver. So it is left out of what
 * the game sees, and if the game asks for it (or for software drawing) it gets the card instead.
 * If the card refuses, the game gets what it asked for, and the reason is in the log.
 */
#include <dxgi.h>
#include <d3d11.h>

static BOOL Replace(void **entry, void *value);

static const GUID FactoryId1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
static const GUID DxgiDeviceId = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};

typedef HRESULT (WINAPI *FactoryFn)(REFIID, void **);
typedef HRESULT (WINAPI *Factory2Fn)(UINT, REFIID, void **);
typedef HRESULT (WINAPI *EnumFn)(IDXGIFactory *, UINT, IDXGIAdapter **);
typedef HRESULT (WINAPI *Enum1Fn)(IDXGIFactory1 *, UINT, IDXGIAdapter1 **);

static FactoryFn RealFactory, RealFactory1;
static Factory2Fn RealFactory2;
static PFN_D3D11_CREATE_DEVICE RealDevice;
static PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN RealDeviceChain;
static EnumFn RealEnum;
static Enum1Fn RealEnum1;

static BOOL IsBasic(IDXGIAdapter *a) {
    DXGI_ADAPTER_DESC d;
    return SUCCEEDED(IDXGIAdapter_GetDesc(a, &d)) && d.VendorId == 0x1414;
}

/* The index-th adapter that isn't the basic one. If all are basic, the list stays as it is. */
#define LIST_CARDS(NAME, FACTORY, ADAPTER, REAL)                                                          \
    static HRESULT WINAPI NAME(FACTORY *f, UINT index, ADAPTER **out) {                                   \
        if (out == NULL) return REAL(f, index, out);                                                      \
        UINT cards = 0;                                                                                   \
        ADAPTER *a;                                                                                       \
        for (UINT i = 0; REAL(f, i, &a) == S_OK; i++) {                                                   \
            if (!IsBasic((IDXGIAdapter *) a) && cards++ == index) {                                       \
                *out = a;                                                                                 \
                return S_OK;                                                                              \
            }                                                                                             \
            a->lpVtbl->Release(a);                                                                        \
        }                                                                                                 \
        if (cards == 0) return REAL(f, index, out);                                                       \
        *out = NULL;                                                                                      \
        return DXGI_ERROR_NOT_FOUND;                                                                      \
    }
LIST_CARDS(ListCards, IDXGIFactory, IDXGIAdapter, RealEnum)
LIST_CARDS(ListCards1, IDXGIFactory1, IDXGIAdapter1, RealEnum1)

static void HideBasic(IUnknown *made) {
    IDXGIFactory1 *f;
    if (made == NULL || FAILED(IUnknown_QueryInterface(made, &FactoryId1, (void **) &f))) return;
    void **e = (void **) &f->lpVtbl->EnumAdapters, **e1 = (void **) &f->lpVtbl->EnumAdapters1;
    static BOOL listed;
    if (!listed) {
        listed = TRUE;
        IDXGIAdapter1 *a;
        for (UINT i = 0; IDXGIFactory1_EnumAdapters1(f, i, &a) == S_OK; i++) {
            DXGI_ADAPTER_DESC1 d;
            IDXGIOutput *o;
            UINT screens = 0;
            IDXGIAdapter1_GetDesc1(a, &d);
            while (IDXGIAdapter1_EnumOutputs(a, screens, &o) == S_OK) { IDXGIOutput_Release(o); screens++; }
            Log("graphics %d: %ls, %d screens, flags %x", (int) i, d.Description, (int) screens, (unsigned) d.Flags);
            IDXGIAdapter1_Release(a);
        }
    }
    if (*e != (void *) ListCards && (RealEnum == NULL || *e == (void *) RealEnum)) {
        RealEnum = (EnumFn) *e;
        Replace(e, (void *) ListCards);
    }
    if (*e1 != (void *) ListCards1 && (RealEnum1 == NULL || *e1 == (void *) RealEnum1)) {
        RealEnum1 = (Enum1Fn) *e1;
        Replace(e1, (void *) ListCards1);
    }
    IDXGIFactory1_Release(f);
}

static HRESULT WINAPI MakeFactory(REFIID id, void **out) {
    const HRESULT r = RealFactory(id, out);
    if (SUCCEEDED(r) && out != NULL) HideBasic(*out);
    return r;
}
static HRESULT WINAPI MakeFactory1(REFIID id, void **out) {
    const HRESULT r = RealFactory1(id, out);
    if (SUCCEEDED(r) && out != NULL) HideBasic(*out);
    return r;
}
static HRESULT WINAPI MakeFactory2(UINT flags, REFIID id, void **out) {
    const HRESULT r = RealFactory2(flags, id, out);
    if (SUCCEEDED(r) && out != NULL) HideBasic(*out);
    return r;
}

/* The card with the most memory. The caller releases it. */
static IDXGIAdapter *BestCard(void) {
    HMODULE dxgi = LoadLibraryA("dxgi.dll");
    FactoryFn make = dxgi != NULL ? (FactoryFn) GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
    IDXGIFactory1 *f;
    if (make == NULL || FAILED(make(&FactoryId1, (void **) &f))) return NULL;
    HideBasic((IUnknown *) f);
    IDXGIAdapter1 *a, *best = NULL;
    SIZE_T most = 0;
    for (UINT i = 0; IDXGIFactory1_EnumAdapters1(f, i, &a) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        IDXGIAdapter1_GetDesc1(a, &d);
        if (d.VendorId != 0x1414 && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (best == NULL || d.DedicatedVideoMemory > most)) {
            if (best != NULL) IDXGIAdapter1_Release(best);
            best = a;
            most = d.DedicatedVideoMemory;
        } else {
            IDXGIAdapter1_Release(a);
        }
    }
    IDXGIFactory1_Release(f);
    return (IDXGIAdapter *) best;
}

static void LogUsed(ID3D11Device *device) {
    IDXGIDevice *x;
    IDXGIAdapter *a;
    if (device == NULL || FAILED(ID3D11Device_QueryInterface(device, &DxgiDeviceId, (void **) &x))) return;
    if (SUCCEEDED(IDXGIDevice_GetAdapter(x, &a))) {
        DXGI_ADAPTER_DESC d;
        IDXGIAdapter_GetDesc(a, &d);
        Log("game draws with: %ls, level %x", d.Description, (unsigned) ID3D11Device_GetFeatureLevel(device));
        IDXGIAdapter_Release(a);
    }
    IDXGIDevice_Release(x);
}

static HRESULT Start(BOOL chain, IDXGIAdapter *a, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
                     const D3D_FEATURE_LEVEL *levels, UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC *desc,
                     IDXGISwapChain **swap, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    return chain ? RealDeviceChain(a, type, software, flags, levels, count, sdk, desc, swap, device, level, context)
                 : RealDevice(a, type, software, flags, levels, count, sdk, device, level, context);
}

static HRESULT StartOnCard(BOOL chain, IDXGIAdapter *a, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
                           const D3D_FEATURE_LEVEL *levels, UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC *desc,
                           IDXGISwapChain **swap, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    DXGI_ADAPTER_DESC d;
    ZeroMemory(&d, sizeof(d));
    if (a != NULL) IDXGIAdapter_GetDesc(a, &d);
    Log("game starts 3D: type %d, flags %x, %d levels from %x, card: %ls", (int) type, flags, (int) count,
        levels != NULL && count > 0 ? (unsigned) levels[0] : 0, a != NULL ? d.Description : L"any");
    HRESULT r = E_FAIL;
    /* Type "unknown" means "the given adapter", a real card there is the game's own good choice */
    if (a == NULL || d.VendorId == 0x1414) {
        IDXGIAdapter *best = BestCard();
        if (best != NULL) {
            r = Start(chain, best, D3D_DRIVER_TYPE_UNKNOWN, NULL, flags, levels, count, sdk, desc, swap, device, level, context);
            Log("on the graphics card: %s (%08x)", SUCCEEDED(r) ? "ok" : "REFUSED", (unsigned) r);
            IDXGIAdapter_Release(best);
        } else {
            Log("NO GRAPHICS CARD FOUND");
        }
    }
    if (FAILED(r)) {
        r = Start(chain, a, type, software, flags, levels, count, sdk, desc, swap, device, level, context);
        Log("as the game asked: %08x", (unsigned) r);
    }
    if (SUCCEEDED(r) && device != NULL) LogUsed(*device);
    return r;
}

static HRESULT WINAPI MakeDevice(IDXGIAdapter *a, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
                                 const D3D_FEATURE_LEVEL *levels, UINT count, UINT sdk, ID3D11Device **device,
                                 D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    return StartOnCard(FALSE, a, type, software, flags, levels, count, sdk, NULL, NULL, device, level, context);
}
static HRESULT WINAPI MakeDeviceChain(IDXGIAdapter *a, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
                                      const D3D_FEATURE_LEVEL *levels, UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC *desc,
                                      IDXGISwapChain **swap, ID3D11Device **device, D3D_FEATURE_LEVEL *level,
                                      ID3D11DeviceContext **context) {
    return StartOnCard(TRUE, a, type, software, flags, levels, count, sdk, desc, swap, device, level, context);
}

static const struct { const char *name; void **real; void *ours; } Graphics[] = {
    {"CreateDXGIFactory", (void **) &RealFactory, MakeFactory},
    {"CreateDXGIFactory1", (void **) &RealFactory1, MakeFactory1},
    {"CreateDXGIFactory2", (void **) &RealFactory2, MakeFactory2},
    {"D3D11CreateDevice", (void **) &RealDevice, MakeDevice},
    {"D3D11CreateDeviceAndSwapChain", (void **) &RealDeviceChain, MakeDeviceChain},
};
#define GRAPHICS ((int) (sizeof(Graphics) / sizeof(Graphics[0])))

/* NULL if it isn't one of the above */
static void *GraphicsFor(const char *name, void *real) {
    for (int i = 0; i < GRAPHICS; i++) {
        if (lstrcmpA(name, Graphics[i].name) != 0) continue;
        if (real != Graphics[i].ours && *Graphics[i].real == NULL) *Graphics[i].real = real;
        return Graphics[i].ours;
    }
    return NULL;
}

/* Goes by name, because Windows' compatibility fixes may have changed the addresses */
static int RedirectGraphics(BYTE *base) {
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *) (base + ((IMAGE_DOS_HEADER *) base)->e_lfanew);
    const DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (rva == 0) return 0;
    int count = 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *) (base + rva); d->Name != 0; d++) {
        const char *dll = (const char *) (base + d->Name);
        if (d->OriginalFirstThunk == 0 || (lstrcmpiA(dll, "d3d11.dll") != 0 && lstrcmpiA(dll, "dxgi.dll") != 0)) continue;
        IMAGE_THUNK_DATA *n = (IMAGE_THUNK_DATA *) (base + d->OriginalFirstThunk);
        void **entry = (void **) (base + d->FirstThunk);
        for (; n->u1.AddressOfData != 0; n++, entry++) {
            if (IMAGE_SNAP_BY_ORDINAL(n->u1.Ordinal)) continue;
            /* A packed game's entry still holds a small offset until it is filled in */
            if ((ULONG_PTR) *entry == n->u1.AddressOfData || (ULONG_PTR) *entry < 0x10000) continue;
            void *ours = GraphicsFor((const char *) ((IMAGE_IMPORT_BY_NAME *) (base + n->u1.AddressOfData))->Name, *entry);
            if (ours != NULL && *entry != ours && Replace(entry, ours)) count++;
        }
    }
    return count;
}

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef CINTERFACE
#define CINTERFACE
#endif

#include "now_playing.h"

#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <shcore.h>
#include <winstring.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.media.h>
#include <windows.storage.streams.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

extern void blood_win_wake_ui(void);

enum { ORDERS_KEPT = 16 };

static const IID BYM_IID_ISmtcInterop = {
    0xddb0472d, 0xc911, 0x4a1f, { 0x86, 0xd9, 0xdc, 0x3d, 0x71, 0xa9, 0x5f, 0x5a }
};
static const IID BYM_IID_ISmtc = {
    0x99fa3ff4, 0x1742, 0x42a6, { 0x90, 0x2e, 0x08, 0x7d, 0x41, 0xf9, 0x65, 0xec }
};
static const IID BYM_IID_ISmtc2 = {
    0xea98d2f6, 0x7f3c, 0x4af2, { 0xa5, 0x86, 0x72, 0x88, 0x98, 0x08, 0xef, 0xb1 }
};
static const IID BYM_IID_ITimelineProps = {
    0x5125316a, 0xc3a2, 0x475b, { 0x85, 0x07, 0x93, 0x53, 0x4d, 0xc8, 0x8f, 0x15 }
};
static const IID BYM_IID_IMusicProps2 = {
    0x00368462, 0x97d3, 0x44b9, { 0xb0, 0x0f, 0x00, 0x8a, 0xfc, 0xef, 0xaf, 0x18 }
};
static const IID BYM_IID_IButtonHandler = {
    0x0557e996, 0x7b23, 0x5bae, { 0xaa, 0x81, 0xea, 0x0d, 0x67, 0x11, 0x43, 0xa4 }
};
static const IID BYM_IID_ISeekHandler = {
    0x44e34f15, 0xbdc0, 0x50a7, { 0xac, 0xe4, 0x39, 0xe9, 0x1f, 0xb7, 0x53, 0xf1 }
};
static const IID BYM_IID_IRandomAccessStream = {
    0x905a0fe1, 0xbc53, 0x11df, { 0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda }
};
static const IID BYM_IID_IRandomAccessStreamRefStatics = {
    0x857309dc, 0x3fbf, 0x4e7d, { 0x98, 0x6f, 0xef, 0x3b, 0x1a, 0x07, 0xa9, 0x64 }
};
static const IID BYM_IID_IAgileObject = {
    0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 }
};

typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls BymSmtc;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls2 BymSmtc2;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsTimelineProperties BymTimeline;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsDisplayUpdater BymUpdater;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties BymMusicProps;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties2 BymMusicProps2;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsButtonPressedEventArgs BymBtnArgs;
typedef __x_ABI_CWindows_CMedia_CIPlaybackPositionChangeRequestedEventArgs BymSeekArgs;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs BymBtnHandler;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgs BymSeekHandler;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream BymRas;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference BymRasRef;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics BymRasRefStatics;

static struct {
    SRWLOCK lock;
    BymNowOrder orders[ORDERS_KEPT];
    uint32_t count;
    uint32_t allows;
    int32_t open;
    BymSmtc *smtc;
    BymSmtc2 *smtc2;
    BymUpdater *updater;
    BymRasRef *thumb;
    EventRegistrationToken btn_token;
    EventRegistrationToken seek_token;
    int32_t has_token;
    int32_t has_seek_token;
    int32_t ro_init;
} g_now = { .lock = SRWLOCK_INIT };

static void push_order(uint32_t kind, uint32_t needs, uint64_t pos_ms) {
    AcquireSRWLockExclusive(&g_now.lock);
    int taken = g_now.open && (g_now.allows & needs) && g_now.count < ORDERS_KEPT;
    if (taken) {
        g_now.orders[g_now.count++] = (BymNowOrder){ .pos_ms = pos_ms, .kind = kind, .spare = 0 };
    }
    ReleaseSRWLockExclusive(&g_now.lock);
    if (taken) blood_win_wake_ui();
}

typedef struct {
    BymBtnHandler iface;
    atomic_int refs;
} BtnCallback;

static HRESULT STDMETHODCALLTYPE btn_qi(BymBtnHandler *self, REFIID riid, void **out) {
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &BYM_IID_IButtonHandler) || IsEqualIID(riid, &BYM_IID_IAgileObject)) {
        *out = self;
        self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE btn_addref(BymBtnHandler *self) {
    BtnCallback *cb = (BtnCallback *)self;
    return (ULONG)atomic_fetch_add(&cb->refs, 1) + 1;
}

static ULONG STDMETHODCALLTYPE btn_release(BymBtnHandler *self) {
    BtnCallback *cb = (BtnCallback *)self;
    int32_t left = atomic_fetch_sub(&cb->refs, 1) - 1;
    if (left == 0) free(cb);
    return (ULONG)left;
}

typedef struct {
    enum __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton btn;
    int32_t kind;
    uint32_t allow;
} BtnMap;

static const BtnMap k_btn_map[4] = {
    { SystemMediaTransportControlsButton_Play, BYM_ORDER_PLAY, BYM_CAN_PLAY },
    { SystemMediaTransportControlsButton_Pause, BYM_ORDER_PAUSE, BYM_CAN_PLAY },
    { SystemMediaTransportControlsButton_Next, BYM_ORDER_NEXT, BYM_CAN_NEXT },
    { SystemMediaTransportControlsButton_Previous, BYM_ORDER_PREV, BYM_CAN_PREV },
};

static HRESULT STDMETHODCALLTYPE btn_invoke(BymBtnHandler *self, BymSmtc *sender, BymBtnArgs *args) {
    (void)self;
    (void)sender;
    if (!args) return S_OK;
    enum __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton btn;
    if (FAILED(args->lpVtbl->get_Button(args, &btn))) return S_OK;
    for (size_t i = 0; i < 4; i++) {
        if (k_btn_map[i].btn == btn) {
            push_order(k_btn_map[i].kind, k_btn_map[i].allow, 0);
            break;
        }
    }
    return S_OK;
}

static struct __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgsVtbl g_btn_vtbl = {
    btn_qi,
    btn_addref,
    btn_release,
    btn_invoke
};

typedef struct {
    BymSeekHandler iface;
    atomic_int refs;
} SeekCallback;

static HRESULT STDMETHODCALLTYPE seek_qi(BymSeekHandler *self, REFIID riid, void **out) {
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &BYM_IID_ISeekHandler) || IsEqualIID(riid, &BYM_IID_IAgileObject)) {
        *out = self;
        self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE seek_addref(BymSeekHandler *self) {
    SeekCallback *cb = (SeekCallback *)self;
    return (ULONG)atomic_fetch_add(&cb->refs, 1) + 1;
}

static ULONG STDMETHODCALLTYPE seek_release(BymSeekHandler *self) {
    SeekCallback *cb = (SeekCallback *)self;
    int32_t left = atomic_fetch_sub(&cb->refs, 1) - 1;
    if (left == 0) free(cb);
    return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE seek_invoke(BymSeekHandler *self, BymSmtc *sender, BymSeekArgs *args) {
    (void)self;
    (void)sender;
    if (!args) return S_OK;
    struct __x_ABI_CWindows_CFoundation_CTimeSpan ts;
    if (FAILED(args->lpVtbl->get_RequestedPlaybackPosition(args, &ts))) return S_OK;
    if (ts.Duration < 0) return S_OK;
    push_order(BYM_ORDER_SEEK, BYM_CAN_SEEK, (uint64_t)(ts.Duration / 10000));
    return S_OK;
}

static struct __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgsVtbl g_seek_vtbl = {
    seek_qi,
    seek_addref,
    seek_release,
    seek_invoke
};

static BtnCallback *g_btn_cb = NULL;
static SeekCallback *g_seek_cb = NULL;

typedef struct {
    DWORD pid;
    HWND hwnd;
} FindWin;

static BOOL CALLBACK find_win_cb(HWND hwnd, LPARAM lparam) {
    FindWin *f = (FindWin *)lparam;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != f->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;
    f->hwnd = hwnd;
    return FALSE;
}

static HWND find_own_hwnd(void) {
    FindWin f = { GetCurrentProcessId(), NULL };
    EnumWindows(find_win_cb, (LPARAM)&f);
    return f.hwnd;
}

static int acquire_smtc_for_hwnd(HWND hwnd) {
    HSTRING cls = NULL;
    HSTRING_HEADER hdr;
    const wchar_t *name = L"Windows.Media.SystemMediaTransportControls";
    if (FAILED(WindowsCreateStringReference(name, (UINT32)wcslen(name), &hdr, &cls))) return 0;
    ISystemMediaTransportControlsInterop *interop = NULL;
    HRESULT hr = RoGetActivationFactory(cls, &BYM_IID_ISmtcInterop, (void **)&interop);
    if (FAILED(hr) || !interop) return 0;
    hr = ISystemMediaTransportControlsInterop_GetForWindow(interop, hwnd, &BYM_IID_ISmtc, (void **)&g_now.smtc);
    ISystemMediaTransportControlsInterop_Release(interop);
    return SUCCEEDED(hr) && g_now.smtc != NULL;
}

static void attach_btn_handler(void) {
    g_btn_cb = (BtnCallback *)calloc(1, sizeof(BtnCallback));
    if (!g_btn_cb) return;
    g_btn_cb->iface.lpVtbl = &g_btn_vtbl;
    atomic_init(&g_btn_cb->refs, 1);
    if (SUCCEEDED(g_now.smtc->lpVtbl->add_ButtonPressed(g_now.smtc, &g_btn_cb->iface, &g_now.btn_token))) {
        g_now.has_token = 1;
    }
}

static void attach_seek_handler(void) {
    HRESULT hr = g_now.smtc->lpVtbl->QueryInterface(g_now.smtc, &BYM_IID_ISmtc2, (void **)&g_now.smtc2);
    if (FAILED(hr) || !g_now.smtc2) return;
    g_seek_cb = (SeekCallback *)calloc(1, sizeof(SeekCallback));
    if (!g_seek_cb) return;
    g_seek_cb->iface.lpVtbl = &g_seek_vtbl;
    atomic_init(&g_seek_cb->refs, 1);
    if (SUCCEEDED(g_now.smtc2->lpVtbl->add_PlaybackPositionChangeRequested(g_now.smtc2, &g_seek_cb->iface, &g_now.seek_token))) {
        g_now.has_seek_token = 1;
    }
}

static int ensure_smtc(void) {
    if (g_now.smtc) return 1;
    HWND hwnd = find_own_hwnd();
    if (!hwnd || !acquire_smtc_for_hwnd(hwnd)) return 0;
    g_now.smtc->lpVtbl->get_DisplayUpdater(g_now.smtc, &g_now.updater);
    g_now.smtc->lpVtbl->put_IsEnabled(g_now.smtc, 1);
    g_now.smtc->lpVtbl->put_IsPlayEnabled(g_now.smtc, 1);
    g_now.smtc->lpVtbl->put_IsPauseEnabled(g_now.smtc, 1);
    attach_btn_handler();
    attach_seek_handler();
    return 1;
}

static HSTRING hstring_from_utf8(const uint8_t *bytes, size_t len) {
    if (!bytes || len == 0) {
        HSTRING empty = NULL;
        WindowsCreateString(L"", 0, &empty);
        return empty;
    }
    int wn = MultiByteToWideChar(CP_UTF8, 0, (const char *)bytes, (int)len, NULL, 0);
    if (wn <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, (const char *)bytes, (int)len, w, wn);
    HSTRING h = NULL;
    WindowsCreateString(w, (UINT32)wn, &h);
    free(w);
    return h;
}

static BymTimeline *create_timeline_props(void) {
    HSTRING cls = NULL;
    HSTRING_HEADER hdr;
    const wchar_t *name = L"Windows.Media.SystemMediaTransportControlsTimelineProperties";
    if (FAILED(WindowsCreateStringReference(name, (UINT32)wcslen(name), &hdr, &cls))) return NULL;
    IInspectable *insp = NULL;
    if (FAILED(RoActivateInstance(cls, &insp)) || !insp) return NULL;
    BymTimeline *tp = NULL;
    HRESULT hr = insp->lpVtbl->QueryInterface(insp, &BYM_IID_ITimelineProps, (void **)&tp);
    insp->lpVtbl->Release(insp);
    return SUCCEEDED(hr) ? tp : NULL;
}

static void update_timeline(const BymNowFacts *facts) {
    if (!g_now.smtc2 || !facts || facts->dur_ms == 0) return;
    BymTimeline *tp = create_timeline_props();
    if (!tp) return;
    struct __x_ABI_CWindows_CFoundation_CTimeSpan zero = { 0 };
    struct __x_ABI_CWindows_CFoundation_CTimeSpan dur = { (INT64)(facts->dur_ms * 10000ULL) };
    struct __x_ABI_CWindows_CFoundation_CTimeSpan pos = { (INT64)(facts->pos_ms * 10000ULL) };
    tp->lpVtbl->put_StartTime(tp, zero);
    tp->lpVtbl->put_EndTime(tp, dur);
    tp->lpVtbl->put_MinSeekTime(tp, zero);
    tp->lpVtbl->put_MaxSeekTime(tp, (facts->allows & BYM_CAN_SEEK) ? dur : zero);
    tp->lpVtbl->put_Position(tp, pos);
    g_now.smtc2->lpVtbl->UpdateTimelineProperties(g_now.smtc2, tp);
    tp->lpVtbl->Release(tp);
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static HGLOBAL build_bmp_global(const uint8_t *rgba, uint32_t side) {
    uint64_t pixels = (uint64_t)side * (uint64_t)side * 4ULL;
    uint64_t total = 54ULL + pixels;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)total);
    if (!mem) return NULL;
    uint8_t *dst = (uint8_t *)GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return NULL;
    }
    memset(dst, 0, 54);
    dst[0] = 'B';
    dst[1] = 'M';
    put_le32(dst + 2, (uint32_t)total);
    put_le32(dst + 10, 54u);
    put_le32(dst + 14, 40u);
    put_le32(dst + 18, side);
    put_le32(dst + 22, (uint32_t)(-(int32_t)side));
    put_le16(dst + 26, 1u);
    put_le16(dst + 28, 32u);
    put_le32(dst + 34, (uint32_t)pixels);
    uint8_t *out = dst + 54;
    size_t count = (size_t)side * (size_t)side;
    for (size_t i = 0; i < count; i++) {
        out[i * 4 + 0] = rgba[i * 4 + 2];
        out[i * 4 + 1] = rgba[i * 4 + 1];
        out[i * 4 + 2] = rgba[i * 4 + 0];
        out[i * 4 + 3] = rgba[i * 4 + 3];
    }
    GlobalUnlock(mem);
    return mem;
}

static BymRas *ras_from_rgba(const uint8_t *rgba, uint32_t side) {
    HGLOBAL mem = build_bmp_global(rgba, side);
    if (!mem) return NULL;
    IStream *stm = NULL;
    if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &stm)) || !stm) {
        GlobalFree(mem);
        return NULL;
    }
    BymRas *ras = NULL;
    HRESULT hr = CreateRandomAccessStreamOverStream(stm, BSOS_DEFAULT, &BYM_IID_IRandomAccessStream, (void **)&ras);
    IStream_Release(stm);
    return SUCCEEDED(hr) ? ras : NULL;
}

static BymRasRef *make_thumb_ref(const uint8_t *rgba, uint32_t side) {
    BymRas *ras = ras_from_rgba(rgba, side);
    if (!ras) return NULL;
    HSTRING cls = NULL;
    HSTRING_HEADER hdr;
    const wchar_t *name = L"Windows.Storage.Streams.RandomAccessStreamReference";
    BymRasRef *ref = NULL;
    BymRasRefStatics *statics = NULL;
    if (SUCCEEDED(WindowsCreateStringReference(name, (UINT32)wcslen(name), &hdr, &cls))
        && SUCCEEDED(RoGetActivationFactory(cls, &BYM_IID_IRandomAccessStreamRefStatics, (void **)&statics))
        && statics) {
        statics->lpVtbl->CreateFromStream(statics, ras, &ref);
        statics->lpVtbl->Release(statics);
    }
    ras->lpVtbl->Release(ras);
    return ref;
}

int32_t bym_now_open(int32_t wake_fd) {
    (void)wake_fd;
    bym_now_close();
    HRESULT hr = RoInitialize(RO_INIT_SINGLETHREADED);
    if (SUCCEEDED(hr)) g_now.ro_init = 1;
    AcquireSRWLockExclusive(&g_now.lock);
    g_now.open = 1;
    g_now.count = 0;
    g_now.allows = 0;
    ReleaseSRWLockExclusive(&g_now.lock);
    return 1;
}

static void detach_smtc_handlers(void) {
    if (g_now.smtc2 && g_now.has_seek_token) {
        g_now.smtc2->lpVtbl->remove_PlaybackPositionChangeRequested(g_now.smtc2, g_now.seek_token);
        g_now.has_seek_token = 0;
    }
    if (g_now.smtc && g_now.has_token) {
        g_now.smtc->lpVtbl->remove_ButtonPressed(g_now.smtc, g_now.btn_token);
        g_now.has_token = 0;
    }
}

static void release_smtc_callbacks(void) {
    if (g_seek_cb) {
        g_seek_cb->iface.lpVtbl->Release(&g_seek_cb->iface);
        g_seek_cb = NULL;
    }
    if (g_btn_cb) {
        g_btn_cb->iface.lpVtbl->Release(&g_btn_cb->iface);
        g_btn_cb = NULL;
    }
    if (g_now.thumb) {
        g_now.thumb->lpVtbl->Release(g_now.thumb);
        g_now.thumb = NULL;
    }
}

static void release_smtc_core(void) {
    if (g_now.smtc2) {
        g_now.smtc2->lpVtbl->Release(g_now.smtc2);
        g_now.smtc2 = NULL;
    }
    if (g_now.updater) {
        g_now.updater->lpVtbl->Release(g_now.updater);
        g_now.updater = NULL;
    }
    if (g_now.smtc) {
        g_now.smtc->lpVtbl->put_IsEnabled(g_now.smtc, 0);
        g_now.smtc->lpVtbl->Release(g_now.smtc);
        g_now.smtc = NULL;
    }
}

void bym_now_close(void) {
    AcquireSRWLockExclusive(&g_now.lock);
    g_now.open = 0;
    g_now.count = 0;
    g_now.allows = 0;
    ReleaseSRWLockExclusive(&g_now.lock);
    detach_smtc_handlers();
    release_smtc_callbacks();
    release_smtc_core();
    if (g_now.ro_init) {
        RoUninitialize();
        g_now.ro_init = 0;
    }
}

static void set_album_title(BymMusicProps *mp, const uint8_t *album, size_t album_len) {
    BymMusicProps2 *mp2 = NULL;
    if (FAILED(mp->lpVtbl->QueryInterface(mp, &BYM_IID_IMusicProps2, (void **)&mp2)) || !mp2) return;
    HSTRING hb = hstring_from_utf8(album, album_len);
    if (hb) {
        mp2->lpVtbl->put_AlbumTitle(mp2, hb);
        WindowsDeleteString(hb);
    }
    mp2->lpVtbl->Release(mp2);
}

static void update_music_metadata(const uint8_t *title, size_t title_len, const uint8_t *artist, size_t artist_len,
                                  const uint8_t *album, size_t album_len) {
    g_now.updater->lpVtbl->put_Type(g_now.updater, MediaPlaybackType_Music);
    BymMusicProps *mp = NULL;
    if (SUCCEEDED(g_now.updater->lpVtbl->get_MusicProperties(g_now.updater, &mp)) && mp) {
        HSTRING ht = hstring_from_utf8(title, title_len);
        if (ht) { mp->lpVtbl->put_Title(mp, ht); WindowsDeleteString(ht); }
        HSTRING ha = hstring_from_utf8(artist, artist_len);
        if (ha) { mp->lpVtbl->put_Artist(mp, ha); WindowsDeleteString(ha); }
        set_album_title(mp, album, album_len);
        mp->lpVtbl->Release(mp);
    }
    if (g_now.thumb) g_now.updater->lpVtbl->put_Thumbnail(g_now.updater, g_now.thumb);
    g_now.updater->lpVtbl->Update(g_now.updater);
}

static void show_stopped(void) {
    g_now.smtc->lpVtbl->put_PlaybackStatus(g_now.smtc, MediaPlaybackStatus_Stopped);
    if (g_now.updater) g_now.updater->lpVtbl->ClearAll(g_now.updater);
}

void bym_now_show(const uint8_t *title, size_t title_len, const uint8_t *artist, size_t artist_len,
                  const uint8_t *album, size_t album_len, const BymNowFacts *facts) {
    if (!facts) return;
    AcquireSRWLockExclusive(&g_now.lock);
    g_now.allows = facts->allows;
    ReleaseSRWLockExclusive(&g_now.lock);
    if (!ensure_smtc()) return;
    g_now.smtc->lpVtbl->put_IsNextEnabled(g_now.smtc, (facts->allows & BYM_CAN_NEXT) != 0);
    g_now.smtc->lpVtbl->put_IsPreviousEnabled(g_now.smtc, (facts->allows & BYM_CAN_PREV) != 0);
    if (facts->state == BYM_NOW_STOPPED) { show_stopped(); return; }
    enum __x_ABI_CWindows_CMedia_CMediaPlaybackStatus st =
        facts->state == BYM_NOW_PAUSED ? MediaPlaybackStatus_Paused : MediaPlaybackStatus_Playing;
    g_now.smtc->lpVtbl->put_PlaybackStatus(g_now.smtc, st);
    update_timeline(facts);
    if (g_now.updater) update_music_metadata(title, title_len, artist, artist_len, album, album_len);
}

static int valid_art_buffer(const uint8_t *rgba, size_t len, uint32_t side) {
    if (!rgba || side == 0 || side > 4096) return 0;
    return (uint64_t)side * (uint64_t)side * 4ULL <= len;
}

static void drop_thumb(void) {
    if (!g_now.thumb) return;
    g_now.thumb->lpVtbl->Release(g_now.thumb);
    g_now.thumb = NULL;
}

void bym_now_art(const uint8_t *rgba, size_t len, uint32_t side) {
    drop_thumb();
    if (!ensure_smtc() || !g_now.updater) return;
    if (valid_art_buffer(rgba, len, side)) g_now.thumb = make_thumb_ref(rgba, side);
    g_now.updater->lpVtbl->put_Thumbnail(g_now.updater, g_now.thumb);
    g_now.updater->lpVtbl->Update(g_now.updater);
}

int32_t bym_now_take(BymNowOrder *out) {
    if (!out) return 0;
    AcquireSRWLockExclusive(&g_now.lock);
    int32_t any = g_now.count > 0;
    if (any) {
        *out = g_now.orders[0];
        memmove(g_now.orders, g_now.orders + 1, --g_now.count * sizeof(BymNowOrder));
    }
    ReleaseSRWLockExclusive(&g_now.lock);
    return any;
}

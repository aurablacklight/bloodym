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
#include <roapi.h>
#include <winstring.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.media.h>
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
static const IID BYM_IID_IMusicProps2 = {
    0x00368462, 0x97d3, 0x44b9, { 0xb0, 0x0f, 0x00, 0x8a, 0xfc, 0xef, 0xaf, 0x18 }
};
static const IID BYM_IID_IButtonHandler = {
    0x0557e996, 0x7b23, 0x5bae, { 0xaa, 0x81, 0xea, 0x0d, 0x67, 0x11, 0x43, 0xa4 }
};
static const IID BYM_IID_IAgileObject = {
    0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 }
};

typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls BymSmtc;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsDisplayUpdater BymUpdater;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties BymMusicProps;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties2 BymMusicProps2;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsButtonPressedEventArgs BymBtnArgs;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs BymBtnHandler;

static struct {
    SRWLOCK lock;
    BymNowOrder orders[ORDERS_KEPT];
    uint32_t count;
    uint32_t allows;
    int32_t open;
    BymSmtc *smtc;
    BymUpdater *updater;
    EventRegistrationToken btn_token;
    int32_t has_token;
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

static HRESULT STDMETHODCALLTYPE btn_invoke(BymBtnHandler *self, BymSmtc *sender, BymBtnArgs *args) {
    (void)self;
    (void)sender;
    if (!args) return S_OK;
    enum __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton btn;
    if (FAILED(args->lpVtbl->get_Button(args, &btn))) return S_OK;
    switch (btn) {
        case SystemMediaTransportControlsButton_Play:
            push_order(BYM_ORDER_PLAY, BYM_CAN_PLAY, 0);
            break;
        case SystemMediaTransportControlsButton_Pause:
            push_order(BYM_ORDER_PAUSE, BYM_CAN_PLAY, 0);
            break;
        case SystemMediaTransportControlsButton_Next:
            push_order(BYM_ORDER_NEXT, BYM_CAN_NEXT, 0);
            break;
        case SystemMediaTransportControlsButton_Previous:
            push_order(BYM_ORDER_PREV, BYM_CAN_PREV, 0);
            break;
        default:
            break;
    }
    return S_OK;
}

static struct __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgsVtbl g_btn_vtbl = {
    btn_qi,
    btn_addref,
    btn_release,
    btn_invoke
};

static BtnCallback *g_btn_cb = NULL;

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

static int ensure_smtc(void) {
    if (g_now.smtc) return 1;
    HWND hwnd = find_own_hwnd();
    if (!hwnd) return 0;
    HSTRING cls = NULL;
    HSTRING_HEADER hdr;
    const wchar_t *name = L"Windows.Media.SystemMediaTransportControls";
    if (FAILED(WindowsCreateStringReference(name, (UINT32)wcslen(name), &hdr, &cls))) return 0;
    ISystemMediaTransportControlsInterop *interop = NULL;
    HRESULT hr = RoGetActivationFactory(cls, &BYM_IID_ISmtcInterop, (void **)&interop);
    if (FAILED(hr) || !interop) return 0;
    hr = ISystemMediaTransportControlsInterop_GetForWindow(interop, hwnd, &BYM_IID_ISmtc, (void **)&g_now.smtc);
    ISystemMediaTransportControlsInterop_Release(interop);
    if (FAILED(hr) || !g_now.smtc) return 0;
    g_now.smtc->lpVtbl->get_DisplayUpdater(g_now.smtc, &g_now.updater);
    g_now.smtc->lpVtbl->put_IsEnabled(g_now.smtc, 1);
    g_now.smtc->lpVtbl->put_IsPlayEnabled(g_now.smtc, 1);
    g_now.smtc->lpVtbl->put_IsPauseEnabled(g_now.smtc, 1);
    g_btn_cb = (BtnCallback *)calloc(1, sizeof(BtnCallback));
    if (g_btn_cb) {
        g_btn_cb->iface.lpVtbl = &g_btn_vtbl;
        atomic_init(&g_btn_cb->refs, 1);
        if (SUCCEEDED(g_now.smtc->lpVtbl->add_ButtonPressed(g_now.smtc, &g_btn_cb->iface, &g_now.btn_token))) {
            g_now.has_token = 1;
        }
    }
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

void bym_now_close(void) {
    AcquireSRWLockExclusive(&g_now.lock);
    g_now.open = 0;
    g_now.count = 0;
    g_now.allows = 0;
    ReleaseSRWLockExclusive(&g_now.lock);
    if (g_now.smtc) {
        if (g_now.has_token) {
            g_now.smtc->lpVtbl->remove_ButtonPressed(g_now.smtc, g_now.btn_token);
            g_now.has_token = 0;
        }
        g_now.smtc->lpVtbl->put_IsEnabled(g_now.smtc, 0);
    }
    if (g_btn_cb) {
        g_btn_cb->iface.lpVtbl->Release(&g_btn_cb->iface);
        g_btn_cb = NULL;
    }
    if (g_now.updater) {
        g_now.updater->lpVtbl->Release(g_now.updater);
        g_now.updater = NULL;
    }
    if (g_now.smtc) {
        g_now.smtc->lpVtbl->Release(g_now.smtc);
        g_now.smtc = NULL;
    }
    if (g_now.ro_init) {
        RoUninitialize();
        g_now.ro_init = 0;
    }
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
    if (facts->state == BYM_NOW_STOPPED) {
        g_now.smtc->lpVtbl->put_PlaybackStatus(g_now.smtc, MediaPlaybackStatus_Stopped);
        if (g_now.updater) g_now.updater->lpVtbl->ClearAll(g_now.updater);
        return;
    }
    enum __x_ABI_CWindows_CMedia_CMediaPlaybackStatus st =
        facts->state == BYM_NOW_PAUSED ? MediaPlaybackStatus_Paused : MediaPlaybackStatus_Playing;
    g_now.smtc->lpVtbl->put_PlaybackStatus(g_now.smtc, st);
    if (!g_now.updater) return;
    g_now.updater->lpVtbl->put_Type(g_now.updater, MediaPlaybackType_Music);
    BymMusicProps *mp = NULL;
    if (SUCCEEDED(g_now.updater->lpVtbl->get_MusicProperties(g_now.updater, &mp)) && mp) {
        HSTRING ht = hstring_from_utf8(title, title_len);
        HSTRING ha = hstring_from_utf8(artist, artist_len);
        if (ht) {
            mp->lpVtbl->put_Title(mp, ht);
            WindowsDeleteString(ht);
        }
        if (ha) {
            mp->lpVtbl->put_Artist(mp, ha);
            WindowsDeleteString(ha);
        }
        BymMusicProps2 *mp2 = NULL;
        if (SUCCEEDED(mp->lpVtbl->QueryInterface(mp, &BYM_IID_IMusicProps2, (void **)&mp2)) && mp2) {
            HSTRING hb = hstring_from_utf8(album, album_len);
            if (hb) {
                mp2->lpVtbl->put_AlbumTitle(mp2, hb);
                WindowsDeleteString(hb);
            }
            mp2->lpVtbl->Release(mp2);
        }
        mp->lpVtbl->Release(mp);
    }
    g_now.updater->lpVtbl->Update(g_now.updater);
}

void bym_now_art(const uint8_t *rgba, size_t len, uint32_t side) {
    (void)rgba;
    (void)len;
    (void)side;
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

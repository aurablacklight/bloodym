#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include "sink.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define BYM_FRAME_BYTES 8u
#define BYM_BUFFER_REFTIME 1000000
#define BYM_WAIT_MS 50u
#define BYM_STALL_WAITS 80
#define BYM_DRAIN_WAITS 200
#define BYM_DRAIN_STEP_MS 10u

static const CLSID BYM_CLSID_MMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E }
};
static const IID BYM_IID_IMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 }
};
static const IID BYM_IID_IMMNotificationClient = {
    0x7991EEC9, 0x7E89, 0x4D85, { 0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0 }
};
static const IID BYM_IID_IAudioClient = {
    0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 }
};
static const IID BYM_IID_IAudioRenderClient = {
    0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 }
};
static const IID BYM_IID_IAudioClock = {
    0xCD63314F, 0x3FBA, 0x4A1B, { 0x81, 0x2C, 0xEF, 0x96, 0x35, 0x87, 0x28, 0xE7 }
};
static const GUID BYM_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT = {
    0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 }
};

typedef struct BymNotify {
    IMMNotificationClient iface;
    atomic_int refs;
    atomic_int *changed;
    HANDLE wake_event;
} BymNotify;

static HRESULT STDMETHODCALLTYPE notify_qi(IMMNotificationClient *self, REFIID riid, void **out) {
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &BYM_IID_IMMNotificationClient)) {
        *out = self;
        IMMNotificationClient_AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE notify_addref(IMMNotificationClient *self) {
    BymNotify *n = (BymNotify *)self;
    return (ULONG)atomic_fetch_add(&n->refs, 1) + 1;
}

static ULONG STDMETHODCALLTYPE notify_release(IMMNotificationClient *self) {
    BymNotify *n = (BymNotify *)self;
    int32_t left = atomic_fetch_sub(&n->refs, 1) - 1;
    if (left == 0) free(n);
    return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE notify_state(IMMNotificationClient *self, LPCWSTR id, DWORD state) {
    (void)self;
    (void)id;
    (void)state;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE notify_added(IMMNotificationClient *self, LPCWSTR id) {
    (void)self;
    (void)id;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE notify_removed(IMMNotificationClient *self, LPCWSTR id) {
    (void)self;
    (void)id;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE notify_default_changed(IMMNotificationClient *self, EDataFlow flow, ERole role, LPCWSTR id) {
    (void)id;
    if (flow == eRender && role == eConsole) {
        BymNotify *n = (BymNotify *)self;
        atomic_store(n->changed, 1);
        if (n->wake_event) SetEvent(n->wake_event);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE notify_prop(IMMNotificationClient *self, LPCWSTR id, const PROPERTYKEY key) {
    (void)self;
    (void)id;
    (void)key;
    return S_OK;
}

static IMMNotificationClientVtbl g_notify_vtbl = {
    notify_qi,
    notify_addref,
    notify_release,
    notify_state,
    notify_added,
    notify_removed,
    notify_default_changed,
    notify_prop
};

typedef HANDLE (WINAPI *BymAvSetMmFn)(LPCWSTR, LPDWORD);
typedef BOOL (WINAPI *BymAvRevertMmFn)(HANDLE);

struct BymSink {
    IMMDeviceEnumerator *enumerator;
    IMMDevice *device;
    IAudioClient *client;
    IAudioRenderClient *render;
    IAudioClock *clock;
    BymNotify *notify;
    HANDLE audio_event;
    HANDLE wake_event;
    HMODULE avrt_dll;
    HANDLE mmcss_task;
    BymAvRevertMmFn av_revert;
    SRWLOCK mu;
    BymStop stop;
    UINT32 buffer_frames;
    UINT64 clock_freq;
    int64_t written_frames;
    int32_t rate;
    int32_t started;
    int32_t held;
    int32_t com_init;
    atomic_int device_changed;
};

static void put_hr_err(char *buf, int32_t cap, HRESULT hr) {
    if (!buf || cap <= 0) return;
    if (SUCCEEDED(hr)) snprintf(buf, (size_t)cap, "audio output stalled");
    else snprintf(buf, (size_t)cap, "WASAPI error 0x%08lx", (unsigned long)hr);
}

static int32_t is_stopped(BymSink *s) {
    return s->stop.callback && s->stop.callback(s->stop.opaque);
}

static WAVEFORMATEXTENSIBLE pcm_format(int32_t rate) {
    WAVEFORMATEXTENSIBLE wf;
    memset(&wf, 0, sizeof(wf));
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = 2;
    wf.Format.nSamplesPerSec = (DWORD)rate;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = (WORD)BYM_FRAME_BYTES;
    wf.Format.nAvgBytesPerSec = (DWORD)rate * BYM_FRAME_BYTES;
    wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    wf.SubFormat = BYM_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return wf;
}

static void register_notify(BymSink *s) {
    BymNotify *n = (BymNotify *)calloc(1, sizeof(BymNotify));
    if (!n) return;
    n->iface.lpVtbl = &g_notify_vtbl;
    atomic_init(&n->refs, 1);
    n->changed = &s->device_changed;
    n->wake_event = s->wake_event;
    if (SUCCEEDED(IMMDeviceEnumerator_RegisterEndpointNotificationCallback(s->enumerator, &n->iface))) {
        s->notify = n;
    } else {
        free(n);
    }
}

static HRESULT init_client(BymSink *s) {
    WAVEFORMATEXTENSIBLE wf = pcm_format(s->rate);
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    HRESULT hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, flags, BYM_BUFFER_REFTIME, 0, &wf.Format, NULL);
    if (FAILED(hr)) return hr;
    hr = IAudioClient_SetEventHandle(s->client, s->audio_event);
    if (FAILED(hr)) return hr;
    hr = IAudioClient_GetBufferSize(s->client, &s->buffer_frames);
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(IAudioClient_GetService(s->client, &BYM_IID_IAudioClock, (void **)&s->clock))) {
        if (FAILED(IAudioClock_GetFrequency(s->clock, &s->clock_freq))) s->clock_freq = 0;
    }
    return IAudioClient_GetService(s->client, &BYM_IID_IAudioRenderClient, (void **)&s->render);
}

static HRESULT open_device(BymSink *s) {
    HRESULT hr = CoCreateInstance(&BYM_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &BYM_IID_IMMDeviceEnumerator, (void **)&s->enumerator);
    if (FAILED(hr)) return hr;
    register_notify(s);
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(s->enumerator, eRender, eConsole, &s->device);
    if (FAILED(hr)) return hr;
    hr = IMMDevice_Activate(s->device, &BYM_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&s->client);
    if (FAILED(hr)) return hr;
    return init_client(s);
}

static void register_mmcss(BymSink *s) {
    s->avrt_dll = LoadLibraryW(L"avrt.dll");
    if (!s->avrt_dll) return;
    BymAvSetMmFn set_fn = (BymAvSetMmFn)(void *)GetProcAddress(s->avrt_dll, "AvSetMmThreadCharacteristicsW");
    s->av_revert = (BymAvRevertMmFn)(void *)GetProcAddress(s->avrt_dll, "AvRevertMmThreadCharacteristics");
    if (set_fn) {
        DWORD task_idx = 0;
        s->mmcss_task = set_fn(L"Pro Audio", &task_idx);
    }
}

BymSink *bym_sink_open(int32_t sample_rate, BymStop stop, char *err_buf, int32_t err_cap) {
    BymSink *s = (BymSink *)calloc(1, sizeof(BymSink));
    if (!s) return NULL;
    s->rate = sample_rate;
    s->stop = stop;
    InitializeSRWLock(&s->mu);
    atomic_init(&s->device_changed, 0);
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(com_hr)) s->com_init = 1;
    s->audio_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!s->audio_event || !s->wake_event) {
        put_hr_err(err_buf, err_cap, E_OUTOFMEMORY);
        bym_sink_close(s);
        return NULL;
    }
    HRESULT hr = open_device(s);
    if (SUCCEEDED(hr)) {
        register_mmcss(s);
        return s;
    }
    put_hr_err(err_buf, err_cap, hr);
    bym_sink_close(s);
    return NULL;
}

void bym_sink_warm(void) {}

static HRESULT ensure_started(BymSink *s) {
    AcquireSRWLockExclusive(&s->mu);
    int32_t start = !s->started && !s->held;
    if (start) s->started = 1;
    ReleaseSRWLockExclusive(&s->mu);
    if (!start) return S_OK;
    HRESULT hr = IAudioClient_Start(s->client);
    if (FAILED(hr)) {
        AcquireSRWLockExclusive(&s->mu);
        s->started = 0;
        ReleaseSRWLockExclusive(&s->mu);
    }
    return hr;
}

static int32_t sink_is_held(BymSink *s) {
    AcquireSRWLockShared(&s->mu);
    int32_t held = s->held;
    ReleaseSRWLockShared(&s->mu);
    return held;
}

static int32_t probe_room(BymSink *s, UINT32 *avail, HRESULT *out_hr) {
    if (atomic_load(&s->device_changed)) {
        *out_hr = AUDCLNT_E_DEVICE_INVALIDATED;
        return -1;
    }
    UINT32 pad = 0;
    HRESULT hr = IAudioClient_GetCurrentPadding(s->client, &pad);
    if (FAILED(hr)) {
        *out_hr = hr;
        return -1;
    }
    if (s->buffer_frames <= pad) return 0;
    *avail = s->buffer_frames - pad;
    return 1;
}

static int32_t wait_for_room(BymSink *s, UINT32 *avail, HRESULT *out_hr) {
    HANDLE handles[2] = { s->audio_event, s->wake_event };
    int32_t waits = 0;
    while (!is_stopped(s)) {
        if (sink_is_held(s)) {
            WaitForSingleObject(s->wake_event, BYM_WAIT_MS);
            continue;
        }
        int32_t state = probe_room(s, avail, out_hr);
        if (state != 0) return state > 0 ? 0 : -1;
        if (++waits > BYM_STALL_WAITS) break;
        WaitForMultipleObjects(2, handles, FALSE, BYM_WAIT_MS);
    }
    *out_hr = S_OK;
    return -1;
}

static HRESULT submit_frames(BymSink *s, const uint8_t *src, UINT32 take) {
    BYTE *dst = NULL;
    HRESULT hr = IAudioRenderClient_GetBuffer(s->render, take, &dst);
    if (FAILED(hr)) return hr;
    memcpy(dst, src, (size_t)take * BYM_FRAME_BYTES);
    hr = IAudioRenderClient_ReleaseBuffer(s->render, take, 0);
    if (FAILED(hr)) return hr;
    AcquireSRWLockExclusive(&s->mu);
    s->written_frames += (int64_t)take;
    ReleaseSRWLockExclusive(&s->mu);
    return ensure_started(s);
}

static int32_t write_one_chunk(BymSink *s, const uint8_t *src, UINT32 rem, UINT32 *used, HRESULT *out_hr) {
    UINT32 avail = 0;
    if (wait_for_room(s, &avail, out_hr) < 0) return -1;
    UINT32 take = rem < avail ? rem : avail;
    *out_hr = submit_frames(s, src, take);
    if (FAILED(*out_hr)) return -1;
    *used = take;
    return 0;
}

static int32_t sink_ready(BymSink *s) {
    return s && s->client && s->render;
}

int32_t bym_sink_write(BymSink *s, const float *pcm, int32_t frames, char *err_buf, int32_t err_cap) {
    if (!sink_ready(s) || frames <= 0) return 0;
    const uint8_t *src = (const uint8_t *)pcm;
    UINT32 rem = (UINT32)frames;
    while (rem > 0) {
        UINT32 take = 0;
        HRESULT hr = S_OK;
        if (write_one_chunk(s, src, rem, &take, &hr) < 0) {
            put_hr_err(err_buf, err_cap, hr);
            return -1;
        }
        src += (size_t)take * BYM_FRAME_BYTES;
        rem -= take;
    }
    return 0;
}

static int32_t clock_latency_ms(BymSink *s, int64_t written, int64_t *out_ms) {
    if (!s->clock || s->clock_freq == 0) return 0;
    UINT64 pos = 0;
    if (FAILED(IAudioClock_GetPosition(s->clock, &pos, NULL))) return 0;
    int64_t written_ms = written * 1000 / s->rate;
    int64_t played_ms = (int64_t)(pos * 1000 / s->clock_freq);
    *out_ms = written_ms > played_ms ? written_ms - played_ms : 0;
    return 1;
}

int64_t bym_sink_latency_ms(BymSink *s) {
    if (!s || !s->client) return 0;
    AcquireSRWLockShared(&s->mu);
    int32_t started = s->started;
    int64_t written = s->written_frames;
    ReleaseSRWLockShared(&s->mu);
    if (!started) return 0;
    int64_t ms = 0;
    if (clock_latency_ms(s, written, &ms)) return ms;
    UINT32 pad = 0;
    return FAILED(IAudioClient_GetCurrentPadding(s->client, &pad)) ? 0 : (int64_t)pad * 1000 / s->rate;
}

static void toggle_client_run(IAudioClient *client, int32_t hold) {
    if (hold) IAudioClient_Stop(client);
    else IAudioClient_Start(client);
}

void bym_sink_hold(BymSink *s, int32_t on) {
    if (!s || !s->client) return;
    int32_t flag = on != 0;
    AcquireSRWLockExclusive(&s->mu);
    int32_t apply = s->held != flag && s->started;
    s->held = flag;
    ReleaseSRWLockExclusive(&s->mu);
    if (apply) toggle_client_run(s->client, flag);
    bym_sink_wake(s);
}

void bym_sink_wake(BymSink *s) {
    if (s && s->wake_event) SetEvent(s->wake_event);
}

static int32_t drain_active(BymSink *s) {
    if (is_stopped(s) || atomic_load(&s->device_changed)) return 0;
    UINT32 pad = 0;
    return SUCCEEDED(IAudioClient_GetCurrentPadding(s->client, &pad)) && pad > 0;
}

void bym_sink_drain(BymSink *s) {
    if (!s || !s->client) return;
    AcquireSRWLockShared(&s->mu);
    int32_t started = s->started;
    ReleaseSRWLockShared(&s->mu);
    if (!started) return;
    for (int32_t i = 0; i < BYM_DRAIN_WAITS && drain_active(s); i++) {
        WaitForSingleObject(s->wake_event, BYM_DRAIN_STEP_MS);
    }
    IAudioClient_Stop(s->client);
    IAudioClient_Reset(s->client);
    AcquireSRWLockExclusive(&s->mu);
    s->started = 0;
    s->held = 0;
    s->written_frames = 0;
    ReleaseSRWLockExclusive(&s->mu);
}

void bym_sink_flush(BymSink *s) {
    if (!s || !s->client) return;
    AcquireSRWLockExclusive(&s->mu);
    int32_t started = s->started;
    s->started = 0;
    s->held = 0;
    s->written_frames = 0;
    ReleaseSRWLockExclusive(&s->mu);
    if (started) IAudioClient_Stop(s->client);
    IAudioClient_Reset(s->client);
    bym_sink_wake(s);
}

static void release_audio_com(BymSink *s) {
    if (s->notify && s->enumerator) {
        IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(s->enumerator, &s->notify->iface);
        IMMNotificationClient_Release(&s->notify->iface);
    }
    if (s->client) IAudioClient_Stop(s->client);
    if (s->clock) IAudioClock_Release(s->clock);
    if (s->render) IAudioRenderClient_Release(s->render);
}

static void release_device_com(BymSink *s) {
    if (s->client) IAudioClient_Release(s->client);
    if (s->device) IMMDevice_Release(s->device);
    if (s->enumerator) IMMDeviceEnumerator_Release(s->enumerator);
}

static void release_sink_handles(BymSink *s) {
    if (s->audio_event) CloseHandle(s->audio_event);
    if (s->wake_event) CloseHandle(s->wake_event);
    if (s->mmcss_task && s->av_revert) s->av_revert(s->mmcss_task);
    if (s->avrt_dll) FreeLibrary(s->avrt_dll);
}

void bym_sink_close(BymSink *s) {
    if (!s) return;
    release_audio_com(s);
    release_device_com(s);
    release_sink_handles(s);
    if (s->com_init) CoUninitialize();
    free(s);
}

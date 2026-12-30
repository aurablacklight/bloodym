#ifndef BLOODYM_WIN_PTHREAD_H
#define BLOODYM_WIN_PTHREAD_H

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <errno.h>
#include <process.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <windows.h>

#ifndef ETIMEDOUT
#define ETIMEDOUT 138
#endif

#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif

typedef HANDLE pthread_t;
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef SRWLOCK pthread_rwlock_t;

typedef struct {
    void *(*fn)(void *);
    void *arg;
} BymWinThreadArgs;

static unsigned __stdcall bym_win_thread_trampoline(void *raw) {
    BymWinThreadArgs *a = (BymWinThreadArgs *)raw;
    void *(*fn)(void *) = a->fn;
    void *arg = a->arg;
    free(a);
    fn(arg);
    return 0;
}

static inline int pthread_create(pthread_t *th, const void *attr, void *(*fn)(void *), void *arg) {
    (void)attr;
    BymWinThreadArgs *a = (BymWinThreadArgs *)malloc(sizeof(*a));
    if (!a) return ENOMEM;
    a->fn = fn;
    a->arg = arg;
    uintptr_t h = _beginthreadex(NULL, 0, bym_win_thread_trampoline, a, 0, NULL);
    if (!h) {
        free(a);
        return EAGAIN;
    }
    *th = (HANDLE)h;
    return 0;
}

static inline int pthread_join(pthread_t th, void **ret) {
    (void)ret;
    if (!th) return 0;
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    return 0;
}

static inline int pthread_detach(pthread_t th) {
    if (th) CloseHandle(th);
    return 0;
}

static inline int pthread_mutex_init(pthread_mutex_t *m, const void *attr) {
    (void)attr;
    InitializeSRWLock(m);
    return 0;
}

static inline int pthread_mutex_destroy(pthread_mutex_t *m) {
    (void)m;
    return 0;
}

static inline int pthread_mutex_lock(pthread_mutex_t *m) {
    AcquireSRWLockExclusive(m);
    return 0;
}

static inline int pthread_mutex_unlock(pthread_mutex_t *m) {
    ReleaseSRWLockExclusive(m);
    return 0;
}

static inline int pthread_cond_init(pthread_cond_t *c, const void *attr) {
    (void)attr;
    InitializeConditionVariable(c);
    return 0;
}

static inline int pthread_cond_destroy(pthread_cond_t *c) {
    (void)c;
    return 0;
}

static inline int pthread_cond_signal(pthread_cond_t *c) {
    WakeConditionVariable(c);
    return 0;
}

static inline int pthread_cond_broadcast(pthread_cond_t *c) {
    WakeAllConditionVariable(c);
    return 0;
}

static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    SleepConditionVariableSRW(c, m, INFINITE, 0);
    return 0;
}

static inline int clock_gettime(int clk_id, struct timespec *ts) {
    (void)clk_id;
    FILETIME ft;
    ULARGE_INTEGER uli;
    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    uint64_t t100ns = uli.QuadPart - 116444736000000000ULL;
    ts->tv_sec = (time_t)(t100ns / 10000000ULL);
    ts->tv_nsec = (long)((t100ns % 10000000ULL) * 100ULL);
    return 0;
}

static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abstime) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t diff_ms = (int64_t)(abstime->tv_sec - now.tv_sec) * 1000
                    + (int64_t)(abstime->tv_nsec - now.tv_nsec) / 1000000;
    if (diff_ms <= 0) return ETIMEDOUT;
    DWORD wait_ms = diff_ms > 0x7FFFFFFF ? 0x7FFFFFFF : (DWORD)diff_ms;
    if (SleepConditionVariableSRW(c, m, wait_ms, 0)) return 0;
    return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
}

static inline int pthread_rwlock_init(pthread_rwlock_t *rw, const void *attr) {
    (void)attr;
    InitializeSRWLock(rw);
    return 0;
}

static inline int pthread_rwlock_destroy(pthread_rwlock_t *rw) {
    (void)rw;
    return 0;
}

static inline int pthread_rwlock_rdlock(pthread_rwlock_t *rw) {
    AcquireSRWLockExclusive(rw);
    return 0;
}

static inline int pthread_rwlock_wrlock(pthread_rwlock_t *rw) {
    AcquireSRWLockExclusive(rw);
    return 0;
}

static inline int pthread_rwlock_unlock(pthread_rwlock_t *rw) {
    ReleaseSRWLockExclusive(rw);
    return 0;
}

#endif

#endif

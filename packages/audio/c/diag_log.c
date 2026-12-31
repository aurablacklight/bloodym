#define _POSIX_C_SOURCE 200809L
#include "diag_log.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#define BYM_LOG_PATH_CAP 1024
#define BYM_LOG_MAX_BYTES (2u * 1024u * 1024u)
#define BYM_LOG_LINE_CAP 1024

static struct {
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
    FILE *fp;
    uint64_t bytes;
    char path[BYM_LOG_PATH_CAP];
    atomic_int enabled;
} g_log = {
#ifdef _WIN32
    SRWLOCK_INIT,
#else
    PTHREAD_MUTEX_INITIALIZER,
#endif
    NULL,
    0,
    {0},
    0
};

#ifdef _WIN32
static void log_lock(void) { AcquireSRWLockExclusive(&g_log.lock); }
static void log_unlock(void) { ReleaseSRWLockExclusive(&g_log.lock); }

static int utf8_to_wide(const char *s, wchar_t *out, int cap) {
    if (!s || !s[0]) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap);
    return n > 0 && n < cap;
}

static void make_parent_dir(const char *path) {
    wchar_t wpath[BYM_LOG_PATH_CAP];
    if (!utf8_to_wide(path, wpath, BYM_LOG_PATH_CAP)) return;
    wchar_t *slash = wcsrchr(wpath, L'\\');
    wchar_t *fslash = wcsrchr(wpath, L'/');
    if (fslash && (!slash || fslash > slash)) slash = fslash;
    if (!slash) return;
    *slash = L'\0';
    CreateDirectoryW(wpath, NULL);
}

static FILE *open_log_fp(const char *path) {
    wchar_t wpath[BYM_LOG_PATH_CAP];
    if (!utf8_to_wide(path, wpath, BYM_LOG_PATH_CAP)) return NULL;
    return _wfopen(wpath, L"ab");
}

static uint64_t current_fp_bytes(FILE *fp) {
    if (_fseeki64(fp, 0, SEEK_END) != 0) return 0;
    long long pos = _ftelli64(fp);
    return pos > 0 ? (uint64_t)pos : 0;
}

static void move_backup(const char *src, const char *dst) {
    wchar_t wsrc[BYM_LOG_PATH_CAP];
    wchar_t wdst[BYM_LOG_PATH_CAP];
    if (!utf8_to_wide(src, wsrc, BYM_LOG_PATH_CAP)) return;
    if (!utf8_to_wide(dst, wdst, BYM_LOG_PATH_CAP)) return;
    MoveFileExW(wsrc, wdst, MOVEFILE_REPLACE_EXISTING);
}

static void format_utc_stamp(char *buf, size_t cap) {
    SYSTEMTIME st;
    GetSystemTime(&st);
    snprintf(
        buf, cap, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
        (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
        (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
        (unsigned)st.wMilliseconds
    );
}
#else
static void log_lock(void) { pthread_mutex_lock(&g_log.lock); }
static void log_unlock(void) { pthread_mutex_unlock(&g_log.lock); }

static void make_parent_dir(const char *path) {
    char dir[BYM_LOG_PATH_CAP];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) return;
    *slash = '\0';
    mkdir(dir, 0700);
}

static FILE *open_log_fp(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return NULL;
    FILE *fp = fdopen(fd, "ab");
    if (!fp) close(fd);
    return fp;
}

static uint64_t current_fp_bytes(FILE *fp) {
    if (fseeko(fp, 0, SEEK_END) != 0) return 0;
    off_t pos = ftello(fp);
    return pos > 0 ? (uint64_t)pos : 0;
}

static void move_backup(const char *src, const char *dst) {
    (void)rename(src, dst);
}

static void format_utc_stamp(char *buf, size_t cap) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    snprintf(
        buf, cap, "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ",
        tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
        tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000L
    );
}
#endif

static void close_locked(void) {
    if (g_log.fp) {
        fclose(g_log.fp);
        g_log.fp = NULL;
    }
    g_log.bytes = 0;
    atomic_store(&g_log.enabled, 0);
}

static void rotate_locked(void) {
    if (g_log.fp) {
        fclose(g_log.fp);
        g_log.fp = NULL;
    }
    char bak[BYM_LOG_PATH_CAP];
    if (snprintf(bak, sizeof(bak), "%s.1", g_log.path) < (int)sizeof(bak)) {
        move_backup(g_log.path, bak);
    }
    g_log.fp = open_log_fp(g_log.path);
    g_log.bytes = 0;
    atomic_store(&g_log.enabled, g_log.fp != NULL);
}

static char clean_byte(unsigned char ch) {
    return (ch < 0x20 || ch == 0x7f) ? ' ' : (char)ch;
}

static size_t sanitize_text(const char *src, char *dst, size_t cap) {
    if (!src || cap == 0) return 0;
    size_t i = 0;
    while (src[i] && i + 1 < cap) {
        dst[i] = clean_byte((unsigned char)src[i]);
        i++;
    }
    dst[i] = '\0';
    return i;
}

static void write_locked(const char *stamp, const char *tag, const char *msg) {
    if (!g_log.fp) return;
    if (g_log.bytes >= BYM_LOG_MAX_BYTES) rotate_locked();
    if (!g_log.fp) return;
    int n = fprintf(g_log.fp, "%s [%s] %s\n", stamp, tag, msg);
    if (n > 0) g_log.bytes += (uint64_t)n;
    fflush(g_log.fp);
}

void bym_log_open(const char *path) {
    log_lock();
    close_locked();
    if (path && path[0] && strlen(path) + 3 < BYM_LOG_PATH_CAP) {
        snprintf(g_log.path, sizeof(g_log.path), "%s", path);
        make_parent_dir(g_log.path);
        g_log.fp = open_log_fp(g_log.path);
        if (g_log.fp) {
            g_log.bytes = current_fp_bytes(g_log.fp);
            atomic_store(&g_log.enabled, 1);
        }
    }
    log_unlock();
}

void bym_log_write(const char *tag, const char *msg) {
    if (!atomic_load(&g_log.enabled)) return;
    char stamp[32];
    char clean_tag[32];
    char clean_msg[BYM_LOG_LINE_CAP];
    format_utc_stamp(stamp, sizeof(stamp));
    sanitize_text(tag ? tag : "app", clean_tag, sizeof(clean_tag));
    sanitize_text(msg ? msg : "", clean_msg, sizeof(clean_msg));
    log_lock();
    write_locked(stamp, clean_tag, clean_msg);
    log_unlock();
}

void bym_log_close(void) {
    log_lock();
    close_locked();
    g_log.path[0] = '\0';
    log_unlock();
}

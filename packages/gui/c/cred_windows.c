#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincrypt.h>

static const BYTE BYM_DPAPI_ENTROPY[] = "bloodym-ytm-session-v1";

static int session_path(wchar_t *out, size_t cap) {
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    int dir_len = _snwprintf(out, cap, L"%ls\\bloodym", local);
    if (dir_len <= 0 || (size_t)dir_len >= cap) return 0;
    CreateDirectoryW(out, NULL);
    int full_len = _snwprintf(out, cap, L"%ls\\bloodym\\session.dpapi", local);
    return full_len > 0 && (size_t)full_len < cap;
}

static DWORD file_blob_size(HANDLE f) {
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 262144) return 0;
    return (DWORD)sz.QuadPart;
}

static BYTE *read_blob_file(const wchar_t *path, DWORD *out_len) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = file_blob_size(f);
    BYTE *enc = sz > 0 ? (BYTE *)malloc((size_t)sz) : NULL;
    DWORD got = 0;
    BOOL ok = enc && ReadFile(f, enc, sz, &got, NULL) && got == sz;
    CloseHandle(f);
    if (!ok) {
        free(enc);
        return NULL;
    }
    *out_len = got;
    return enc;
}

static int32_t unprotect_blob(BYTE *enc, DWORD len, uint8_t *out, int32_t cap) {
    DATA_BLOB in_blob = { len, enc };
    DATA_BLOB entropy = { (DWORD)(sizeof(BYM_DPAPI_ENTROPY) - 1), (BYTE *)BYM_DPAPI_ENTROPY };
    DATA_BLOB plain = { 0, NULL };
    if (!CryptUnprotectData(&in_blob, NULL, &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain)) return -1;
    int32_t res = -1;
    if (plain.cbData > 0 && (int64_t)plain.cbData < (int64_t)cap) {
        memcpy(out, plain.pbData, plain.cbData);
        out[plain.cbData] = '\0';
        res = (int32_t)plain.cbData;
    }
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return res;
}

int32_t bym_cred_load(uint8_t *out, int32_t cap) {
    if (!out || cap <= 1) return -1;
    wchar_t path[MAX_PATH];
    if (!session_path(path, MAX_PATH)) return -1;
    DWORD len = 0;
    BYTE *enc = read_blob_file(path, &len);
    if (!enc) return -1;
    int32_t res = unprotect_blob(enc, len, out, cap);
    free(enc);
    return res;
}

static int32_t write_blob_file(const wchar_t *tmp, const DATA_BLOB *enc) {
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD wrote = 0;
    BOOL ok = WriteFile(f, enc->pbData, enc->cbData, &wrote, NULL) && wrote == enc->cbData;
    if (ok) FlushFileBuffers(f);
    CloseHandle(f);
    return ok ? 1 : 0;
}

static int32_t save_blob_atomic(const wchar_t *path, const wchar_t *tmp, const DATA_BLOB *enc) {
    if (!write_blob_file(tmp, enc)) {
        DeleteFileW(tmp);
        return 0;
    }
    if (MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileW(tmp);
    return 0;
}

static int temp_session_path(wchar_t *path, wchar_t *tmp) {
    if (!session_path(path, MAX_PATH)) return 0;
    return _snwprintf(tmp, MAX_PATH, L"%ls.tmp.%lu", path, (unsigned long)GetCurrentProcessId()) > 0;
}

int32_t bym_cred_save(const uint8_t *data, int32_t len) {
    if (!data || len <= 0 || len > 131072) return 0;
    wchar_t path[MAX_PATH];
    wchar_t tmp[MAX_PATH];
    if (!temp_session_path(path, tmp)) return 0;
    DATA_BLOB in_blob = { (DWORD)len, (BYTE *)data };
    DATA_BLOB entropy = { (DWORD)(sizeof(BYM_DPAPI_ENTROPY) - 1), (BYTE *)BYM_DPAPI_ENTROPY };
    DATA_BLOB enc = { 0, NULL };
    if (!CryptProtectData(&in_blob, L"Bloodym YouTube Music session", &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &enc)) {
        return 0;
    }
    int32_t ok = save_blob_atomic(path, tmp, &enc);
    LocalFree(enc.pbData);
    return ok;
}

int32_t bym_cred_clear(void) {
    wchar_t path[MAX_PATH];
    if (!session_path(path, MAX_PATH)) return 0;
    if (DeleteFileW(path)) return 1;
    return GetLastError() == ERROR_FILE_NOT_FOUND ? 1 : 0;
}

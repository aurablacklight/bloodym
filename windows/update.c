#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winhttp.h>

#ifndef BLOODYM_FEED_HOST
#define BLOODYM_FEED_HOST L"api.github.com"
#endif
#ifndef BLOODYM_FEED_PATH
#define BLOODYM_FEED_PATH L"/repos/aurablacklight/bloodym/releases/latest"
#endif
#ifndef BLOODYM_RELEASE_PAGE
#define BLOODYM_RELEASE_PAGE L"https://github.com/aurablacklight/bloodym/releases/latest"
#endif
#ifndef BLOODYM_WIN_ASSET
#define BLOODYM_WIN_ASSET "Bloodym-windows-x64.zip"
#endif

static int parse_version(const char *text, uint32_t parts[4], int *count) {
    int n = 0;
    const char *p = text;
    if (*p == 'v') p++;
    while (*p && n < 4) {
        if (*p < '0' || *p > '9') return 0;
        uint32_t v = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            if (++digits > 6) return 0;
            v = v * 10 + (uint32_t)(*p - '0');
            p++;
        }
        parts[n++] = v;
        if (*p == '.') {
            p++;
            if (*p == '\0') return 0;
        } else if (*p != '\0') {
            return 0;
        }
    }
    if (n < 2 || *p != '\0') return 0;
    *count = n;
    return 1;
}

static int is_newer(const char *latest, const char *mine) {
    uint32_t a[4] = {0}, b[4] = {0};
    int na = 0, nb = 0;
    if (!parse_version(latest, a, &na) || !parse_version(mine, b, &nb)) return 0;
    int m = na > nb ? na : nb;
    for (int i = 0; i < m; i++) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return 0;
}

static int read_my_version(char *buf, size_t cap) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (!slash) return 0;
    *slash = L'\0';
    wchar_t path[MAX_PATH];
    if (_snwprintf(path, MAX_PATH, L"%ls\\version", exe) <= 0) return 0;
    FILE *f = _wfopen(path, L"rb");
    if (!f) return 0;
    size_t got = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[got] = '\0';
    while (got > 0 && (buf[got - 1] == '\r' || buf[got - 1] == '\n' || buf[got - 1] == ' ')) {
        buf[--got] = '\0';
    }
    return got > 0;
}

static char *fetch_feed(int *not_found) {
    if (not_found) *not_found = 0;
    HINTERNET ses = WinHttpOpen(L"Bloodym", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return NULL;
    WinHttpSetTimeouts(ses, 15000, 15000, 15000, 30000);
    HINTERNET con = WinHttpConnect(ses, BLOODYM_FEED_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!con) {
        WinHttpCloseHandle(ses);
        return NULL;
    }
    HINTERNET req = WinHttpOpenRequest(con, L"GET", BLOODYM_FEED_PATH, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    char *body = NULL;
    if (req) {
        DWORD status = 0;
        DWORD status_sz = sizeof(status);
        if (WinHttpAddRequestHeaders(req, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD)
            && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
            && WinHttpReceiveResponse(req, NULL)
            && WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX)) {
            if (status == 404) {
                if (not_found) *not_found = 1;
            } else if (status == 200) {
                size_t cap = 65536;
                size_t len = 0;
                body = (char *)malloc(cap);
                DWORD avail = 0;
                while (body && WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
                    if (len + avail + 1 > 2 * 1024 * 1024) {
                        free(body);
                        body = NULL;
                        break;
                    }
                    if (len + avail + 1 > cap) {
                        cap = (len + avail + 1) * 2;
                        char *grown = (char *)realloc(body, cap);
                        if (!grown) {
                            free(body);
                            body = NULL;
                            break;
                        }
                        body = grown;
                    }
                    DWORD got = 0;
                    if (!WinHttpReadData(req, body + len, avail, &got)) {
                        free(body);
                        body = NULL;
                        break;
                    }
                    len += got;
                }
                if (body) body[len] = '\0';
            }
        }
        WinHttpCloseHandle(req);
    }
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return body;
}

static int extract_json_str(const char *json, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    p = strchr(p + 1, '"');
    if (!p) return 0;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && *p != '\\' && i + 1 < cap) out[i++] = *p++;
    out[i] = '\0';
    return *p == '"' && i > 0;
}

static int do_check(void) {
    char mine[64] = {0};
    if (!read_my_version(mine, sizeof(mine))) return 1;
    int not_found = 0;
    char *body = fetch_feed(&not_found);
    if (!body) {
        if (!not_found) return 1;
        puts("none");
        return fflush(stdout) == 0 ? 0 : 1;
    }
    char tag[64] = {0};
    int ok = extract_json_str(body, "tag_name", tag, sizeof(tag));
    int has_asset = strstr(body, "\"" BLOODYM_WIN_ASSET "\"") != NULL;
    free(body);
    if (!ok) return 1;
    const char *ver = tag[0] == 'v' ? tag + 1 : tag;
    if (is_newer(ver, mine) && has_asset) printf("manual %s\n", ver);
    else puts("none");
    return fflush(stdout) == 0 ? 0 : 1;
}

static int do_page(void) {
    HINSTANCE rc = ShellExecuteW(NULL, L"open", BLOODYM_RELEASE_PAGE, NULL, NULL, SW_SHOWNORMAL);
    return (intptr_t)rc > 32 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "check") == 0) return do_check();
    if (argc == 2 && strcmp(argv[1], "page") == 0) return do_page();
    fputs("usage: bloodym-update check | page\n", stderr);
    return 2;
}

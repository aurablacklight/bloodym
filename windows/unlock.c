#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "quickjs.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define BYM_JS_MEM_LIMIT (512u * 1024u * 1024u)
#define BYM_JS_STACK_LIMIT (8u * 1024u * 1024u)
#define BYM_JS_TIMEOUT_MS 30000ULL
#define BYM_MAX_FILE_BYTES (16u * 1024u * 1024u)
#define BYM_MAX_OUT_BYTES 16384u
#define BYM_JOB_MEM_LIMIT (768ULL * 1024ULL * 1024ULL)

static const char *kShim =
    "function require(name) { return (lib.lib ?? lib)[name]; }\n"
    "if (typeof structuredClone !== 'function') { globalThis.structuredClone = x => JSON.parse(JSON.stringify(x)); }\n";

static const char *kPrepare =
    "(function(){ const r = jsc.default({type:'player', player:given[0], requests:[], output_preprocessed:true}); return r && typeof r.preprocessed_player === 'string' ? r.preprocessed_player : null; })()";

static const char *kUnlock =
    "(function(){ const solver = {}; Function('_result', given[0])(solver);"
    " const a = solver.sig(given[1]); const b = solver.n(given[2]);"
    " return (a && b && typeof a === 'string' && typeof b === 'string') ? (a + '\\n' + b) : null; })()";

static int on_interrupt(JSContext *ctx, void *opaque) {
    (void)ctx;
    ULONGLONG deadline = *(ULONGLONG *)opaque;
    return GetTickCount64() >= deadline ? 1 : 0;
}

static char *read_file_utf8(const wchar_t *path, size_t *out_len) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || (uint64_t)sz.QuadPart > BYM_MAX_FILE_BYTES) {
        CloseHandle(f);
        return NULL;
    }
    size_t len = (size_t)sz.QuadPart;
    char *buf = (char *)malloc(len + 1);
    if (!buf) {
        CloseHandle(f);
        return NULL;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(f, buf, (DWORD)len, &got, NULL) && got == (DWORD)len;
    CloseHandle(f);
    if (!ok) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

static int write_file_atomic(const wchar_t *path, const char *data, size_t len) {
    wchar_t tmp[MAX_PATH];
    if (_snwprintf(tmp, MAX_PATH, L"%ls.tmp.%lu", path, (unsigned long)GetCurrentProcessId()) <= 0) return 0;
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD wrote = 0;
    BOOL ok = WriteFile(f, data, (DWORD)len, &wrote, NULL) && wrote == (DWORD)len;
    if (ok) FlushFileBuffers(f);
    CloseHandle(f);
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(tmp);
    return ok ? 1 : 0;
}

static wchar_t *to_wide(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
    return w;
}

static char *read_solver_part(const wchar_t *name) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return NULL;
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (!slash) return NULL;
    *slash = L'\0';
    const wchar_t *bases[3] = { L"%ls\\assets\\solver\\%ls", L"%ls\\..\\assets\\solver\\%ls", L"assets\\solver\\%ls" };
    for (int i = 0; i < 3; i++) {
        wchar_t p[MAX_PATH];
        int rc = i < 2 ? _snwprintf(p, MAX_PATH, bases[i], exe, name) : _snwprintf(p, MAX_PATH, bases[i], name);
        if (rc <= 0 || rc >= MAX_PATH) continue;
        char *text = read_file_utf8(p, NULL);
        if (text) return text;
    }
    return NULL;
}

static char *run_js(const char **parts, int nparts, const char **given, int ngiven) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return NULL;
    JS_SetMemoryLimit(rt, BYM_JS_MEM_LIMIT);
    JS_SetMaxStackSize(rt, BYM_JS_STACK_LIMIT);
    ULONGLONG deadline = GetTickCount64() + BYM_JS_TIMEOUT_MS;
    JS_SetInterruptHandler(rt, on_interrupt, &deadline);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return NULL;
    }
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < ngiven; i++) {
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewString(ctx, given[i]));
    }
    JS_SetPropertyStr(ctx, global, "given", arr);
    JS_FreeValue(ctx, global);

    JSValue val = JS_UNDEFINED;
    for (int i = 0; i < nparts; i++) {
        JS_FreeValue(ctx, val);
        val = JS_Eval(ctx, parts[i], strlen(parts[i]), "<solver>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(val)) {
            JS_FreeValue(ctx, val);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            return NULL;
        }
    }
    char *result = NULL;
    if (JS_IsString(val)) {
        const char *s = JS_ToCString(ctx, val);
        if (s) {
            result = _strdup(s);
            JS_FreeCString(ctx, s);
        }
    }
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return result;
}

static int do_prepare(const char *raw_path, const char *out_path) {
    wchar_t *wraw = to_wide(raw_path);
    wchar_t *wout = to_wide(out_path);
    if (!wraw || !wout) {
        free(wraw);
        free(wout);
        return 1;
    }
    char *player = read_file_utf8(wraw, NULL);
    char *lib = read_solver_part(L"lib.min.js");
    char *core = read_solver_part(L"core.min.js");
    int rc = 1;
    if (player && lib && core) {
        const char *parts[4] = { lib, kShim, core, kPrepare };
        const char *given[1] = { player };
        char *ready = run_js(parts, 4, given, 1);
        if (ready) {
            rc = write_file_atomic(wout, ready, strlen(ready)) ? 0 : 1;
            free(ready);
        }
    }
    free(core);
    free(lib);
    free(player);
    free(wraw);
    free(wout);
    return rc;
}

static int do_unlock(const char *script_path, const char *sig, const char *pace) {
    wchar_t *wscript = to_wide(script_path);
    if (!wscript) return 1;
    char *script = read_file_utf8(wscript, NULL);
    free(wscript);
    if (!script) return 1;
    const char *parts[1] = { kUnlock };
    const char *given[3] = { script, sig, pace };
    char *out = run_js(parts, 1, given, 3);
    free(script);
    if (!out) return 1;
    if (strlen(out) > BYM_MAX_OUT_BYTES) {
        free(out);
        return 1;
    }
    puts(out);
    free(out);
    return fflush(stdout) == 0 ? 0 : 1;
}

static void apply_job_limits(void) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job) return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    memset(&info, 0, sizeof(info));
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    info.ProcessMemoryLimit = (SIZE_T)BYM_JOB_MEM_LIMIT;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))
        || !AssignProcessToJobObject(job, GetCurrentProcess())) {
        CloseHandle(job);
    }
}

int main(int argc, char **argv) {
    apply_job_limits();
    if (argc == 4 && strcmp(argv[1], "prepare") == 0) return do_prepare(argv[2], argv[3]);
    if (argc == 5 && strcmp(argv[1], "unlock") == 0) return do_unlock(argv[2], argv[3], argv[4]);
    fputs("usage: bloodym-unlock prepare PLAYER OUT | unlock SCRIPT SIGNATURE PACE\n", stderr);
    return 2;
}

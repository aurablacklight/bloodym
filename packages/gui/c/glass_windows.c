#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <dwmapi.h>
#include <stdint.h>
#include <windows.h>

extern void blood_win_wake_ui(void);

typedef struct {
    DWORD pid;
    HWND hwnd;
} FindWin;

static BOOL CALLBACK match_own_window(HWND hwnd, LPARAM lparam) {
    FindWin *f = (FindWin *)lparam;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != f->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;
    f->hwnd = hwnd;
    return FALSE;
}

static HWND find_main_window(void) {
    FindWin f = { GetCurrentProcessId(), NULL };
    EnumWindows(match_own_window, (LPARAM)&f);
    return f.hwnd;
}

static HWND g_settled_hwnd = NULL;

static void apply_window_icon(HWND hwnd) {
    HMODULE mod = GetModuleHandleW(NULL);
    HICON icon_lg = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    HICON icon_sm = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (icon_lg) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon_lg);
        SetClassLongPtrW(hwnd, GCLP_HICON, (LONG_PTR)icon_lg);
    }
    if (icon_sm) {
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon_sm);
        SetClassLongPtrW(hwnd, GCLP_HICONSM, (LONG_PTR)icon_sm);
    }
}

void bym_glass_settle(void) {
    HWND hwnd = find_main_window();
    if (!hwnd || hwnd == g_settled_hwnd) return;
    g_settled_hwnd = hwnd;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    apply_window_icon(hwnd);
}

void bym_glass_keep_title_bar(void) {
    DWORD pids[2];
    if (GetConsoleProcessList(pids, 2) == 1) {
        FreeConsole();
    }
}

int bym_glass_seen(void) {
    HWND hwnd = find_main_window();
    if (!hwnd) return 1;
    return !IsIconic(hwnd) ? 1 : 0;
}

void bym_glass_wake(void) {
    blood_win_wake_ui();
}

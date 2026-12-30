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

void bym_glass_settle(void) {
    HWND hwnd = find_main_window();
    if (!hwnd) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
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

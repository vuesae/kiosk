/* KioskProject: three claude.ai windows side by side, one account each.
   Uses the installed Edge or Chrome with a separate profile per window.
   x86_64-w64-mingw32-gcc -O2 -s -municode -mwindows kiosk.c -o KioskProject.exe */
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <wchar.h>

#define PANES 3
#define MAXW 512

static HWND seen[MAXW];
static int nseen;
static wchar_t browser[MAX_PATH];
static HWND found;

static int find_browser(void)
{
    static const wchar_t *roots[] = { L"ProgramFiles(x86)", L"ProgramFiles", L"LOCALAPPDATA" };
    static const wchar_t *exes[] = {
        L"Microsoft\\Edge\\Application\\msedge.exe",
        L"Google\\Chrome\\Application\\chrome.exe" };
    for (int e = 0; e < 2; e++)
        for (int r = 0; r < 3; r++) {
            wchar_t root[MAX_PATH];
            DWORD n = GetEnvironmentVariableW(roots[r], root, MAX_PATH);
            if (!n || n >= MAX_PATH) continue;
            _snwprintf(browser, MAX_PATH - 1, L"%ls\\%ls", root, exes[e]);
            if (GetFileAttributesW(browser) != INVALID_FILE_ATTRIBUTES) return 1;
        }
    return 0;
}

static int is_browser_window(HWND w)
{
    wchar_t cls[64], path[MAX_PATH];
    if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return 0;
    if (!GetClassNameW(w, cls, 64) || wcscmp(cls, L"Chrome_WidgetWin_1")) return 0;
    if (!GetWindowTextLengthW(w)) return 0;
    DWORD pid = 0, len = MAX_PATH;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return 0;
    int ok = QueryFullProcessImageNameW(p, 0, path, &len) && !_wcsicmp(path, browser);
    CloseHandle(p);
    return ok;
}

static BOOL CALLBACK remember(HWND w, LPARAM l)
{
    (void)l;
    if (nseen < MAXW && is_browser_window(w)) seen[nseen++] = w;
    return TRUE;
}

static BOOL CALLBACK find_new(HWND w, LPARAM l)
{
    (void)l;
    if (!is_browser_window(w)) return TRUE;
    for (int i = 0; i < nseen; i++)
        if (seen[i] == w) return TRUE;
    found = w;
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE h, HINSTANCE prev, PWSTR args, int show)
{
    (void)h; (void)prev; (void)args; (void)show;
    SetProcessDPIAware();

    wchar_t data[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", data, MAX_PATH);
    if (!n || n >= MAX_PATH || !find_browser()) {
        MessageBoxW(NULL, L"Microsoft Edge or Google Chrome is required.", L"KioskProject", MB_ICONERROR);
        return 1;
    }

    RECT a;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &a, 0);
    int width = (a.right - a.left) / PANES, height = a.bottom - a.top;

    for (int i = 0; i < PANES; i++) {
        int x = a.left + i * width;
        wchar_t cmd[2048];
        _snwprintf(cmd, 2047,
            L"\"%ls\" --user-data-dir=\"%ls\\KioskProject\\profiles\\%d\" "
            L"--app=https://claude.ai/ --no-first-run --no-default-browser-check "
            L"--window-position=%d,%d --window-size=%d,%d",
            browser, data, i + 1, x, (int)a.top, width, height);
        cmd[2047] = 0;

        nseen = 0;
        found = NULL;
        EnumWindows(remember, 0);

        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        if (!CreateProcessW(browser, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            MessageBoxW(NULL, L"Could not start the browser.", L"KioskProject", MB_ICONERROR);
            return 1;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        for (int t = 0; t < 100 && !found; t++) {
            Sleep(150);
            EnumWindows(find_new, 0);
        }
        if (found) {
            ShowWindow(found, SW_RESTORE);
            SetWindowPos(found, NULL, x, a.top, width, height, SWP_NOZORDER);
        }
    }
    return 0;
}

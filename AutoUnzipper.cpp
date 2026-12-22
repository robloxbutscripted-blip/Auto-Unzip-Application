#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <winhttp.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#define APP_VERSION    L"1.0.0"
#define UPDATE_HOST    L"https://githubusercontent.com"
#define UPDATE_PATH    L"/robloxbutscripted-blip/Auto-Unzip-Application/main/version.json"

#define WM_APP_UPDATE  (WM_APP + 1)
#define WM_TRAY        (WM_APP + 2)
#define WM_UPD_READY   (WM_APP + 3)

#define ID_CHOOSE      101
#define ID_PAUSE       102
#define ID_LOG         103
#define ID_AUTO        104
#define ID_OK          105
#define ID_OPEN_DEST   106
#define ID_UPD_CHECK   107
#define ID_T_SHOW      200
#define ID_T_PAUSE     201
#define ID_T_LOG       202
#define ID_T_EXIT      203
#define TIMER_HIDE     1


#define CLIENT_W   520
#define CLIENT_H   320
#define PEND_N     32
#define DONE_N     64
#define POLL_MS    1000
#define TRIM_TICKS 15
#define LOG_MAX    (256 * 1024)
#define SET_KEY    L"Software\\DownloadsUnzipper"
#define SET_VAL    L"ExtractTo"
#define RUN_KEY    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VAL    L"DownloadsUnzipper"

#define COL_BG      RGB(24, 24, 28)
#define COL_TEXT    RGB(242, 242, 247)
#define COL_MUTED   RGB(152, 152, 162)
#define COL_ACCENT  RGB(90, 200, 140)
#define COL_WARN    RGB(245, 180, 65)

static CRITICAL_SECTION g_cs;
static WCHAR g_dest[MAX_PATH];
static WCHAR g_status[512];
static WCHAR g_pick[MAX_PATH];
static int   g_extracted_total = 0;

static volatile LONG g_paused = 0;
static volatile LONG g_run    = 1;
static HANDLE g_thread = NULL;
static HANDLE g_stopEvent = NULL;
static int g_count = 0;
static UINT g_tbc = 0;
static NOTIFYICONDATAW g_nid;

static HWND g_hwnd, g_lblDest, g_lblStatus, g_lblStats, g_btnPause, g_chkAuto;
static HWND g_lblTitle, g_lblSub, g_lblWatch, g_lblTo;
static HFONT g_font, g_fontBold, g_fontBig;
static HBRUSH g_brBg;

static WCHAR g_dl[MAX_PATH];
static WCHAR g_log[MAX_PATH];
static WCHAR g_pat[MAX_PATH + 4];

static struct { WCHAR name[MAX_PATH]; LONGLONG size; unsigned int seen; } g_pend[PEND_N];
static unsigned int g_pend_n;
static unsigned int g_gen;
static WCHAR g_done[DONE_N][MAX_PATH];
static unsigned int g_done_n;

static void trim_mem(void) {
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

static void get_dest(WCHAR* out) {
    EnterCriticalSection(&g_cs);
    lstrcpyW(out, g_dest);
    LeaveCriticalSection(&g_cs);
}

static void set_dest(const WCHAR* p) {
    EnterCriticalSection(&g_cs);
    lstrcpynW(g_dest, p, MAX_PATH);
    LeaveCriticalSection(&g_cs);
}

static void set_status(const WCHAR* msg) {
    EnterCriticalSection(&g_cs);
    lstrcpynW(g_status, msg, 512);
    LeaveCriticalSection(&g_cs);
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_UPDATE, 0, 0);
}

static void tray_balloon(const WCHAR* title, const WCHAR* body, DWORD flags) {
    if (!g_nid.hWnd) return;
    g_nid.uFlags = NIF_INFO;
    lstrcpynW(g_nid.szInfoTitle, title, 64);
    lstrcpynW(g_nid.szInfo, body, 256);
    g_nid.dwInfoFlags = flags | NIIF_NOSOUND;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void tray_update_tip(void) {
    if (!g_nid.hWnd) return;
    g_nid.uFlags = NIF_TIP;
    wsprintfW(g_nid.szTip, L"AutoUnzipper (%s | %d extracted)",
              g_paused ? L"Paused" : L"Active", g_extracted_total);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void logmsg(const WCHAR* msg) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    WCHAR line[1024];
    wsprintfW(line, L"[%02d:%02d:%02d (%02d-%02d-%04d)] %s",
              st.wHour, st.wMinute, st.wSecond, st.wMonth, st.wDay, st.wYear, msg);

    HANDLE h = CreateFileW(g_log, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        if (GetFileSize(h, NULL) > LOG_MAX) {
            SetFilePointer(h, 0, NULL, FILE_BEGIN);
            SetEndOfFile(h);
        }
        SetFilePointer(h, 0, NULL, FILE_END);
        DWORD w = 0;
        WriteFile(h, line, lstrlenW(line) * sizeof(WCHAR), &w, NULL);
        WriteFile(h, L"\r\n", 4, &w, NULL);
        CloseHandle(h);
    }
    set_status(msg);
}

static void load_dest(void) {
    WCHAR val[MAX_PATH];
    DWORD cb = sizeof(val), type = 0;
    HKEY k;
    lstrcpyW(val, g_dl);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SET_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, SET_VAL, NULL, &type, (BYTE*)val, &cb) != ERROR_SUCCESS || type != REG_SZ)
            lstrcpyW(val, g_dl);
        RegCloseKey(k);
    }
    set_dest(val);
}

static void save_dest(const WCHAR* p) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, SET_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(k, SET_VAL, 0, REG_SZ, (const BYTE*)p, (DWORD)((lstrlenW(p) + 1) * sizeof(WCHAR)));
    RegCloseKey(k);
}

static int autostart_get(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    LONG r = RegQueryValueExW(k, RUN_VAL, NULL, NULL, NULL, NULL);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static void autostart_set(int on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;
    if (on) {
        WCHAR path[MAX_PATH], quoted[MAX_PATH + 4];
        GetModuleFileNameW(NULL, path, MAX_PATH);
        wsprintfW(quoted, L"\"%s\"", path);
        RegSetValueExW(k, RUN_VAL, 0, REG_SZ, (const BYTE*)quoted,
                       (DWORD)((lstrlenW(quoted) + 1) * sizeof(WCHAR)));
    } else {
        RegDeleteValueW(k, RUN_VAL);
    }
    RegCloseKey(k);
}

static int is_archive(const WCHAR* n) {
    const WCHAR* dot = NULL;
    for (const WCHAR* p = n; *p; p++) if (*p == L'.') dot = p;
    if (!dot) return 0;
    return lstrcmpiW(dot, L".zip") == 0 || lstrcmpiW(dot, L".jar") == 0 || lstrcmpiW(dot, L".jz") == 0;
}

static int is_ready(const WCHAR* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}

static int is_zip(const WCHAR* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    unsigned char sig[4] = {0};
    DWORD got = 0;
    BOOL ok = ReadFile(h, sig, 4, &got, NULL);
    CloseHandle(h);
    return ok && got == 4 && sig[0] == 'P' && sig[1] == 'K' && sig[2] == 3 && sig[3] == 4;
}

static void stem_of(const WCHAR* name, WCHAR* out) {
    lstrcpyW(out, name);
    WCHAR* dot = NULL;
    for (WCHAR* p = out; *p; p++) if (*p == L'.') dot = p;
    if (dot) *dot = 0;
}

static int is_done(const WCHAR* name) {
    unsigned int n = g_done_n < DONE_N ? g_done_n : DONE_N;
    for (unsigned int i = 0; i < n; i++)
        if (lstrcmpiW(g_done[i], name) == 0) return 1;
    return 0;
}

static void mark_done(const WCHAR* name) {
    lstrcpynW(g_done[g_done_n % DONE_N], name, MAX_PATH);
    g_done_n++;
}

static int extract(const WCHAR* archive, const WCHAR* dest) {
    SHCreateDirectoryExW(NULL, dest, NULL);
    WCHAR cmd[MAX_PATH * 3];
    wsprintfW(cmd, L"tar.exe -xf \"%s\" -C \"%s\"", archive, dest);

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {0};

    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        logmsg(L"ERROR: could not start tar.exe");
        return 0;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code == 0;
}

static void process(const WCHAR* full, const WCHAR* name) {
    WCHAR root[MAX_PATH], stem[MAX_PATH], dest[MAX_PATH * 2], msg[MAX_PATH * 3];
    get_dest(root);

    if (!is_zip(full)) {
        wsprintfW(msg, L"skipped (invalid zip): %s", name);
        logmsg(msg);
        mark_done(name);
        return;
    }

    stem_of(name, stem);
    wsprintfW(dest, L"%s\\%s", root, stem);
    for (int n = 1; GetFileAttributesW(dest) != INVALID_FILE_ATTRIBUTES; n++)
        wsprintfW(dest, L"%s\\%s (%d)", root, stem, n);

    wsprintfW(msg, L"extracting %s...", name);
    logmsg(msg);

    if (extract(full, dest)) {
        g_extracted_total++;
        tray_update_tip();
        if (DeleteFileW(full)) {
            wsprintfW(msg, L"extracted & cleaned: %s", name);
        } else {
            wsprintfW(msg, L"extracted (kept zip, err %lu): %s", GetLastError(), name);
        }
        tray_balloon(L"Archive Extracted", name, NIIF_INFO);
    } else {
        RemoveDirectoryW(dest);
        wsprintfW(msg, L"FAILED to extract: %s", name);
        tray_balloon(L"Extraction Failed", name, NIIF_ERROR);
    }
    logmsg(msg);
    mark_done(name);
}

static int find_pend(const WCHAR* name) {
    for (unsigned int i = 0; i < g_pend_n; i++)
        if (lstrcmpiW(g_pend[i].name, name) == 0) return (int)i;
    return -1;
}

static void scan(void) {
    g_gen++;
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(g_pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!is_archive(fd.cFileName) || is_done(fd.cFileName)) continue;

        LONGLONG size = ((LONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        int i = find_pend(fd.cFileName);

        if (i < 0) {
            if (g_pend_n < PEND_N) {
                lstrcpyW(g_pend[g_pend_n].name, fd.cFileName);
                g_pend[g_pend_n].size = size;
                g_pend[g_pend_n].seen = g_gen;
                g_pend_n++;
            }
            continue;
        }
        g_pend[i].seen = g_gen;
        if (g_pend[i].size != size) { g_pend[i].size = size; continue; }

        WCHAR full[MAX_PATH * 2];
        wsprintfW(full, L"%s\\%s", g_dl, fd.cFileName);
        if (!is_ready(full)) continue;

        WCHAR name[MAX_PATH];
        lstrcpyW(name, fd.cFileName);
        g_pend[i] = g_pend[--g_pend_n];
        process(full, name);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);

    unsigned int k = 0;
    for (unsigned int i = 0; i < g_pend_n; i++)
        if (g_pend[i].seen == g_gen) g_pend[k++] = g_pend[i];
    g_pend_n = k;
}

static DWORD WINAPI worker(LPVOID arg) {
    (void)arg;
    unsigned int tick = 0;
    HANDLE hChange = FindFirstChangeNotificationW(
        g_dl, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
    HANDLE handles[2] = { g_stopEvent, hChange };
    DWORD count = (hChange != INVALID_HANDLE_VALUE) ? 2 : 1;

    while (g_run) {
        if (!g_paused) scan();
        if (++tick % TRIM_TICKS == 0) trim_mem();

        DWORD waitRes = WaitForMultipleObjects(count, handles, FALSE, POLL_MS);
        if (waitRes == WAIT_OBJECT_0) break;
        if (waitRes == WAIT_OBJECT_0 + 1 && hChange != INVALID_HANDLE_VALUE) {
            FindNextChangeNotification(hChange);
            Sleep(150);
        }
    }
    if (hChange != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hChange);
    return 0;
}

static void tray_add(HWND h) {
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = h;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    lstrcpyW(g_nid.szTip, L"AutoUnzipper (Active)");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void tray_remove(void) {
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
}

static void show_window(void) {
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
}

static void toggle_pause(void) {
    InterlockedExchange(&g_paused, g_paused ? 0 : 1);
    SetWindowTextW(g_btnPause, g_paused ? L"Resume" : L"Pause");
    tray_update_tip();
    logmsg(g_paused ? L"watching paused" : L"watching resumed");
}

static void open_log(void) {
    ShellExecuteW(g_hwnd, L"open", g_log, NULL, NULL, SW_SHOW);
}

static void open_dest_folder(void) {
    WCHAR dest[MAX_PATH];
    get_dest(dest);
    ShellExecuteW(g_hwnd, L"open", dest, NULL, NULL, SW_SHOW);
}

static void show_tray_menu(void) {
    POINT pt;
    GetCursorPos(&pt);

    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_T_SHOW, L"Open AutoUnzipper");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_T_PAUSE, g_paused ? L"Resume Watching" : L"Pause Watching");
    AppendMenuW(m, MF_STRING, ID_OPEN_DEST, L"Open Output Folder");
    AppendMenuW(m, MF_STRING, ID_T_LOG, L"View Log");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_T_EXIT, L"Exit");

    SetMenuDefaultItem(m, ID_T_SHOW, FALSE);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, NULL);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static void shutdown_app(void) {
    InterlockedExchange(&g_run, 0);
    if (g_stopEvent) SetEvent(g_stopEvent);
    tray_remove();
    if (g_thread) {
        WaitForSingleObject(g_thread, 3000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = NULL;
    }
    logmsg(L"exited");
    ExitProcess(0);
}

static void choose_folder(void) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    IFileOpenDialog* pfd = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd)))) {
        DWORD dwOptions;
        if (SUCCEEDED(pfd->GetOptions(&dwOptions))) {
            pfd->SetOptions(dwOptions | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        }
        pfd->SetTitle(L"Select Destination Folder for Extracted Archives");

        if (SUCCEEDED(pfd->Show(g_hwnd))) {
            IShellItem* psi = NULL;
            if (SUCCEEDED(pfd->GetResult(&psi))) {
                PWSTR pszPath = NULL;
                if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath))) {
                    lstrcpynW(g_pick, pszPath, MAX_PATH);
                    SetWindowTextW(g_lblDest, g_pick);
                    set_status(L"unsaved changes - press Save & Hide");
                    CoTaskMemFree(pszPath);
                }
                psi->Release();
            }
        }
        pfd->Release();
    }
    CoUninitialize();
    trim_mem();
}

static HWND mk(const WCHAR* cls, const WCHAR* txt, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, g_hwnd, (HMENU)(INT_PTR)id,
                             GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

static void build_controls(void) {
    WCHAR dest[MAX_PATH];
    get_dest(dest);
    lstrcpyW(g_pick, dest);

    g_lblTitle = mk(L"STATIC", L"AutoUnzipper", 0, 22, 16, 300, 28, 0);
    SendMessageW(g_lblTitle, WM_SETFONT, (WPARAM)g_fontBig, TRUE);

    g_lblStats = mk(L"STATIC", L"Extracted: 0", SS_RIGHT, 340, 22, 158, 20, 0);
    SendMessageW(g_lblStats, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_lblSub = mk(L"STATIC", L"Instant background archive extraction (.zip, .jar, .jz)",
                  0, 22, 46, 476, 18, 0);

    g_lblWatch = mk(L"STATIC", L"WATCHING", 0, 22, 82, 95, 18, 0);
    SendMessageW(g_lblWatch, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
    mk(L"STATIC", g_dl, SS_PATHELLIPSIS | SS_NOPREFIX, 125, 82, 373, 18, 0);

    g_lblTo = mk(L"STATIC", L"EXTRACT TO", 0, 22, 110, 95, 18, 0);
    SendMessageW(g_lblTo, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
    g_lblDest = mk(L"STATIC", dest, SS_PATHELLIPSIS | SS_NOPREFIX, 125, 110, 373, 18, 0);

    mk(L"BUTTON", L"Change Folder...", BS_PUSHBUTTON | WS_TABSTOP, 22, 138, 125, 28, ID_CHOOSE);
    mk(L"BUTTON", L"Save && Hide", BS_DEFPUSHBUTTON | WS_TABSTOP, 371, 138, 127, 28, ID_OK);

    g_chkAuto = mk(L"BUTTON", L"Start automatically with Windows", BS_AUTOCHECKBOX | WS_TABSTOP, 22, 192, 260, 22, ID_AUTO);
    SendMessageW(g_chkAuto, BM_SETCHECK, autostart_get() ? BST_CHECKED : BST_UNCHECKED, 0);

    g_btnPause = mk(L"BUTTON", L"Pause", BS_PUSHBUTTON | WS_TABSTOP, 316, 188, 86, 28, ID_PAUSE);
    mk(L"BUTTON", L"View Log", BS_PUSHBUTTON | WS_TABSTOP, 410, 188, 88, 28, ID_LOG);

    g_lblStatus = mk(L"STATIC", L"\x25CF ready & watching", SS_PATHELLIPSIS | SS_NOPREFIX, 22, 284, 476, 20, 0);
    SendMessageW(g_lblStatus, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_tbc && m == g_tbc) { tray_add(h); return 0; }

    switch (m) {
    case WM_APP_UPDATE: {
        WCHAR s[512], formatted[540], stats[64];
        EnterCriticalSection(&g_cs);
        lstrcpyW(s, g_status);
        LeaveCriticalSection(&g_cs);

        wsprintfW(formatted, L"\x25CF %s", s);
        SetWindowTextW(g_lblStatus, formatted);

        wsprintfW(stats, L"Extracted: %d", g_extracted_total);
        SetWindowTextW(g_lblStats, stats);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)w;
        HWND c = (HWND)l;
        if (c == g_lblStatus) {
            SetTextColor(dc, g_paused ? COL_WARN : COL_ACCENT);
        } else if (c == g_lblStats) {
            SetTextColor(dc, COL_ACCENT);
        } else if (c == g_lblSub || c == g_lblWatch || c == g_lblTo) {
            SetTextColor(dc, COL_MUTED);
        } else {
            SetTextColor(dc, COL_TEXT);
        }
        SetBkColor(dc, COL_BG);
        return (LRESULT)g_brBg;
    }

    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)w;
        SetTextColor(dc, COL_TEXT);
        SetBkColor(dc, COL_BG);
        return (LRESULT)g_brBg;
    }

    case WM_TRAY:
        if (l == WM_LBUTTONDBLCLK || l == WM_LBUTTONUP) show_window();
        else if (l == WM_RBUTTONUP) show_tray_menu();
        return 0;

    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;

    case WM_TIMER:
        if (w == TIMER_HIDE) {
            g_count--;
            if (g_count > 0) {
                WCHAR s[64];
                wsprintfW(s, L"\x25CF saved! minimizing to tray in %d...", g_count);
                SetWindowTextW(g_lblStatus, s);
            } else {
                KillTimer(h, TIMER_HIDE);
                ShowWindow(h, SW_HIDE);
                set_status(g_paused ? L"watching paused" : L"ready & watching");
            }
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_CHOOSE:
            choose_folder();
            break;
        case ID_OPEN_DEST:
            open_dest_folder();
            break;
        case ID_OK:
            if (g_pick[0] == 0) { set_status(L"choose a folder first"); break; }
            set_dest(g_pick);
            save_dest(g_pick);
            trim_mem();
            g_count = 2;
            SetWindowTextW(g_lblStatus, L"\x25CF saved! minimizing to tray in 2...");
            SetTimer(h, TIMER_HIDE, 1000, NULL);
            break;
        case ID_PAUSE:
        case ID_T_PAUSE:
            toggle_pause();
            break;
        case ID_LOG:
        case ID_T_LOG:
            open_log();
            break;
        case ID_T_SHOW:
            show_window();
            break;
        case ID_T_EXIT:
            shutdown_app();
            break;
        case ID_AUTO: {
            int on = SendMessageW(g_chkAuto, BM_GETCHECK, 0, 0) == BST_CHECKED;
            autostart_set(on);
            set_status(on ? L"enabled Windows startup" : L"disabled Windows startup");
            break;
        }
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmdLine, int show) {
    (void)hPrev; (void)cmdLine; (void)show;

    HANDLE mtx = CreateMutexW(NULL, TRUE, L"Local\\DownloadsUnzipperSingleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND old = FindWindowW(L"UnzipperWnd", NULL);
        if (old) {
            ShowWindow(old, SW_SHOW);
            SetForegroundWindow(old);
        }
        return 0;
    }
    (void)mtx;

    InitializeCriticalSection(&g_cs);
    g_stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_brBg = CreateSolidBrush(COL_BG);

    PROCESS_POWER_THROTTLING_STATE pt = {0};
    pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pt.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt));
    SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);

    WCHAR base[MAX_PATH];
    if (!GetEnvironmentVariableW(L"USERPROFILE", base, MAX_PATH)) return 1;
    wsprintfW(g_dl, L"%s\\Downloads", base);
    wsprintfW(g_log, L"%s\\unzipper.log", base);
    wsprintfW(g_pat, L"%s\\*", g_dl);
    load_dest();

    g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                         CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_fontBold = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_fontBig = CreateFontW(-22, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                            CLEARTYPE_QUALITY, 0, L"Segoe UI");

    g_tbc = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = g_brBg;
    wc.lpszClassName = L"UnzipperWnd";
    RegisterClassW(&wc);

    RECT rc = {0, 0, CLIENT_W, CLIENT_H};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);
    g_hwnd = CreateWindowExW(0, L"UnzipperWnd", L"AutoUnzipper", style,
                             CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
                             NULL, NULL, hInst, NULL);
    if (!g_hwnd) return 1;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    build_controls();
    tray_add(g_hwnd);
    ShowWindow(g_hwnd, SW_SHOW);
    logmsg(L"ready & watching Downloads");

    g_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    shutdown_app();
    return 0;
}
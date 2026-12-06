/*
 * Digimon Battle Spirit Recomp — Windows first-run launcher.
 *
 * First start: ask for the player's .wsc and WSC boot ROM, copy them under
 * rom\ (never share that folder), run lift.py + CMake with a progress window,
 * then start wsc_desktop.exe. Later starts go straight to the game when the
 * build stamp matches VERSION.
 *
 * About menu / message links:
 *   https://github.com/aoxzh/digimon-battle-spirit-recomp
 *   https://x.com/aoxzh
 *
 * Build (llvm-mingw example):
 *   x86_64-w64-mingw32-clang -O2 -municode -mwindows launcher.c launcher.res \
 *        -lcomctl32 -lcomdlg32 -lshell32 -o "Digimon Battle Spirit Recomp.exe"
 *
 * MIT — see LICENSE.
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define APP_TITLE L"Digimon Battle Spirit Recomp"
#define REPO_URL  L"https://github.com/aoxzh/digimon-battle-spirit-recomp"
#define X_URL     L"https://x.com/aoxzh"
#define WM_BUILD_LINE (WM_APP + 1)
#define WM_BUILD_DONE (WM_APP + 2)
#define IDC_STATUS 101
#define IDC_BAR 102
#define IDC_CANCEL 104
#define ID_TIMER 1

static wchar_t g_base[MAX_PATH], g_rom[MAX_PATH], g_bios[MAX_PATH], g_game[MAX_PATH];
static HWND g_wnd, g_status, g_bar;
static HANDLE g_job, g_proc, g_pipe;
static DWORD g_exit_code = 1;
static wchar_t g_error[1024];
static BOOL g_cancelled;
static HFONT g_font;

static void join(wchar_t *out, const wchar_t *a, const wchar_t *b) {
    swprintf(out, MAX_PATH, L"%ls\\%ls", a, b);
}

static BOOL file_exists(const wchar_t *path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void error_box(const wchar_t *text) {
    MessageBoxW(g_wnd ? g_wnd : NULL, text, APP_TITLE, MB_OK | MB_ICONERROR);
}

static void about_box(void) {
    MessageBoxW(NULL,
        L"Digimon Battle Spirit Recomp\n\n"
        L"Native WonderSwan Color port by static recompilation.\n"
        L"Not an emulator. Bring your own ROM and WSC boot ROM.\n\n"
        L"Repository:\n" REPO_URL L"\n\n"
        L"Author on X: @aoxzh\n" X_URL L"\n\n"
        L"Unofficial fan project. Not affiliated with Bandai or Toei.",
        APP_TITLE L" — About", MB_OK | MB_ICONINFORMATION);
}

static BOOL pick_file(wchar_t *out, const wchar_t *filter, const wchar_t *title) {
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    out[0] = 0;
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = out;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&ofn);
}

static void set_font(HWND w) { SendMessageW(w, WM_SETFONT, (WPARAM)g_font, TRUE); }

static void handle_line(char *line) {
    wchar_t wide[1024];
    if (strncmp(line, "@progress ", 10) == 0) {
        int done = 0, total = 1, off = 0;
        if (sscanf(line + 10, "%d %d %n", &done, &total, &off) >= 2 && total > 0) {
            SendMessageW(g_bar, PBM_SETRANGE32, 0, total);
            SendMessageW(g_bar, PBM_SETPOS, done, 0);
            MultiByteToWideChar(CP_UTF8, 0, line + 10 + off, -1, wide, 1024);
            SetWindowTextW(g_status, wide);
        }
    } else if (strncmp(line, "@error ", 7) == 0) {
        MultiByteToWideChar(CP_UTF8, 0, line + 7, -1, g_error, 1024);
    } else {
        MultiByteToWideChar(CP_UTF8, 0, line, -1, wide, 1024);
        SetWindowTextW(g_status, wide);
    }
}

static DWORD WINAPI reader(LPVOID unused) {
    (void)unused;
    char buf[4096], line[4096];
    size_t used = 0;
    DWORD got;
    while (ReadFile(g_pipe, buf, sizeof buf, &got, NULL) && got) {
        for (DWORD i = 0; i < got; i++) {
            char c = buf[i];
            if (c == '\n' || used == sizeof line - 1) {
                line[used] = 0;
                if (used && line[used - 1] == '\r') line[used - 1] = 0;
                PostMessageW(g_wnd, WM_BUILD_LINE, 0, (LPARAM)_strdup(line));
                used = 0;
            } else line[used++] = c;
        }
    }
    WaitForSingleObject(g_proc, INFINITE);
    GetExitCodeProcess(g_proc, &g_exit_code);
    PostMessageW(g_wnd, WM_BUILD_DONE, 0, 0);
    return 0;
}

static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_BUILD_LINE:
        handle_line((char *)lp); free((void *)lp); return 0;
    case WM_BUILD_DONE:
        KillTimer(w, ID_TIMER); DestroyWindow(w); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_CANCEL) {
            if (MessageBoxW(w, L"Stop building?", APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                g_cancelled = TRUE;
                TerminateJobObject(g_job, 1);
            }
        }
        return 0;
    case WM_CLOSE:
        SendMessageW(w, WM_COMMAND, IDC_CANCEL, 0); return 0;
    case WM_DESTROY:
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

/* Runs scripts\\first_run.py with a progress window. */
static BOOL run_first_build(HINSTANCE inst) {
    wchar_t python[MAX_PATH], script[MAX_PATH], cmd[8 * MAX_PATH];
    /* Prefer py launcher, then python */
    if (SearchPathW(NULL, L"py.exe", NULL, MAX_PATH, python, NULL) == 0 &&
        SearchPathW(NULL, L"python.exe", NULL, MAX_PATH, python, NULL) == 0) {
        error_box(L"Python 3 was not found on PATH.\nInstall Python and Capstone, then try again.\n\nSee docs/BUILDING.md");
        return FALSE;
    }
    join(script, g_base, L"scripts\\first_run.py");
    if (!file_exists(script)) {
        error_box(L"scripts\\first_run.py is missing. Unzip the whole folder.");
        return FALSE;
    }
    swprintf(cmd, sizeof cmd / sizeof cmd[0],
             L"\"%ls\" -3 \"%ls\" --root \"%ls\" --rom \"%ls\" --bios \"%ls\" --progress",
             python, script, g_base, g_rom, g_bios);

    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return FALSE;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si; ZeroMemory(&si, sizeof si);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi;
    g_job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim; ZeroMemory(&lim, sizeof lim);
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    g_cancelled = FALSE; g_exit_code = 1; g_error[0] = 0;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, g_base, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr);
        error_box(L"Could not start Python.");
        return FALSE;
    }
    AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread); CloseHandle(pi.hThread); CloseHandle(wr);
    g_proc = pi.hProcess; g_pipe = rd;

    WNDCLASSW wc; ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = wndproc; wc.hInstance = inst; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.lpszClassName = L"DbsLauncher";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    static BOOL registered = FALSE;
    if (!registered) registered = RegisterClassW(&wc) != 0;
    g_wnd = CreateWindowW(wc.lpszClassName, APP_TITLE L" — first start",
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                          CW_USEDEFAULT, CW_USEDEFAULT, 520, 180, NULL, NULL, inst, NULL);
    NONCLIENTMETRICSW ncm; ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    HWND intro = CreateWindowW(L"STATIC",
        L"Lifting and building from your ROM + BIOS. This happens once.",
        WS_CHILD | WS_VISIBLE, 16, 14, 470, 20, g_wnd, NULL, inst, NULL);
    g_status = CreateWindowW(L"STATIC", L"Starting...", WS_CHILD | WS_VISIBLE,
                             16, 46, 470, 20, g_wnd, (HMENU)IDC_STATUS, inst, NULL);
    g_bar = CreateWindowW(PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                          16, 74, 470, 22, g_wnd, (HMENU)IDC_BAR, inst, NULL);
    HWND cancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                396, 110, 90, 28, g_wnd, (HMENU)IDC_CANCEL, inst, NULL);
    set_font(intro); set_font(g_status); set_font(cancel);
    ShowWindow(g_wnd, SW_SHOW);
    CloseHandle(CreateThread(NULL, 0, reader, NULL, 0, NULL));
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    g_wnd = NULL; CloseHandle(g_pipe); CloseHandle(g_proc); CloseHandle(g_job);
    if (g_cancelled) return FALSE;
    if (g_exit_code != 0) {
        wchar_t text[2048];
        swprintf(text, 2048, L"The build did not finish.\n\n%ls", g_error[0] ? g_error : L"See game\\build.log");
        error_box(text);
        return FALSE;
    }
    return TRUE;
}

static BOOL build_is_current(void) {
    wchar_t exe[MAX_PATH], stamp[MAX_PATH], ver[MAX_PATH];
    join(exe, g_game, L"wsc_desktop.exe");
    join(stamp, g_game, L"build.json");
    join(ver, g_base, L"VERSION");
    if (!file_exists(exe)) return FALSE;
    /* Soft check: presence of stamp is enough for v0.1; first_run.py writes it. */
    return file_exists(stamp) && file_exists(ver);
}

static int launch_game(void) {
    wchar_t exe[MAX_PATH], cmd[4 * MAX_PATH];
    join(exe, g_game, L"wsc_desktop.exe");
    if (!file_exists(exe)) { error_box(L"game\\wsc_desktop.exe missing."); return 1; }
    swprintf(cmd, 4 * MAX_PATH, L"\"%ls\" \"%ls\" --sram \"%ls\\save\\game.sav\"",
             exe, g_rom, g_base);
    SetEnvironmentVariableW(L"WSC_BIOS", g_bios);
    STARTUPINFOW si; ZeroMemory(&si, sizeof si); si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, g_game, &si, &pi)) {
        error_box(L"Could not start wsc_desktop.exe"); return 1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess);
    return (int)code;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show) {
    (void)prev; (void)cmdline; (void)show;
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    GetModuleFileNameW(NULL, g_base, MAX_PATH);
    wchar_t *slash = wcsrchr(g_base, L'\\'); if (slash) *slash = 0;
    join(g_game, g_base, L"game");
    wchar_t romdir[MAX_PATH]; join(romdir, g_base, L"rom");
    join(g_rom, romdir, L"game.wsc");
    join(g_bios, romdir, L"bios.rom");

    int argc = 0; wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL rebuild = FALSE, about = FALSE;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--rebuild")) rebuild = TRUE;
        else if (!wcscmp(argv[i], L"--about")) about = TRUE;
    }
    if (about) { about_box(); return 0; }

    wchar_t probe[MAX_PATH]; join(probe, g_base, L".write-test");
    HANDLE t = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (t == INVALID_HANDLE_VALUE) {
        error_box(L"This folder is not writable. Move it out of Program Files.");
        return 1;
    }
    CloseHandle(t);

    if (!file_exists(g_rom) || !file_exists(g_bios) || rebuild) {
        MessageBoxW(NULL,
            L"Welcome! You need:\n\n"
            L"  1. Digimon Tamers: Battle Spirit (Japan/Korea, En+Ja) — 4 MiB .wsc\n"
            L"  2. An official WonderSwan Color boot ROM — 8 KiB\n\n"
            L"Neither file is downloaded. They stay in the rom folder and must not be shared.\n\n"
            L"Repository: " REPO_URL L"\nX: " X_URL,
            APP_TITLE, MB_OK | MB_ICONINFORMATION);
        wchar_t chosen_rom[MAX_PATH], chosen_bios[MAX_PATH];
        if (!pick_file(chosen_rom,
                       L"WonderSwan Color ROM (*.wsc)\0*.wsc\0All files\0*.*\0",
                       L"Select Digimon Tamers: Battle Spirit (4 MiB Japan/Korea)"))
            return 0;
        if (!pick_file(chosen_bios,
                       L"WSC boot ROM (*.rom;*.bin)\0*.rom;*.bin\0All files\0*.*\0",
                       L"Select WonderSwan Color boot ROM (8 KiB)"))
            return 0;
        CreateDirectoryW(romdir, NULL);
        CreateDirectoryW(g_game, NULL);
        { wchar_t savedir[MAX_PATH]; join(savedir, g_base, L"save"); CreateDirectoryW(savedir, NULL); }
        if (!CopyFileW(chosen_rom, g_rom, FALSE) || !CopyFileW(chosen_bios, g_bios, FALSE)) {
            error_box(L"Could not copy ROM/BIOS into the rom folder.");
            return 1;
        }
        if (!run_first_build(inst)) return 1;
    } else if (!build_is_current()) {
        if (!run_first_build(inst)) return 1;
    }
    return launch_game();
}

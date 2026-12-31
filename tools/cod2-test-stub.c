// A stand-in for CoD2Online.exe in background tests of TwoFly's CoD2 card (tests\test-releases.cpp).
// It logs its command line and working folder to stub-args.txt next to itself, exits with the number in
// stub-exit.txt or TWOFLY_TEST_STUBEXIT (default 0) after TWOFLY_TEST_STUBSLEEP milliseconds or when the file TWOFLY_TEST_STUBHOLD is gone, and on exit 0 writes TWOFLY_TEST_STUBVERSION (e.g. 0.2.6) to
// %TWOFLY_TEST_PROFILE_ROOT%\CoD2-Online\mod-version.txt as the real launcher does on --update-only.
// TWOFLY_TEST_STUBWINDOW=1: it has a window, as a game has. TWOFLY_TEST_STUBRUN=<exe>: only for tests\\test-live.cpp, starts that one with the
// same words and "+set dedicated 1", and stops it at the end. Without that it never starts a game.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static void WriteBytes(const wchar_t* path, const void* data, DWORD len)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    WriteFile(h, data, len, &n, NULL);
    CloseHandle(h);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)inst; (void)prev; (void)cmd; (void)show;
    wchar_t dir[MAX_PATH], path[MAX_PATH], cwd[MAX_PATH];
    GetModuleFileNameW(NULL, dir, MAX_PATH);
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    GetCurrentDirectoryW(MAX_PATH, cwd);
    wsprintfW(path, L"%s\\stub-args.txt", dir);
    wchar_t log[4096];
    wsprintfW(log, L"%s\r\ncwd=%s\r\n", GetCommandLineW(), cwd);
    WriteBytes(path, log, (DWORD)(wcslen(log) * sizeof(wchar_t)));

    int code = 0;
    wchar_t run[MAX_PATH];
    HANDLE job = NULL;
    if (GetEnvironmentVariableW(L"TWOFLY_TEST_STUBWINDOW", run, 8)) CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"game", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, NULL, NULL, inst, NULL);
    if (GetEnvironmentVariableW(L"TWOFLY_TEST_STUBRUN", run, MAX_PATH)) {
        static wchar_t line[8192];
        wsprintfW(line, L"\"%s\" ", run);
        lstrcatW(line, cmd), lstrcatW(line, L" +set dedicated 1");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {0};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        job = CreateJobObjectW(NULL, NULL);
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
        STARTUPINFOW si = {sizeof si};
        PROCESS_INFORMATION pi;
        if (CreateProcessW(run, line, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) AssignProcessToJobObject(job, pi.hProcess), ResumeThread(pi.hThread);
    }
    wchar_t num[16];
    if (GetEnvironmentVariableW(L"TWOFLY_TEST_STUBSLEEP", num, 16)) Sleep((DWORD)_wtoi(num));
    wchar_t hold[MAX_PATH];
    if (GetEnvironmentVariableW(L"TWOFLY_TEST_STUBHOLD", hold, MAX_PATH))
        while (GetFileAttributesW(hold) != INVALID_FILE_ATTRIBUTES) Sleep(5);
    if (GetEnvironmentVariableW(L"TWOFLY_TEST_STUBEXIT", num, 16)) code = _wtoi(num);
    wsprintfW(path, L"%s\\stub-exit.txt", dir);
    HANDLE hf = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        char b[32] = {0};
        DWORD n = 0;
        if (ReadFile(hf, b, 31, &n, NULL)) code = atoi(b);
        CloseHandle(hf);
    }
    wchar_t ver[64], root[MAX_PATH];
    DWORD vn = GetEnvironmentVariableW(L"TWOFLY_TEST_STUBVERSION", ver, 64);
    DWORD rn = GetEnvironmentVariableW(L"TWOFLY_TEST_PROFILE_ROOT", root, MAX_PATH);
    if (vn && rn && code == 0) {
        char ascii[64] = {0};
        WideCharToMultiByte(CP_ACP, 0, ver, -1, ascii, 63, NULL, NULL);
        wchar_t d[MAX_PATH];
        wsprintfW(d, L"%s\\CoD2-Online", root);
        CreateDirectoryW(d, NULL);
        wsprintfW(path, L"%s\\mod-version.txt", d);
        WriteBytes(path, ascii, (DWORD)strlen(ascii));
    }
    return code;
}

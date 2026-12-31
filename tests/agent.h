#pragma once
// What a test asks of the window of a TwoFly that it started (app.cpp answers).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <string>

namespace tft {

constexpr UINT kAgent = WM_APP + 0x3A0;
enum Ask : WPARAM {
    kIdle = 1,  // 1: the lists are read, and nothing is being updated, deleted, moved or put in place
    kShot = 2,  // 1: the picture and the text of the tab are written (TWOFLY_SCREENSHOT); 0: a press comes first, ask again
    kRead = 3,  // 1: as kIdle, but a move, a delete or an update may go on
    kPercent = 5,  // of the move that goes on, plus 1; 0 = there is none
    kPress = 4,  // lp: new std::string, "<button>:<card, folder or id>" (app.cpp)
};
constexpr char kVersionMark[] = "TFT-VERSION:";

int ModTest(const std::string& what, const std::wstring& part = L"");  // what --mod-test does, in this process
int RunApp(HINSTANCE inst);  // TwoFly itself, in this process

DWORD ModuleFile(HMODULE m, wchar_t* buf, DWORD n);
std::string Version();
int Speed();
extern bool g_closing;
extern std::atomic<bool> g_wine;  // shim.h

}  // namespace tft

// TwoFly itself in the test program: main.cpp as it is, with a window that also answers the tests.
#include <objbase.h>
#define wWinMain TwoFlyMain
#define CoInitializeEx(a, b) CoInitializeEx(a, COINIT_MULTITHREADED)  // the other kind makes a window; this thread needs none
#include "../src/main.cpp"
#undef wWinMain
#undef CoInitializeEx
#undef RegisterClassExW
#undef CreateProcessW

#include <imm.h>

#include "agent.h"
#include "fakeparty.h"

namespace tft {
namespace {

WNDPROC g_real;
int g_presses = 0;  // on their way: posted, not done yet

bool Read() {
    return !g_rescanning && !g_scanned && !g_folderTimer && download::List() != download::ListState::Asking &&
           std::all_of(g_games.begin(), g_games.end(), [](const games::Game& g) { return g.checked; });
}

// Presses a button now, where TWOFLY_TEST_DELETE, _MOVE and _DOWNLOAD press theirs at a time of their own.
void Press(const std::string& what) {
    const size_t c = what.find(':');
    const std::string button = what.substr(0, c), rest = what.substr(c + 1);
    util::Log("test: press " + what);
    if (fake::Press(button, rest)) return;
    if (button == "change") return ChangeLocation(W(rest));
    if (button == "rest") return DoAction(Hit{{}, kLocRest, 0}, false);
    if (button == "pick") return DoAction(Hit{{}, kLocPick, 0}, false);
    if (button == "stop") return DoAction(Hit{{}, kLocCancel, 0}, false);
    for (const auto& b : {std::make_pair("get", kDlGet), std::make_pair("pause", kDlPause), std::make_pair("cancel", kDlCancel)})
        if (button == b.first) return RefreshOffers(), DoAction(Hit{{}, b.second, OfferArg(rest)}, false);
    if (button == "lobby") {  // JOIN with this row of the list
        for (const auto& r : g_view)
            if (r.name == rest) return g_selId = RowId(r), JoinSelected(), util::Log("test: status " + g_status);
        return util::Log("test: no lobby " + rest);
    }
    for (size_t i = 0; i < g_games.size(); ++i)
        if (StrStrIW(g_games[i].exe.c_str(), W(rest).c_str()))
            return DoAction(Hit{{}, button == "play" ? kPlay : button == "settings" ? kSettingsGame : button == "update" ? kUpdateGame : kDeleteGame, (int)i}, false), util::Log("test: status " + g_status);
    util::Log("test: no card for " + rest);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {  // after this answer: a button may open a question
        const auto* d = (const COPYDATASTRUCT*)lp;
        g_presses += PostMessageW(h, kAgent, kPress, (LPARAM) new std::string((const char*)d->lpData, d->cbData)) != 0;
        return 1;
    }
    if (msg == WM_DESTROY) g_closing = true;
    if (msg != kAgent) return g_real(h, msg, wp, lp);
    if (wp == kShot) {
        // This question is sent, a press is posted: it would overtake the press. Not until the queue is empty: with a game open it never is.
        if (g_presses) return 0;
        RefreshOffers();
        SaveScreenshot(Env(L"TWOFLY_SCREENSHOT"));
        if (g_readDlg) SaveScreenshot(Env(L"TWOFLY_SCREENSHOT") + L".dialog.bmp", g_readDlg);
        return 1;
    }
    if (wp == kPress) return --g_presses, Press(*std::unique_ptr<std::string>((std::string*)lp)), 1;
    if (wp == kPercent) return location::Active() ? location::Now().percent + 1 : 0;
    if (!Read()) return 0;
    if (wp == kRead) return 1;
    if (HIWORD(GetQueueStatus(QS_POSTMESSAGE))) return 0;  // what a thread has just told it comes first
    return !g_updating && !g_deleteBusy && !g_deleted && !location::Active() && g_settling.empty() && g_gameUpdating.empty() && !g_readDlg &&
           std::none_of(g_offers.begin(), g_offers.end(), [](const download::Item& i) { return i.state == download::State::Placed; });
}

}  // namespace

ATOM Register(const WNDCLASSEXW* wc) {
    WNDCLASSEXW mine = *wc;
    if (std::wstring(wc->lpszClassName) == L"TwoFlyV2") g_real = wc->lpfnWndProc, mine.lpfnWndProc = Proc;
    return ::RegisterClassExW(&mine);
}

int ModTest(const std::string& what, const std::wstring& part) { return ::ModTest(what, part); }

int RunApp(HINSTANCE inst) {
    // Windows does not let anybody change or delete a program that runs: the stand-in for TwoFly.exe is held like one.
    const std::wstring exe = Env(L"TFT_EXE");
    if (!exe.empty()) {
        HANDLE f = CreateFileW(exe.c_str(), GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr);
        if (!m || !MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0)) util::Log("test: TwoFly.exe is no program, error " + std::to_string(GetLastError()));
        if (m) CloseHandle(m);
        CloseHandle(f);
    }
    if (Env(L"TFT_SHOW").empty()) ImmDisableIME((DWORD)-1);  // one window less
    if (!Env(L"TFT_PARTY").empty()) fake::Use(util::N(Env(L"TFT_PARTY")));
    // No Steam: as if its worker runs already, and has ended by the time that TwoFly closes.
    if (Env(L"TFT_STEAM").empty()) g_steamProc = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    return TwoFlyMain(inst, nullptr, GetCommandLineW(), SW_SHOWNOACTIVATE);
}

}  // namespace tft

// The LAN PARTY tab (partyui.h). Two pages: no party (start one, or join with a code), and the party: the code and the pinned
// line on top, the open games and who is here on the left, the chat on the right.
#include "partyui.h"

#include <commctrl.h>
#include <algorithm>
#include <ctime>
#include <map>

#include "util.h"

namespace partyui {
namespace {

// The colours of main.cpp.
const COLORREF kPanel = RGB(22, 48, 44), kAccent = RGB(72, 245, 230), kGreen = RGB(31, 193, 90),
               kText = RGB(230, 245, 242), kMuted = RGB(159, 194, 188), kAmber = RGB(245, 185, 66), kDarkText = RGB(6, 38, 18),
               kLine = RGB(46, 90, 83), kEdit = RGB(10, 24, 22), kRed = RGB(255, 120, 110), kSel = RGB(36, 80, 73);

enum Field { kName, kCode, kSay, kStrip, kFields };  // the native fields, from id kFirstControl
enum class Edit { None, Pin, Name };                 // what the strip under the code edits now

struct Bar {  // a part of the tab that scrolls
    RECT view{}, track{}, thumb{};
    int pos = 0, most = 0, grab = 0;
    bool drag = false;
};
struct Button {
    std::string what, arg;
};
struct Shown {  // a message on the screen
    RECT r;
    std::string text;
};

Tools T;
Calls C;
HWND g_wnd;
HWND g_field[kFields];
party::Snapshot g_now;
std::vector<Button> g_buttons;
std::vector<Shown> g_shown;
RECT g_area{};
bool g_visible = false, g_loaded = false;
Edit g_edit = Edit::None;
Bar g_left, g_chat;  // g_chat.pos counts from the bottom
std::map<std::string, int> g_high;  // the height of a message, by its id
int g_highWidth = 0;
int g_chatHigh = 0;    // of all messages, at the last look
std::string g_selected;  // an open game, with the arrow keys
std::string g_seen;      // the id of the last message that was on the screen
std::string g_seenParty;
ULONGLONG g_copied = 0;

int S(int v) { return T.s(v); }
RECT Rc(int l, int t, int r, int b) { return RECT{l, t, r, b}; }
std::wstring W(const std::string& s) { return util::W(s); }
bool Test() {
    wchar_t v[4];
    return GetEnvironmentVariableW(L"TWOFLY_TESTMODE", v, 4) == 1 && v[0] == L'1';
}

int Text(HDC dc, const std::wstring& s, const RECT& r, HFONT f, COLORREF c, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    return T.text(dc, s, r, f, c, flags);
}
constexpr UINT kWrap = DT_LEFT | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL;  // also breaks a word that does not fit
int High(HDC dc, const std::wstring& s, int width, HFONT f) {
    RECT r = Rc(0, 0, std::max(1, width), 0);
    SelectObject(dc, f);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, kWrap | DT_CALCRECT | DT_NOPREFIX);
    return r.bottom;
}

// clip: only what is in it can be pressed.
void Press(const RECT& r, const std::string& what, const std::string& arg, const RECT* clip) {
    RECT h = r;
    if (clip && !IntersectRect(&h, &r, clip)) return;
    g_buttons.push_back({what, arg});
    T.hit(h, (int)g_buttons.size() - 1);
}
void Push(HDC dc, const RECT& r, const std::wstring& label, bool filled, bool on, const std::string& what, const std::string& arg = "",
          const RECT* clip = nullptr, HFONT f = nullptr) {
    T.round(dc, r, on && filled ? kGreen : kPanel, !on ? kLine : filled ? kGreen : kAccent, 8);
    Text(dc, label, r, f ? f : *T.button, !on ? kMuted : filled ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (on) Press(r, what, arg, clip);
}
// Returns where it ends (or begins, when it is set against the right side).
int Link(HDC dc, int x, int y, const std::wstring& t, const std::string& what, bool right = false, const std::string& arg = "", const RECT* clip = nullptr) {
    const int w = T.width(dc, t, *T.link);
    const RECT r = right ? Rc(x - w - S(2), y, x, y + S(20)) : Rc(x, y, x + w + S(2), y + S(20));
    Text(dc, t, r, *T.link, kMuted);
    Press(Rc(r.left - S(4), r.top - S(2), r.right + S(4), r.bottom + S(2)), what, arg, clip);
    return right ? r.left : r.right;
}
void Dot(HDC dc, int x, int y, int d, COLORREF c) { T.round(dc, Rc(x, y, x + d, y + d), c, c, 100); }

void Place(Bar& b, const RECT& view, int high, bool fromBottom) {
    b.view = view;
    const int seen = view.bottom - view.top;
    b.most = std::max(0, high - seen);
    b.pos = std::max(0, std::min(b.pos, b.most));
    if (!b.most) {
        SetRectEmpty(&b.track);
        SetRectEmpty(&b.thumb);
        b.drag = false;
        return;
    }
    b.track = Rc(view.right - S(10), view.top, view.right, view.bottom);
    const int thumb = std::max(S(28), (int)((long long)seen * seen / std::max(1, high)));
    const int room = std::max(0, seen - thumb), at = (int)((long long)room * b.pos / b.most);
    const int top = view.top + (fromBottom ? room - at : at);
    b.thumb = Rc(b.track.left, top, b.track.right, top + thumb);
}
void PaintBar(HDC dc, const Bar& b) {
    if (!b.most) return;
    T.round(dc, b.track, kEdit, kLine, 6);
    T.round(dc, b.thumb, kAccent, kAccent, 6);
}
void Drag(Bar& b, int y, bool fromBottom) {
    const int room = std::max(1, (int)((b.track.bottom - b.track.top) - (b.thumb.bottom - b.thumb.top)));
    const int at = std::max(0, std::min(room, y - b.grab - (int)b.track.top));
    b.pos = (int)((long long)(fromBottom ? room - at : at) * b.most / room);
}

std::wstring Get(Field f) {
    const int n = g_field[f] ? GetWindowTextLengthW(g_field[f]) : 0;
    std::wstring s(n, L'\0');
    if (n) GetWindowTextW(g_field[f], &s[0], n + 1);
    return s;
}
void Set(Field f, const std::wstring& s) {
    if (g_field[f]) SetWindowTextW(g_field[f], s.c_str());
}
void Repaint() { InvalidateRect(g_wnd, nullptr, FALSE); }

bool Off() { return g_now.state == party::State::Off || g_now.state == party::State::Connecting; }

std::wstring When(long long time) {
    const time_t t = (time_t)time, now = ::time(nullptr);
    const tm* p = localtime(&t);
    if (!p || time <= 0) return {};
    const tm then = *p;
    const tm today = *localtime(&now);
    wchar_t b[32];
    if (then.tm_yday == today.tm_yday && then.tm_year == today.tm_year) swprintf(b, 32, L"%02d:%02d", then.tm_hour, then.tm_min);
    else {
        static const wchar_t* const m[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
        swprintf(b, 32, L"%d %ls %02d:%02d", then.tm_mday, m[then.tm_mon], then.tm_hour, then.tm_min);
    }
    return b;
}

// ---- which messages were seen: kept, so that a new start does not call the whole chat new

void Seen() {
    if (!g_visible || Off() || g_chat.pos > S(20) || !C.seen()) return;
    const std::string last = g_now.messages.empty() ? "" : g_now.messages.back().id;
    static std::string kept;
    if (kept == g_now.code + last) return;
    kept = g_now.code + last;
    g_seen = last, g_seenParty = g_now.code;
    util::IniSet(L"twofly.ini", L"party", L"seen", W(g_seen));
    util::IniSet(L"twofly.ini", L"party", L"seenin", W(g_seenParty));
}

// ---- no party

struct Left {  // where the native fields of the first page are
    RECT name, code;
};
int FirstWidth(const RECT& a) { return std::min(S(480), (int)(a.right - a.left - S(28)) / 2); }
Left First(const RECT& a) {
    const int w = FirstWidth(a), l = a.left + S(20);
    Left f;
    f.name = Rc(l + S(110), a.top + S(94), a.left + w - S(20), a.top + S(122));
    f.code = Rc(l + S(110), a.top + S(262), a.left + w - S(20) - S(108), a.top + S(290));
    return f;
}

void LanRows(HDC dc, const std::vector<LanGame>& lan, int l, int r, int& y, int bottom, const RECT* clip) {
    for (const auto& g : lan) {
        if (!clip && y + S(48) > bottom) break;
        const RECT row = Rc(l, y, r, y + S(46));
        T.round(dc, row, kPanel, kLine, 8);
        const RECT b = Rc(r - S(94), y + S(8), r - S(8), y + S(38));
        Text(dc, g.title, Rc(l + S(12), y + S(4), b.left - S(8), y + S(25)), *T.button, kText);
        Text(dc, g.line, Rc(l + S(12), y + S(24), b.left - S(8), y + S(42)), *T.small_, kMuted);
        Push(dc, b, L"JOIN", false, true, "lan", std::to_string(g.arg), clip);
        y += S(52);
    }
}

void PaintFirst(HDC dc, const RECT& a) {
    const bool link = Use().isReady() == party::Ready::Yes;
    const int w = FirstWidth(a), l = a.left + S(20), r = a.left + w - S(20);
    T.round(dc, Rc(a.left, a.top, a.left + w, std::min((int)a.bottom, (int)a.top + (link ? S(356) : S(182)))), kPanel, kPanel, 10);
    int y = a.top + S(16);
    Text(dc, L"Play together", Rc(l, y, r, y + S(34)), *T.big, kText);
    y += S(38);
    if (!link) {
        Text(dc, L"A party needs the private link of your friends. Ask them for it.",
             Rc(l, y, r, y + S(60)), *T.body, kMuted, kWrap);
        Push(dc, Rc(l, y + S(60), l + S(200), y + S(102)), L"ADD LINK", true, true, "link");
    } else {
        Text(dc, L"In the same room, or everybody at home.", Rc(l, y, r, y + S(20)), *T.body, kMuted);
        const Left f = First(a);
        Text(dc, L"Your name", Rc(l, f.name.top, f.name.left, f.name.bottom), *T.body, kMuted);
        const bool busy = g_now.state == party::State::Connecting, code = Use().looksLikeCode(util::N(Get(kCode)));
        // One of the two buttons is the obvious one: JOIN as soon as there is a code.
        Push(dc, Rc(l, a.top + S(138), r, a.top + S(186)), busy ? L"One moment..." : L"START A PARTY", !code && !busy, !busy, "start", "", nullptr, *T.card);
        Text(dc, L"You get a short code for your friends.", Rc(l, a.top + S(192), r, a.top + S(212)), *T.small_, kMuted,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        T.fill(dc, Rc(l, a.top + S(236), r, a.top + S(237)), kLine);
        Text(dc, L"Got a code?", Rc(l, f.code.top, f.code.left, f.code.bottom), *T.body, kMuted);
        Push(dc, Rc(r - S(100), f.code.top - S(3), r, f.code.bottom + S(3)), L"JOIN", code, code && !busy, "join");
        const bool offline = g_now.error.empty() && !C.online();
        Text(dc, busy ? L"" : offline ? L"No internet now: a party works with everybody on this network." : Plain(g_now.error, 200),
             Rc(l, a.top + S(302), r, a.top + S(344)), *T.body, offline ? kMuted : kAmber, kWrap);
        if (busy) Link(dc, l, a.top + S(302), L"Cancel", "leave");
    }
    // The right side: what can be joined without a code.
    const int nl = a.left + w + S(28), nr = a.right;
    y = a.top + S(4);
    Text(dc, L"ON YOUR NETWORK", Rc(nl, y, nr, y + S(20)), *T.small_, kAccent);
    Link(dc, nr, y, L"Look again", "again", true);
    y += S(28);
    const int bottom = a.bottom - S(30);
    const auto lan = C.lan();
    if (link)
        for (const auto& p : g_now.nearby) {
            if (y + S(56) > bottom) break;
            const RECT row = Rc(nl, y, nr, y + S(54)), b = Rc(nr - S(94), y + S(10), nr - S(8), y + S(44));
            T.round(dc, row, kPanel, kAccent, 8);
            Text(dc, L"Party of " + Plain(p.name, party::kMaxName), Rc(nl + S(12), y + S(6), b.left - S(8), y + S(29)), *T.card, kText);
            Text(dc, p.members == 1 ? L"1 player" : std::to_wstring(p.members) + L" players", Rc(nl + S(12), y + S(30), b.left - S(8), y + S(48)), *T.small_, kMuted);
            Push(dc, b, L"JOIN", g_now.state == party::State::Off, g_now.state == party::State::Off, "nearby", p.code);
            y += S(60);
        }
    LanRows(dc, lan, nl, nr, y, bottom, nullptr);
    if ((!link || g_now.nearby.empty()) && lan.empty())
        Text(dc, L"Nothing yet. Parties and games in the same house show up here.", Rc(nl, y, nr, y + S(44)), *T.body, kMuted, kWrap);
    Link(dc, nl, a.bottom - S(22), L"Host a game without a party", "host");
}

// ---- the party

struct Page {  // where everything is; the same for Paint and for the native fields
    RECT strip, left, chat, field, edit, save, cancel;
    int note = 0;  // the line about the connection; 0 = there is none
};
std::wstring Note(COLORREF* c) {
    *c = kAmber;
    if (g_now.state == party::State::Local) return L"No internet now. Everybody on this network is still here.";
    if (g_now.state == party::State::Reconnecting) return L"Connection lost. TwoFly keeps trying: check your Wi-Fi or cable.";
    return Plain(g_now.error, 200);
}
Page Where(const RECT& a) {
    Page p;
    int y = a.top + S(44);
    COLORREF c;
    if (!Note(&c).empty()) p.note = y, y += S(24);
    HDC dc = GetDC(g_wnd);
    int strip = S(24);
    if (g_edit != Edit::None) strip = S(44);
    else if (!g_now.pinned.text.empty())
        strip = std::min(S(134), S(16) + High(dc, Plain(g_now.pinned.text), a.right - a.left - S(28) - S(150), *T.body));
    ReleaseDC(g_wnd, dc);
    p.strip = Rc(a.left, y, a.right, y + strip);
    y += strip + S(12);
    const int chatW = std::max(S(320), std::min(S(560), (int)(a.right - a.left) * 2 / 5));
    p.left = Rc(a.left, y, a.right - chatW - S(20), a.bottom);
    p.chat = Rc(a.right - chatW, y, a.right, a.bottom);
    p.field = Rc(p.chat.left + S(10), p.chat.bottom - S(40), p.chat.right - S(92), p.chat.bottom - S(12));
    p.cancel = Rc(p.strip.right - S(88), p.strip.top + S(6), p.strip.right - S(8), p.strip.top + S(38));
    p.save = Rc(p.cancel.left - S(88), p.cancel.top, p.cancel.left - S(8), p.cancel.bottom);
    p.edit = Rc(p.strip.left + S(10), p.strip.top + S(8), g_edit == Edit::Name ? std::min((int)p.save.left - S(10), (int)p.strip.left + S(260)) : p.save.left - S(10), p.strip.top + S(36));
    return p;
}

void PaintTop(HDC dc, const RECT& a, const Page& p) {
    int x = a.left;
    const std::wstring code = Plain(g_now.code, 16);
    Text(dc, L"Code", Rc(x, a.top, x + S(44), a.top + S(34)), *T.body, kMuted);
    x += S(44);
    const int w = T.width(dc, code, *T.big);
    Text(dc, code, Rc(x, a.top, x + w + S(4), a.top + S(34)), *T.big, kAccent);
    x += w + S(16);
    const bool copied = g_copied && GetTickCount64() - g_copied < 3000;
    // Alone in the party: giving the code away is the next step.
    const bool alone = std::count_if(g_now.members.begin(), g_now.members.end(), [](const party::Member& m) { return !m.me; }) == 0;
    Push(dc, Rc(x, a.top + S(1), x + S(112), a.top + S(33)), copied ? L"COPIED" : L"COPY CODE", alone, true, "copy");
    x += S(126);
    const int leave = Link(dc, a.right, a.top + S(7), L"Leave", "leave", true);
    if (alone) Text(dc, L"Send this code to your friends: they press JOIN.", Rc(x, a.top, leave - S(16), a.top + S(34)), *T.body, kMuted);
    if (p.note) {
        COLORREF c;
        const std::wstring note = Note(&c);
        Text(dc, note, Rc(a.left, p.note, a.right, p.note + S(20)), *T.body, c);
    }
    const RECT& s = p.strip;
    if (g_edit != Edit::None) {
        T.round(dc, s, kPanel, kPanel, 10);
        Push(dc, p.save, g_edit == Edit::Pin ? L"PIN" : L"SAVE", true, true, "save");
        Push(dc, p.cancel, L"Cancel", false, true, "cancel", "", nullptr, *T.body);
    } else if (g_now.pinned.text.empty()) {
        Link(dc, s.left, s.top, L"Pin something for everybody: the times, the address, what is next", "pin");
    } else {
        T.round(dc, s, kPanel, kPanel, 10);
        T.fill(dc, Rc(s.left, s.top + S(6), s.left + S(4), s.bottom - S(6)), kAccent);
        const int r = s.right - S(150);
        Text(dc, Plain(g_now.pinned.text), Rc(s.left + S(16), s.top + S(8), r, s.bottom - S(6)), *T.body, kText, kWrap);
        const int edit = Link(dc, s.right - S(12), s.top + S(7), L"Change", "pin", true);
        Text(dc, Plain(g_now.pinned.name, party::kMaxName), Rc(r + S(10), s.top + S(7), edit - S(10), s.top + S(27)), *T.small_, kMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
}

std::wstring GameLine(const party::Game& g) {
    std::wstring t = g.mine ? L"You host" : Plain(g.hostName, party::kMaxName);
    auto add = [&](const std::wstring& s) {
        if (!s.empty()) t += L"  \x00B7  " + s;
    };
    add(C.mapName(g.game, g.map));
    add(Plain(g.mode, 24));
    if (g.players >= 0) add(std::to_wstring(g.players) + (g.max > 0 ? L" of " + std::to_wstring(g.max) : L"") + (g.players == 1 && g.max <= 0 ? L" player" : L" players"));
    return t;
}

void PaintGame(HDC dc, const party::Game& g, const RECT& r, const RECT& clip) {
    const GameRow row = C.row(g);
    const bool sel = g.id == g_selected;
    T.round(dc, r, sel ? kSel : kPanel, sel ? kAccent : kPanel, 10);
    const RECT b = Rc(r.right - S(142), r.top + S(12), r.right - S(12), r.top + S(48));
    const int l = r.left + S(14), right = row.button.empty() ? r.right - S(14) : b.left - S(10);
    Text(dc, C.gameName(g.game), Rc(l, r.top + S(7), right, r.top + S(31)), *T.card, kText);
    Text(dc, GameLine(g), Rc(l, r.top + S(32), right, r.top + S(52)), *T.body, kMuted);
    if (!row.button.empty()) Push(dc, b, row.button, true, row.on, "game", g.id, &clip);
    if (row.line.empty() && row.percent < 0) return;
    Text(dc, row.line, Rc(l, r.top + S(54), r.right - S(14), r.top + S(73)), *T.small_, row.tone == GameRow::kBad ? kRed : row.tone == GameRow::kWait ? kAmber : kMuted);
    if (row.percent >= 0) {
        const RECT bar = Rc(b.left, r.top + S(62), b.right, r.top + S(66));
        T.fill(dc, bar, kEdit);
        T.fill(dc, Rc(bar.left, bar.top, bar.left + (bar.right - bar.left) * std::min(100, row.percent) / 100, bar.bottom), kAccent);
    }
}
int GameHigh(const party::Game& g) {
    const GameRow row = C.row(g);
    return row.line.empty() && row.percent < 0 ? S(60) : S(80);
}

void PaintMember(HDC dc, const party::Member& m, int l, int r, int y, const RECT& clip) {
    Dot(dc, l + S(4), y + S(9), S(9), m.here ? kGreen : kLine);
    const std::wstring name = Plain(m.name, party::kMaxName);
    const int x = l + S(24), w = std::min(T.width(dc, name, *T.button), (r - x) * 3 / 5);
    Text(dc, name, Rc(x, y, x + w + S(2), y + S(27)), *T.button, m.here ? kText : kMuted);
    std::wstring says = m.playing.empty() ? L"" : L"plays " + C.gameName(m.playing);
    if (!m.here) says = L"connection lost";
    int at = x + w + S(14);
    if (m.me) at = Link(dc, at, y + S(3), L"change name", "name", false, "", &clip) + S(14);
    Text(dc, says, Rc(at, y, r, y + S(27)), *T.body, m.here ? kGreen : kAmber);
}

void PaintLeft(HDC dc, const RECT& a) {
    const bool none = g_now.games.empty();
    Text(dc, L"OPEN GAMES", Rc(a.left, a.top, a.left + S(160), a.top + S(36)), *T.small_, kAccent);
    const bool alone = g_now.members.size() < 2;
    Push(dc, Rc(a.right - S(160), a.top, a.right, a.top + S(36)), L"HOST A GAME", none && !alone, true, "host");
    const RECT view = Rc(a.left, a.top + S(46), a.right, a.bottom);
    const auto lan = C.lan();
    int high = none ? S(34) : 0;
    for (const auto& g : g_now.games) high += GameHigh(g) + S(8);
    high += S(12) + S(28) + (int)g_now.members.size() * S(28) + S(14) + S(28) + (int)lan.size() * S(52);
    Place(g_left, view, high, false);
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, view.left, view.top, view.right, view.bottom);
    const int l = a.left, r = g_left.most ? g_left.track.left - S(8) : a.right;
    int y = view.top - g_left.pos;
    if (none) {
        Text(dc, L"None yet. Host one, and everybody here can join.", Rc(l, y, r, y + S(26)), *T.body, kMuted);
        y += S(34);
    }
    for (const auto& g : g_now.games) {
        const int h = GameHigh(g);
        if (y + h > view.top && y < view.bottom) PaintGame(dc, g, Rc(l, y, r, y + h), view);
        y += h + S(8);
    }
    y += S(12);
    const long long here = std::count_if(g_now.members.begin(), g_now.members.end(), [](const party::Member& m) { return m.here; });
    Text(dc, L"WHO IS HERE  " + std::to_wstring(here), Rc(l, y, r, y + S(20)), *T.small_, kAccent);
    y += S(28);
    for (const auto& m : g_now.members) {
        if (y + S(28) > view.top && y < view.bottom) PaintMember(dc, m, l, r, y, view);
        y += S(28);
    }
    y += S(14);
    if (lan.empty()) Link(dc, l, y, L"Look for other games on your network", "again", false, "", &view);
    else {
        Text(dc, L"ALSO ON YOUR NETWORK", Rc(l, y, r, y + S(20)), *T.small_, kAccent);
        Link(dc, r, y, L"Look again", "again", true, "", &view);
    }
    y += S(28);
    LanRows(dc, lan, l, r, y, view.bottom, &view);
    RestoreDC(dc, saved);
    PaintBar(dc, g_left);
}

// Messages of one player that follow each other within five minutes have his name once.
bool Follows(size_t i) {
    if (!i) return false;
    const auto &a = g_now.messages[i - 1], &b = g_now.messages[i];
    return a.from == b.from && a.name == b.name && b.time - a.time < 300;
}
int MessageHigh(HDC dc, size_t i, int width) {
    const auto& m = g_now.messages[i];
    auto at = g_high.find(m.id);
    if (at == g_high.end()) at = g_high.emplace(m.id, High(dc, Plain(m.text), width, *T.body)).first;
    return at->second + S(3) + (Follows(i) ? 0 : S(26)) + (m.sent ? 0 : S(16));
}

void PaintChat(HDC dc, const Page& p) {
    const RECT& a = p.chat;
    T.round(dc, a, kPanel, kPanel, 10);
    Text(dc, L"CHAT", Rc(a.left + S(12), a.top + S(8), a.right, a.top + S(26)), *T.small_, kAccent);
    const RECT view = Rc(a.left + S(12), a.top + S(30), a.right - S(8), p.field.top - S(10));
    const int width = view.right - view.left - S(18);  // the bar has its room, also when it is not there: no other line breaks
    if (width != g_highWidth) g_high.clear(), g_highWidth = width;
    int high = 0;
    for (size_t i = 0; i < g_now.messages.size(); ++i) high += MessageHigh(dc, i, width);
    if (g_chat.pos > 0 && high > g_chatHigh) g_chat.pos += high - g_chatHigh;  // who reads back stays where he is
    g_chatHigh = high;
    Place(g_chat, view, high, true);
    g_shown.clear();
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, view.left, view.top, view.right, view.bottom);
    // A short chat begins at the top.
    int y = high <= view.bottom - view.top ? view.top : view.bottom - high + g_chat.pos;
    for (size_t i = 0; i < g_now.messages.size(); ++i) {
        const auto& m = g_now.messages[i];
        const int h = MessageHigh(dc, i, width);
        if (y + h > view.top && y < view.bottom) {
            int ty = y;
            if (!Follows(i)) {
                const std::wstring name = m.mine ? L"You" : Plain(m.name, party::kMaxName), when = When(m.time);
                const int tw = T.width(dc, when, *T.small_) + S(4), nw = std::min(T.width(dc, name, *T.button), width - tw - S(10));
                Text(dc, name, Rc(view.left, ty + S(6), view.left + nw + S(2), ty + S(25)), *T.button, m.mine ? kGreen : kAccent);
                Text(dc, when, Rc(view.left + nw + S(10), ty + S(7), view.left + nw + S(10) + tw, ty + S(25)), *T.small_, kMuted);
                ty += S(26);
            }
            const int th = g_high[m.id];
            Text(dc, Plain(m.text), Rc(view.left, ty, view.left + width, ty + th + S(1)), *T.body, m.sent ? kText : kMuted, kWrap);
            if (!m.sent) Text(dc, L"goes out when you are connected again", Rc(view.left, ty + th, view.left + width, ty + th + S(16)), *T.small_, kAmber);
            RECT on = Rc(view.left, ty, view.left + width, ty + th), seen;
            if (IntersectRect(&seen, &on, &view)) g_shown.push_back({seen, m.text});
        }
        y += h;
    }
    RestoreDC(dc, saved);
    if (g_now.messages.empty())
        Text(dc, L"Nothing said yet. Everybody in the party can read this, also who comes later.", view, *T.body, kMuted, kWrap);
    PaintBar(dc, g_chat);
    if (g_chat.pos > S(20)) {
        const int n = Unread();
        const std::wstring t = n ? std::to_wstring(n) + (n == 1 ? L" new message" : L" new messages") : L"To the newest";
        const int w = T.width(dc, t, *T.body) + S(24), x = (view.left + view.right - w) / 2;
        Push(dc, Rc(x, view.bottom - S(32), x + w, view.bottom - S(4)), t, n > 0, true, "newest", "", nullptr, *T.body);
    }
    Push(dc, Rc(p.field.right + S(8), p.field.top - S(2), a.right - S(10), p.field.bottom + S(2)), L"SEND", false, true, "say");
}

void OpenEdit(Edit e) {
    g_edit = e;
    if (g_field[kStrip]) {
        SendMessageW(g_field[kStrip], EM_LIMITTEXT, e == Edit::Name ? party::kMaxName : party::kMaxText, 0);
        SendMessageW(g_field[kStrip], EM_SETCUEBANNER, TRUE, (LPARAM)(e == Edit::Name ? L"Your name" : L"The times, the address, what is next"));
    }
    if (e != Edit::None) Set(kStrip, e == Edit::Name ? W(Use().name()) : Plain(g_now.pinned.text));
    C.layout();
    if (e != Edit::None && g_field[kStrip] && g_visible) {
        SetFocus(g_field[kStrip]);
        SendMessageW(g_field[kStrip], EM_SETSEL, 0, -1);
    } else if (g_visible) {
        SetFocus(g_wnd);
    }
}

std::string Typed(Field f) {  // without the spaces around it
    const std::string s = util::N(Get(f));
    const size_t a = s.find_first_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

}  // namespace

Service& Use() {
    static Service s;
    return s;
}

std::wstring Plain(const std::string& utf8, size_t most) {
    std::wstring out;
    for (wchar_t c : util::W(utf8)) {
        if (c == L'\t' || c == L'\n' || c == L'\r') c = L' ';
        // no control characters, and nothing that turns the direction of a text around or hides in it
        if (c < 32 || (c >= 0x7F && c < 0xA0) || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF) continue;
        if (out.size() >= most) {
            if (!out.empty() && out.back() >= 0xD800 && out.back() < 0xDC00) out.pop_back();
            break;
        }
        out += c;
    }
    return out;
}

void Create(HWND wnd, HINSTANCE inst, const Tools& tools, const Calls& calls) {
    T = tools, C = calls, g_wnd = wnd;
    for (int i = 0; i < kFields; ++i)
        g_field[i] = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL | (i == kCode ? ES_UPPERCASE : 0), 0, 0, 10, 10, wnd,
                                     (HMENU)(INT_PTR)(kFirstControl + i), inst, nullptr);
    if (g_field[kName]) {
        SendMessageW(g_field[kName], EM_LIMITTEXT, party::kMaxName, 0);
        SendMessageW(g_field[kCode], EM_LIMITTEXT, 20, 0);
        SendMessageW(g_field[kCode], EM_SETCUEBANNER, TRUE, (LPARAM)L"ABC-DEF");
        SendMessageW(g_field[kSay], EM_LIMITTEXT, party::kMaxText, 0);
        SendMessageW(g_field[kSay], EM_SETCUEBANNER, TRUE, (LPARAM)L"Write to everybody");
    }
    SetFonts();
    g_seen = util::N(util::IniGet(L"twofly.ini", L"party", L"seen"));
    g_seenParty = util::N(util::IniGet(L"twofly.ini", L"party", L"seenin"));
    Changed(~0u);
}

void SetFonts() {
    if (!T.body) return;  // before Create
    g_high.clear();
    for (HWND h : g_field)
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)*T.body, TRUE);
}

void Layout(const RECT& area, bool visible) {
    if (!T.body) return;
    g_area = area, g_visible = visible;
    if (visible && !g_loaded) g_loaded = true, Set(kName, W(Use().name()));
    const bool off = Off(), link = Use().isReady() == party::Ready::Yes;
    const Left f = First(area);
    const Page p = Where(area);
    const RECT at[kFields] = {f.name, f.code, p.field, p.edit};
    const bool show[kFields] = {off && link, off && link, !off, !off && g_edit != Edit::None};
    for (int i = 0; i < kFields; ++i) {
        const HWND h = g_field[i];
        if (!h) continue;
        SetWindowPos(h, nullptr, at[i].left, at[i].top, at[i].right - at[i].left, at[i].bottom - at[i].top, SWP_NOZORDER | SWP_NOACTIVATE);
        const bool on = visible && show[i];
        if (!on && GetFocus() == h) SetFocus(g_wnd);
        ShowWindow(h, on ? SW_SHOWNA : SW_HIDE);
    }
}

void Paint(HDC dc, const RECT& area) {
    g_area = area;
    g_buttons.clear();
    g_shown.clear();
    if (Off()) return PaintFirst(dc, area);
    const Page p = Where(area);
    PaintTop(dc, area, p);
    PaintLeft(dc, p.left);
    PaintChat(dc, p);
    Seen();
}

void Changed(unsigned what) {
    const bool wasOff = Off();
    const std::string was = g_now.code, pinned = g_now.pinned.text;
    const auto state = g_now.state;
    const std::string error = g_now.error;
    g_now = Use().now();
    if (!Off() && g_seenParty != g_now.code) g_seenParty = g_now.code, g_seen = g_now.messages.empty() ? "" : g_now.messages.back().id;  // what was said before is no news
    if (wasOff != Off() || was != g_now.code) {  // another page
        g_edit = Edit::None;
        g_left.pos = g_chat.pos = g_chatHigh = 0;
        g_high.clear();
        g_selected.clear();
        Set(kSay, L"");
        if (Off() && !was.empty() && state != party::State::Connecting) Set(kCode, W(was));  // Leave by mistake: JOIN brings you back
    }
    if (std::none_of(g_now.games.begin(), g_now.games.end(), [](const party::Game& g) { return g.id == g_selected; })) g_selected.clear();
    if (wasOff != Off() || state != g_now.state || error != g_now.error || pinned != g_now.pinned.text || was != g_now.code) C.layout();
    (void)what;
    Repaint();
}

void Opened() {
    Use().look();
    Changed(~0u);
    C.layout();
}
bool InParty() { return !Off(); }

int Unread() {
    if (Off()) return 0;
    int n = 0;
    // Another party than the last one, and none of it seen yet: what was said before you came is not news.
    if (g_seenParty != g_now.code) return 0;
    for (auto m = g_now.messages.rbegin(); m != g_now.messages.rend() && m->id != g_seen; ++m) n += !m->mine;
    return n;
}

bool Do(const std::string& what, const std::string& arg) {
    Service& s = Use();
    if (what == "start") s.start(Typed(kName));
    else if (what == "join") s.join(arg.empty() ? Typed(kCode) : arg, Typed(kName));
    else if (what == "nearby") s.join(arg, Typed(kName));
    else if (what == "leave") {
        const bool mine = std::any_of(g_now.games.begin(), g_now.games.end(), [](const party::Game& g) { return g.mine; });
        if (mine && !C.ask(L"Leave the party? The game that you host goes out of the party too.")) return true;
        s.leave();
    } else if (what == "copy") C.copy(g_now.code), g_copied = GetTickCount64();
    else if (what == "pin") OpenEdit(Edit::Pin);
    else if (what == "name") OpenEdit(Edit::Name);
    else if (what == "cancel") OpenEdit(Edit::None);
    else if (what == "save") {
        const std::string text = arg.empty() ? Typed(kStrip) : arg;
        if (g_edit == Edit::Name) {
            if (!text.empty()) s.setName(text), Set(kName, W(text));
        } else if (g_edit == Edit::Pin) s.pin(text);
        OpenEdit(Edit::None);
    } else if (what == "say") {
        const std::string text = arg.empty() ? Typed(kSay) : arg;
        g_chat.pos = 0;
        if (!text.empty() && s.say(text)) Set(kSay, L"");
        if (g_field[kSay] && g_visible) SetFocus(g_field[kSay]);
    } else if (what == "newest") g_chat.pos = 0;
    else if (what == "game") g_selected = arg, C.joinGame(arg);
    else if (what == "lan") C.joinLan(atoi(arg.c_str()));
    else if (what == "again") C.lookAgain();
    else if (what == "host") C.host();
    else if (what == "link") C.addLink();
    else return false;
    Changed(~0u);
    return true;
}
void Act(int number) {
    if (number < 0 || number >= (int)g_buttons.size()) return;
    const Button b = g_buttons[number];
    Do(b.what, b.arg);
}

bool Command(int id, int code) {
    if (id < kFirstControl || id > kLastControl) return false;
    if (code == EN_CHANGE && id == kFirstControl + kCode) Repaint();  // JOIN lights up
    return true;
}
bool Enter(HWND focus) {
    if (!g_visible) return false;
    if (focus && focus == g_field[kCode]) {
        if (Use().looksLikeCode(Typed(kCode))) Do("join");
    } else if (focus && focus == g_field[kName]) SetFocus(g_field[kCode]);
    else if (focus && focus == g_field[kSay]) Do("say");
    else if (focus && focus == g_field[kStrip]) Do("save");
    else if (!g_selected.empty() && !Off()) {
        for (const auto& g : g_now.games) {
            if (g.id != g_selected) continue;
            const GameRow r = C.row(g);
            if (r.on && !r.button.empty()) Do("game", std::string(g.id));
            break;
        }
    }
    return true;
}
bool Escape() {
    if (!g_visible) return false;
    if (g_edit != Edit::None) Do("cancel");
    else SetFocus(g_wnd);
    return true;
}
bool Key(WPARAM key) {
    if (!g_visible || Off()) return false;
    const auto& games = g_now.games;
    if ((key == VK_DOWN || key == VK_UP) && !games.empty()) {
        int at = -1;
        for (size_t i = 0; i < games.size(); ++i)
            if (games[i].id == g_selected) at = (int)i;
        at = std::max(0, std::min((int)games.size() - 1, at + (key == VK_DOWN ? 1 : -1)));
        g_selected = games[at].id;
        int top = 0;
        for (int i = 0; i < at; ++i) top += GameHigh(games[i]) + S(8);
        const int seen = g_left.view.bottom - g_left.view.top, bottom = top + GameHigh(games[at]);
        g_left.pos = std::max(bottom - seen, std::min(g_left.pos, top));
    } else if (key == VK_PRIOR || key == VK_NEXT) {
        g_chat.pos += (key == VK_PRIOR ? 1 : -1) * (int)(g_chat.view.bottom - g_chat.view.top) * 4 / 5;
        g_chat.pos = std::max(0, std::min(g_chat.pos, g_chat.most));
    } else return false;
    Repaint();
    return true;
}

void Wheel(int lines, POINT p) {
    if (Off()) return;
    if (PtInRect(&g_chat.view, p)) g_chat.pos = std::max(0, std::min(g_chat.most, g_chat.pos - lines * S(20)));
    else if (PtInRect(&g_left.view, p)) g_left.pos = std::max(0, std::min(g_left.most, g_left.pos + lines * S(20)));
    Repaint();
}
bool Down(POINT p) {
    if (Off()) return false;
    for (Bar* b : {&g_left, &g_chat})
        if (b->most && PtInRect(&b->track, p)) {
            b->drag = true;
            b->grab = PtInRect(&b->thumb, p) ? p.y - b->thumb.top : (b->thumb.bottom - b->thumb.top) / 2;
            Move(p);
            return true;
        }
    return false;
}
void Move(POINT p) {
    for (Bar* b : {&g_left, &g_chat})
        if (b->drag && b->most) Drag(*b, p.y, b == &g_chat), Repaint();
}
void Up() { g_left.drag = g_chat.drag = false; }

void Menu(POINT p, POINT screen) {
    if (Off()) return;
    for (const auto& s : g_shown) {
        if (!PtInRect(&s.r, p)) continue;
        const std::string text = s.text;  // the list changes while the menu is open
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"Copy");
        AppendMenuW(m, MF_STRING, 2, L"Pin for everybody");
        const int cmd = Test() ? 0 : TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, g_wnd, nullptr);
        DestroyMenu(m);
        if (cmd == 1) C.copy(util::N(Plain(text)));
        if (cmd == 2) Use().pin(text), Changed(~0u);
        return;
    }
}

std::string Dump() {
    static const char* const states[] = {"off", "connecting", "online", "local", "reconnecting"};
    std::string d = std::string("party|") + states[(int)g_now.state] + "|" + (Use().isReady() == party::Ready::Yes ? "link" : "no link") + "|" + g_now.code + "\n";
    COLORREF c;
    d += "note|" + (Off() ? g_now.error : util::N(Note(&c))) + "\nunread|" + std::to_string(Unread()) + "\n";
    if (Off())
        for (const auto& n : g_now.nearby) d += "nearby|" + util::N(Plain(n.name)) + "|" + std::to_string(n.members) + "\n";
    else {
        d += "pinned|" + util::N(Plain(g_now.pinned.text)) + "\n";
        for (const auto& g : g_now.games) {
            const GameRow r = C.row(g);
            d += "game|" + g.id + "|" + util::N(C.gameName(g.game)) + "|" + util::N(GameLine(g)) + "|" + util::N(r.button) + (r.on || r.button.empty() ? "" : " (off)") + "|" + util::N(r.line) + "\n";
        }
        for (const auto& m : g_now.members)
            d += "member|" + util::N(Plain(m.name, party::kMaxName)) + "|" + (m.me ? "me" : m.here ? "here" : "lost") + "|" + m.playing + "\n";
        d += "messages|" + std::to_string(g_now.messages.size()) + "|" + std::to_string(g_shown.size()) + " shown|" + (g_chat.pos ? "back" : "newest") + "\n";
        if (!g_now.messages.empty()) d += "last|" + util::N(Plain(g_now.messages.back().text)) + "\n";
    }
    for (const auto& l : C.lan()) d += "lan|" + util::N(l.title) + "|" + util::N(l.line) + "\n";
    for (const auto& b : g_buttons) d += "button|" + b.what + "|" + b.arg + "\n";
    return d;
}

}  // namespace partyui

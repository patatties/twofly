#pragma once
// The functions of party.h for a made-up party, for the tests of the window.
#include "party.h"

namespace party {
namespace demo {

bool On();
void Init(HWND wnd, UINT msg);
Snapshot Now();
std::string Name();
void SetName(const std::string& name);
void Start(const std::string& name);
void Join(const std::string& code, const std::string& name);
void Leave();
void Playing(const std::string& gameId);
bool Open(const std::string& id, std::string* address, std::string* why);
void Close(const std::string& id);
std::string Announce(const Hosted& game);
void Withdraw(const std::string& id);
bool Say(const std::string& text);
void Pin(const std::string& text);
void OfferKeys(const std::string& game, const std::vector<std::string>& keys);
std::vector<KeyHolder> KeyHolders();
bool TakeKeyBack(const std::string& game, const std::string& guest);
KeyAnswer AskKey(const std::string& game, std::string* key);  // cod2: a made-up key; cod4: none left; else nobody offers one

}  // namespace demo
}  // namespace party

#pragma once
// CD keys that the owner of several copies of a game hands out in his party: every guest without a key gets one of his own.
//
// - The owner's keys are in My Games\TwoFly\partykeys.dat, encrypted with DPAPI: only this Windows user on this PC can read them.
// - A guest gets one key, at JOIN, and only when his game has none. Whether it has one is seen from the outside (there is a file or a
//   value, HasOwn); an own key is never read, shown or replaced (Give only makes a new file).
// - A key is never logged, never on a command line and never in the chat. Who has a copy of one wipes it (Wipe).
#include <string>
#include <vector>

#include "games.h"

namespace partykeys {

void Wipe(std::string* s);
void Wipe(std::vector<std::string>* keys);

// ---- the game of a guest: one small part per game (partykeys.cpp)
bool Takes(const std::string& game);  // TwoFly can give this game its key
bool Ready(const games::Game& g);     // this version of it reads the key where Give puts it
bool HasOwn(const games::Game& g);    // it has a key, or that cannot be told
bool Give(const games::Game& g, const std::string& key);

// ---- the keys of the owner
constexpr size_t kMost = 40;  // per game: what the party takes (partycore.cpp)
std::string Clean(const std::string& typed);             // capitals and digits only
bool Valid(const std::string& game, const std::string& key);  // the form only; the game itself says whether it is a good one
std::vector<std::string> Load(const std::string& game);
bool Save(const std::string& game, const std::vector<std::string>& keys);
// What was typed or pasted, one key on a line. Adds the ones that are new; how many lines were no key goes to *bad.
int Add(const std::string& game, const std::string& typed, std::vector<std::string>* keys, int* bad);

}  // namespace partykeys

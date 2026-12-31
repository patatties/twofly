#pragma once
// CD keys in a party: every PC gets one of its own, by itself and without a word, so that two players never have the same one.
//
// - The owner's keys are in My Games\TwoFly\partykeys.dat, encrypted with DPAPI: only this Windows user on this PC can read them.
// - As soon as a PC is in a party, TwoFly puts the key that the party has for this PC in each game that takes one (Store), also over
//   another key that is there: that one may be in use by somebody else (Peter, 2026-12-31). The first one that it replaces stays beside it,
//   encrypted as it was, in cdkey.own. Nothing left, or nobody hands out keys: the game keeps what it has.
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
enum class Put { Same, Stored, Failed };
Put Store(const games::Game& g, const std::string& key);

// ---- the keys of the owner
constexpr size_t kMost = 40;  // per game: what the party takes (partycore.cpp)
std::string Clean(const std::string& typed);             // capitals and digits only
bool Valid(const std::string& game, const std::string& key);  // the form only; the game itself says whether it is a good one
std::vector<std::string> Load(const std::string& game);
bool Save(const std::string& game, const std::vector<std::string>& keys);
// What was typed or pasted, one key on a line. Adds the ones that are new; how many lines were no key goes to *bad.
int Add(const std::string& game, const std::string& typed, std::vector<std::string>* keys, int* bad);

}  // namespace partykeys

#pragma once
// A game that is hosted on this PC for the party: does it answer, on which port, and what does it say about its map and players? Every
// game is asked in the way that it knows itself, on 127.0.0.1 only.
#include <string>

#include "party.h"

namespace hosted {

enum class Way {
    GetInfo,  // Call of Duty: getinfo
    A2s,      // Half-Life: A2S_INFO, with the old answer ('m') or the newer one ('I')
    Rally,    // Death Rally: passive LAN waiting-room adverts
    Unreal,   // Unreal Tournament 2004: its own question, on the port after that of the game
};

// The games that go through the party: they take an address with any port, and all of their traffic is one UDP port of the host. The other
// games that can host or be joined keep their own way (the HOST form, and the games on this network). A game comes in here when it was
// proven with a real server of that game (tests/test-hosted.cpp, tools/live-games.py).
struct Game {
    const char* id;
    Way way;
    unsigned short port;             // where it answers; it takes the first one that is free
    int ports;
    int protocolLow, protocolHigh;   // what it answers; 0, 0 = it does not say
    const char* from;                // the first version of the game that can do this, "" = every one

    bool QueryPort(int p) const { return p >= port && p < port + ports && p <= 65535; }
};
const Game* Find(const std::string& id);  // nullptr: not through the party

// Asks on the fixed game ports. Nonzero first: one stand-in port in test mode only. False: no usable reply.
// out: port, map, mode, name, players, max, password.
bool Ask(const Game& game, unsigned short first, party::Hosted* out);

bool RallyVersion(const std::string& version);

// The answers, for the tests: a packet as it came, and the port that it came from.
bool ReadGetInfo(const Game& game, const std::string& packet, unsigned short port, party::Hosted* out);
bool ReadA2s(const Game& game, const std::string& packet, unsigned short port, party::Hosted* out);
bool ReadRally(const std::string& packet, unsigned short port, party::Hosted* out);
bool ReadUnreal(const std::string& packet, unsigned short port, party::Hosted* out);

}  // namespace hosted

#pragma once
// UPDATE on a game card: TwoFly does what each game's own self-updater does, without starting the game.
//
// Per game (see gameupdate.cpp for the source each step was taken from):
//   GTA2, Death Rally  release zip -> My Games\<game>\update\<version> (dplayx.dll / SDL.dll + steam_api.dll),
//                      then the exe's appended archive is rewritten with those files (.gta2online-new / .dronline-new)
//   Generals           zh-online-<version>.pak -> My Games\...\update\<version>.pak, then generals.exe is rewritten
//                      with it (.zho-new)
//   CoD4               launcher exe (.new/.old, game icon from My Games\...\cache\iw3mp.exe), mod files appended to
//                      the .dat, CoD4x files, mod-version.txt
//   CoD2               launcher stub swapped into the exe (.new/.old, cache\<payload id> renamed), mod package ->
//                      %LOCALAPPDATA%\CoD2-Online\mod\<version>
//   FIFA 98            "FIFA98.exe --update-only", hidden, exit code: patch build from 0.3.0, full build from 0.4.0.
//                      Older patch builds: FIFA98.exe from the latest release (.new/.old). Older full builds are
//                      refused: the release asset is the patch build and cannot replace them
//   SWAT 4             launcher and mod files from mod-manifest.txt into the one-file exe (its first 4 MB and its
//                      archive), or into the exe and the .bin next to it
// All or nothing: everything is downloaded and checked first; a failure leaves the game as it was.
//
// Test overrides: TWOFLY_TEST_PROFILE_ROOT (instead of Documents\My Games, also for Death Rally's
// %USERPROFILE%\Documents\My Games) and TWOFLY_TEST_LOCALAPPDATA (instead of %LOCALAPPDATA%, CoD2).
#include <functional>
#include <string>

#include "games.h"

namespace gameupdate {

// "" when UPDATE can work for this game; otherwise a short reason (shown on the card). File reads only.
std::string Blocker(const games::Game& g);

// The version the game itself would run ("" = unknown: the exe scan of games.cpp stays). File reads only.
std::string LocalVersion(const games::Game& g);

// CoD4: the launcher's own version ("(launcher v...)" in the exe; "" = unknown or cloud-only). Cached per exe.
std::string Cod4Launcher(const games::Game& g);

// Blocking (worker thread). progress: 0..100. true: the game is up to date now. msg: short line.
bool Run(const games::Game& g, const std::function<void(int)>& progress, std::string* msg);

// A process whose image is this exe (started outside TwoFly too).
bool RunningFrom(const std::wstring& exe);

std::wstring LocalAppDataRoot();

}  // namespace gameupdate

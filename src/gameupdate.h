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
//   CoD2               "CoD2Online.exe --update-only --no-ui" (launcher 0.2.3+ updates itself, the mod and the
//                      prelauncher in place; exe + .bin parts). Version: My Games\CoD2-Online\mod-version.txt
//   FIFA 98            "FIFA98.exe --update-only", hidden, exit code: patch build from 0.3.0, full build from 0.4.0.
//                      Older patch builds: FIFA98.exe from the latest release (.new/.old). Older full builds are
//                      refused: the release asset is the patch build and cannot replace them
//   SWAT 4             launcher and mod files from mod-manifest.txt into the one-file exe (its first 4 MB and its
//                      archive), or into the exe and the .bin next to it
//   FlatOut 2          FlatOut2Online-update.txt/.bin: the new hook.dll into a free slot in the first 4 MB of the exe, then
//                      the new starter over its first 2 MB (with the old icon). In place: the 3 GB behind it is not touched
//   Velvet Table       VelvetTable-<version>-windows-x64.zip and checksums.txt from release v<version> of
//                      velvet-table-online: SHA-256 against checksums.txt, Velvet Table.exe out of the zip (by name),
//                      written in My Games\TwoFly\cache, then the exe swapped (.old, rollback)
//   --update-only      a self-updating game with a production switch (Left 4 Dead 2, Profile::updateArgs): the exe
//                      runs hidden with it, exit 0 = updated or up to date, exit 2 = updates off
// All or nothing: everything is downloaded and checked first; a failure leaves the game as it was.
//
// Test override: TWOFLY_TEST_PROFILE_ROOT (instead of Documents\My Games, also for Death Rally's
// %USERPROFILE%\Documents\My Games).
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "games.h"

namespace gameupdate {

// "" when UPDATE can work for this game; otherwise a short reason (shown on the card). File reads only.
std::string Blocker(const games::Game& g);

// The version the game itself would run ("" = unknown: the exe scan of games.cpp stays). File reads only, unless an
// UPDATE of FlatOut 2 was cut off earlier: then its old version is put back first.
std::string LocalVersion(const games::Game& g);

// CoD4: the launcher's own version ("(launcher v...)" in the exe; "" = unknown or cloud-only). Cached per exe.
std::string Cod4Launcher(const games::Game& g);

// SWAT 4: the launcher's own version ("" = unknown or cloud-only). LocalVersion gives the older one of launcher and mod,
// but the launcher is what takes the switches. Reads the first 4 MB of the exe.
std::string Swat4Launcher(const games::Game& g);

// Blocking (worker thread). progress: 0..100. true: the game is up to date now. msg: short line.
bool Run(const games::Game& g, const std::function<void(int)>& progress, std::string* msg);

// The games location changed (location.h): what is kept about this exe by its path goes along.
void Moved(const std::wstring& from, const std::wstring& to);

// A process whose image is this exe (started outside TwoFly too).
bool RunningFrom(const std::wstring& exe);

// ---------------------------------------------------------------- shared with modfolder.cpp (mods on plain folders)

// The exe carries the archive of one of our one-file builds (GTA2, Death Rally, Generals, FIFA 98).
bool OneFileBuild(const std::string& id, const std::wstring& exe);

struct Release {
    std::string version, file, url, sha;  // sha: GitHub's SHA-256 of the zip ("" = GitHub gave none)
    uint64_t size = 0;
};
// The newest release of patatties/<repo> with <repo>-<version>.zip (no drafts, no pre-releases).
bool NewestRelease(const std::string& repo, Release* out, std::string* why);

// Tests (only with TWOFLY_TESTMODE=1): TWOFLY_TEST_MODSOURCE=<folder> with <repo>-releases.json and the zips
// replaces GitHub for NewestRelease and Download. "" = the real thing.
std::wstring TestSource();
bool Download(const std::string& url, std::string* body, size_t maxBytes,
              const std::function<void(uint64_t, uint64_t)>& progress);

struct ZipFile {
    std::string name, data;
};
// accept: > 0 take this entry, 0 skip it, < 0 refuse the whole zip. Every entry taken is CRC-checked.
bool Unzip(const std::string& zip, const std::function<int(const std::string&)>& accept, std::vector<ZipFile>* files);

std::string MarkerVersion(const std::string& bytes, const std::string& marker);  // "<marker><version>\0"
bool ModDll(const std::string& bytes, const std::string& marker, const std::string& version);
bool FileSha256(const std::wstring& path, uint64_t* size, std::string* hex);  // lower case

}  // namespace gameupdate

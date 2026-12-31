#pragma once
// Incremental self-update from the latest release of patatties/twofly: by the update list (updates.h: one request, and with it no
// other one when nothing changed), else from GitHub.
//
// twofly-manifest.txt (asset of the release, LF line endings):
//   version <x.y.z>
//   feedback <discord webhook url>       (optional, replaces the built-in one)
//   launcher <x.y.z> <sha256> <size> TwoFly.exe
//   file <sha256> <size> <path under Documents\My Games\TwoFly> <asset name>     (zero or more)
//
// Every file is compared with what is on disk (size + SHA-256); only what differs is downloaded, into
// My Games\TwoFly\update-staging, and applied all-or-nothing. The exe is swapped (.new -> exe, exe -> .old)
// only when its hash differs and the release is not older; then TwoFly restarts with TWOFLY_SELFUPDATED=1.
// Never for "-dev" builds, TWOFLY_SELFUPDATED=1 or TWOFLY_NOUPDATE=1.
// Synced folders (OneDrive on several PCs, src/cloud.h): nothing is written when the exe on disk already is the release
// (then TwoFly just restarts into it); in a synced folder the sync first gets 5 s to bring it, and a TwoFly.exe whose
// sync is still busy is not written (postponed for at most 3 starts, cache\update-postponed.txt).
// At start (not on a SETTINGS click) OneDrive conflict copies "TwoFly-<PC name>.exe" next to the exe go to the Recycle
// Bin, but only when size and SHA-256 are exactly those of a released TwoFly.exe not newer than the running one
// (table in update.cpp plus cache\twofly-releases.txt from manifests). Anything else stays and is logged.
// TWOFLY_UPDATE_URL=<folder or http(s) URL> replaces the release download folder at GitHub (for tests), and the update list too when it
// is not a background test.
#include <functional>
#include <string>

namespace update {

enum class Result { Offline, UpToDate, FilesUpdated, Restarting, Failed, Skipped };

// Deletes <exe>.old and <exe>.new left by an earlier update.
void CleanupOld();

// Blocking: fetch the manifest, update files and the exe. On Restarting a new TwoFly has been started and the
// caller should exit (mayRestart() false: the new exe runs next time). message: a short line for the footer/log.
// userClick: started from the SETTINGS tab (then TWOFLY_SELFUPDATED does not block it).
Result Run(const std::string& currentVersion, const std::function<bool()>& mayRestart, std::string* message,
           bool userClick = false);

// Someone who hands out TwoFly.exe can put a note in his copy (exefile.h says where). A download link in it saves his friends
// the pasting. The released exe has no note, and it does not count when the exe is compared with a release. The first start
// moves the link to the settings (download::SaveGivenLink), so an update brings the released exe as it is, with its signature;
// only when the settings cannot be written the note goes along. A note that an older TwoFly put behind a signed exe is
// taken off again (DropNote in update.cpp). "" = no note.
std::string ExeNote();

// Only fetches the manifest: newest version (and the feedback webhook) for the SETTINGS tab.
bool Check(std::string* latest);
std::string LatestVersion();  // "" until a manifest was read
std::string FeedbackUrl();    // "" = use the built-in webhook

std::string Sha256Hex(const std::string& data);

// GET of a full http(s) URL with the updater's short time-outs (3 s), following redirects. GamesMac (gamesmac.cpp) fetches
// the newest Mac package of a game with it.
bool HttpGetUrl(const std::wstring& url, std::string* body, size_t maxBytes);

}  // namespace update

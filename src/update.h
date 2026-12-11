#pragma once
// Incremental self-update from the latest GitHub release of patatties/twofly.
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
// TWOFLY_UPDATE_URL=<folder or http(s) URL> replaces the release download folder (for tests).
#include <functional>
#include <string>

namespace update {

enum class Result { Offline, UpToDate, FilesUpdated, Restarting, Failed, Skipped };

// Deletes <exe>.old and <exe>.new left by an earlier update.
void CleanupOld();

// Blocking: fetch the manifest, update files and the exe. On Restarting a new TwoFly has been started and the
// caller should exit (mayRestart() false: the new exe runs next time). message: a short Dutch line for the footer/log.
// userClick: started from the INSTELLINGEN tab (then TWOFLY_SELFUPDATED does not block it).
Result Run(const std::string& currentVersion, const std::function<bool()>& mayRestart, std::string* message,
           bool userClick = false);

// Only fetches the manifest: newest version (and the feedback webhook) for the INSTELLINGEN tab.
bool Check(std::string* latest);
std::string LatestVersion();  // "" until a manifest was read
std::string FeedbackUrl();    // "" = use the built-in webhook

std::string Sha256Hex(const std::string& data);

}  // namespace update

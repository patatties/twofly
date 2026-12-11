#pragma once
// Debug logs and a message to the TwoFly Discord channel through a webhook (multipart/form-data:
// payload_json + logs.zip). The webhook is built in; a "feedback <url>" line in twofly-manifest.txt replaces it.
// TWOFLY_FEEDBACK_DRYRUN=1 writes the request to My Games\TwoFly\feedback-dryrun.txt instead of sending it.
#include <string>
#include <vector>

namespace feedback {

struct LogFile {
    std::wstring path;          // full path
    std::wstring shown;         // short name for the consent dialog and inside the zip
    unsigned long long size;    // bytes that are sent (last 1 MB at most)
};

// The *.log files in the given folders (non-recursive).
std::vector<LogFile> CollectLogs(const std::vector<std::wstring>& folders);

// Zips the last 1 MB of every file with Windows' tar.exe. false when tar is missing or fails.
bool Zip(const std::vector<LogFile>& files, const std::wstring& zipPath);

// Blocking. text is cut at 1800 characters. zipPath may be empty (no logs).
bool Send(const std::string& text, const std::wstring& zipPath, std::string* err);

}  // namespace feedback

// The MAC tab: what TwoFly needs on a Mac (macOS only, TWOFLY_MAC=1 set by macos/TwoFly.sh). The exe only reads
// %TWOFLY_MAC_DIR%\status.txt and writes requests\<id>.req; the host (macos/) does the work. Contract: macos/README.md.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace mac {

struct Item {
    std::string id, title, detail, status, statusText, installLabel = "INSTALL", undoLabel = "UNDO", undoConfirm,
                reason, existedBefore, installedByUs;
    bool canInstall = false, canUndo = false, attention = false;
};

struct Snapshot {
    bool ok = false;           // status.txt was read
    std::string error;         // when not ok
    bool alive = false;        // watcher.alive is fresh
    bool steamReady = true;
    bool attention = false;    // any item has attention=yes
    std::vector<Item> items;
    std::string raw;           // status.txt as read, to see whether anything changed
};

bool Enabled();                // TWOFLY_MAC=1
// Where C:\TwoFly\Games (a symlink) really is, as macos/TwoFly.sh wrote in launcher.log at this start: "<path> (<why there>)",
// "~/Games/TwoFly" when it wrote nothing about it, "" = not known.
std::string GamesFolder();
Snapshot Load();               // reads status.txt and watcher.alive
std::string Reminder();        // the line for JOIN and HOST when Steam is not ready; "" = none
std::string ReminderFor(const Snapshot& s);

// Writes requests\<id>.req ("refresh", "install steam", ...) and returns the id ("" = could not write).
std::string Send(const std::string& line);
// Polls <id>.done (up to timeoutMs). Returns true when it came; exit code and message from the file.
bool WaitDone(const std::string& id, unsigned timeoutMs, int* exitCode, std::string* message);
// The last line of <id>.log, "" when there is none.
std::string LogTail(const std::string& id);

// The tab as text for tests: one line per item, see README.
std::string Dump(const Snapshot& s, bool actionsEnabled);

}  // namespace mac

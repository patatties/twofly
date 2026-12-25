#pragma once
// Files in a folder that a sync client (OneDrive) keeps the same on several PCs.
//
// When two PCs each write a new version of one file before the sync has carried the other's version over, OneDrive
// keeps both: the local one is renamed to "<name>-<PC name>.<ext>" (a conflict copy). TwoFly avoids writing a file the
// sync is still busy with, and does not write at all when the wanted content has already arrived.
#include <functional>
#include <string>

namespace cloud {

bool IsWine();

// The file lies in a synced folder: a cloud files placeholder (Files On-Demand), or a path under %OneDrive%,
// %OneDriveConsumer% or %OneDriveCommercial%.
bool Synced(const std::wstring& path);

// A file that is written here is uploaded: the folder (or the nearest one above it that is there) is below the root of a
// sync client. Synced() only looks at the entry itself: a new folder is not a placeholder yet, and one that was moved out of
// OneDrive still is.
bool InSyncedFolder(const std::wstring& folder);

// The cloud files placeholder state of the directory entry (CF_PLACEHOLDER_STATE_*, bit 0x8 = IN_SYNC), or -1 when it
// cannot be read (no cldapi, no such file). 0 = not a placeholder.
long PlaceholderState(const std::wstring& path);

// A synced file with changes the sync client has not finished: a placeholder with the IN_SYNC bit clear, or a plain
// file in a placeholder folder (just written, not yet taken in by the sync).
bool SyncPending(const std::wstring& path);

// Polls done() every 250 ms for at most ms milliseconds; true as soon as done() is true. Blocking: worker threads only.
bool WaitFor(const std::function<bool()>& done, int ms);

// %OneDrive%, %OneDriveConsumer% or %OneDriveCommercial% is above this folder: InSyncedFolder, and it is OneDrive.
bool InOneDrive(const std::wstring& folder);

// Moves the file, or the folder as a whole, to the Recycle Bin (undo possible); never a hard delete, and Windows never asks
// or says anything. NoBin: the bin cannot take it (too big, switched off, a disk without one); nothing has changed then.
// in: its place in the bin. Blocking.
enum class Binned { Yes, NoBin, Failed };
Binned Recycle(const std::wstring& path, std::wstring* in = nullptr);
bool Restore(const std::wstring& in, const std::wstring& path);  // out of the bin again, right after Recycle

}  // namespace cloud

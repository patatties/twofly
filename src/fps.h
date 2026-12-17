#pragma once
// A small FPS counter over games started by TwoFly: a click-through topmost window ("60 FPS") at the top of the
// screen while a game of the run is in the foreground. Frames are counted by Windows' own per-process present
// statistics (D3DKMTQueryStatistics), so nothing is injected into the game.
#include <windows.h>

#include <vector>

namespace fps {

void SetEnabled(bool on);
bool Enabled();

// One sample: roots are the process IDs TwoFly started (Running::pid); their descendants are the launcher's game.
// Call this every ~500 ms while a run is alive. Hides the counter when no game is in the foreground or rendering.
void Tick(const std::vector<DWORD>& roots);

void Hide();
void Shutdown();

}  // namespace fps

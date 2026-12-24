#include "rescan.h"

#include <algorithm>
#include <mutex>
#include <thread>

#include "util.h"

namespace rescan {

namespace {

std::wstring Key(std::wstring exe) {
    if (!exe.empty()) CharLowerBuffW(&exe[0], (DWORD)exe.size());
    return exe;
}

std::string Describe(const games::Game& g) {
    return util::N(g.exe) + " (" + (g.profile ? util::N(g.name) : std::string("unknown game: start only")) +
           (g.cloudOnly ? ", not downloaded from OneDrive" : g.partsOnline ? ", data not downloaded from OneDrive" : "") + ")";
}

}  // namespace

Result Merge(const std::vector<games::Game>& old, const std::vector<games::Game>& found,
             const std::vector<std::wstring>& busy, const std::set<int>& pinned, Memory* memory, ULONGLONG now) {
    Result r;
    struct Item {
        games::Game g;
        int from;  // index in old, -1 = new
        bool fresh;
    };
    std::vector<Item> items;
    std::map<std::wstring, int> oldAt;
    for (size_t i = 0; i < old.size(); ++i) oldAt[Key(old[i].exe)] = (int)i;
    std::vector<bool> seen(old.size());
    for (const auto& f : found) {
        auto it = oldAt.find(Key(f.exe));
        if (it == oldAt.end()) {
            items.push_back({f, -1, true});
            continue;
        }
        const int i = it->second;
        seen[i] = true;
        memory->gone.erase(it->first);
        Item item{old[i], i, false};
        item.g.running = f.running;
        // An original game folder also changes when one of its other files does. What was known of it holds until it
        // is read again; an exe that looked like an original but is one of our builds keeps its stamp, so once is enough.
        const bool folder = f.stamp != old[i].stamp;
        if (folder && !pinned.count(i)) {
            if (f.plain == games::Plain::No || old[i].plain == games::Plain::No) {
                item.g = f;
                item.g.epoch = old[i].epoch + 1;
            }
            item.g.stamp = f.stamp;
        }
        if (!pinned.count(i) &&
            (f.size != old[i].size || f.parts != old[i].parts || f.partsOnline != old[i].partsOnline ||
             f.time != old[i].time || f.cloudOnly != old[i].cloudOnly || folder)) {
            item.g.size = f.size;
            item.g.parts = f.parts;
            item.g.partsOnline = f.partsOnline;
            item.g.time = f.time;
            item.g.cloudOnly = f.cloudOnly;
            item.fresh = true;
            r.log.push_back("changed: " + Describe(item.g));
        }
        items.push_back(item);
    }

    std::set<std::wstring> copying;
    for (const auto& b : busy) {
        auto it = oldAt.find(Key(b));
        if (it != oldAt.end()) {  // a known game that something writes to: it stays as it is
            seen[it->second] = true;
            memory->gone.erase(it->first);
            items.push_back({old[it->second], it->second, false});
        } else if (!memory->copying.count(Key(b))) {
            r.log.push_back("still being copied, waiting: " + util::N(b));
        }
        copying.insert(Key(b));
        r.again = true;
    }
    memory->copying = copying;

    for (size_t i = 0; i < old.size(); ++i) {
        if (seen[i]) continue;
        const std::wstring key = Key(old[i].exe);
        auto renamed = std::find_if(items.begin(), items.end(), [&](const Item& n) {
            return n.from < 0 && n.g.size == old[i].size && n.g.time == old[i].time;
        });
        if (renamed != items.end() && !pinned.count((int)i)) {
            renamed->from = (int)i;
            if (renamed->g.profile == old[i].profile) {  // what is known of it still holds until it is read again
                renamed->g.localVersion = old[i].localVersion;
                renamed->g.latestVersion = old[i].latestVersion;
                renamed->g.noRelease = old[i].noRelease;
                renamed->g.asked = old[i].asked;
                renamed->g.updateBlock = old[i].updateBlock;
                renamed->g.checked = old[i].checked;
                if (renamed->g.plain != games::Plain::No && old[i].plain != games::Plain::No)
                    renamed->g.plain = old[i].plain, renamed->g.note = old[i].note;
            }
            memory->gone.erase(key);
            r.changed = true;
            r.log.push_back("renamed: " + util::N(old[i].exe) + " -> " + Describe(renamed->g));
            continue;
        }
        auto gone = memory->gone.find(key);
        if (!pinned.count((int)i) && gone != memory->gone.end() && now - gone->second >= 2500) {
            memory->gone.erase(gone);
            r.changed = true;
            r.log.push_back("removed: " + Describe(old[i]));
            continue;
        }
        if (gone == memory->gone.end()) memory->gone[key] = now;
        r.again = true;
        items.push_back({old[i], (int)i, false});
    }

    for (const auto& n : items)
        if (n.from < 0) {
            r.changed = true;
            r.added.push_back(n.g.name);
            r.log.push_back("added: " + Describe(n.g));
        }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return games::CardOrder(a.g, b.g); });
    r.where.assign(old.size(), -1);
    for (size_t k = 0; k < items.size(); ++k) {
        if (items[k].from >= 0) r.where[items[k].from] = (int)k;
        if (items[k].fresh) r.fresh.push_back((int)k);
        r.games.push_back(items[k].g);
    }
    return r;
}

void Watch(const std::wstring& folder, HWND wnd, UINT msg) {
    static std::mutex lock;
    static std::set<std::wstring> watched;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (!watched.insert(Key(folder)).second) return;
    }
    std::thread([folder, wnd, msg] {
        struct Over {  // the folder went away, or cannot be watched: it may be asked again
            const std::wstring& folder;
            ~Over() {
                std::lock_guard<std::mutex> hold(lock);
                watched.erase(Key(folder));
            }
        } over{folder};
        HANDLE h = FindFirstChangeNotificationW(folder.c_str(), TRUE,
                                                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                                    FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_ATTRIBUTES);
        if (h == INVALID_HANDLE_VALUE) {
            util::Log("games folder: cannot be watched (" + std::to_string(GetLastError()) + "), only the hourly check");
            return;
        }
        while (WaitForSingleObject(h, INFINITE) == WAIT_OBJECT_0) {
            if (!PostMessageW(wnd, msg, 0, 0)) break;
            Sleep(1000);  // a copy changes the folder all the time: once a second is enough
            if (!FindNextChangeNotification(h)) break;
        }
        FindCloseChangeNotification(h);
    }).detach();
}

}  // namespace rescan

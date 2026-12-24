// The rules of a quest chain, without any access to the game.
#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace chains {
// What a visitor needs before a giver hands out one quest.
struct Gate {
    int min_level = 0;
    const void* after_giver = nullptr;  // null when no other quest is required
    int after_slot = 0;                 // position of the required quest at its giver
    int after_max_level = 0;            // highest level that can still take the required quest
};
// A visitor finishes the quests of one giver in order, so one number holds the whole progress.
struct Progress {
    const void* giver = nullptr;
    int completed = -1;  // -1: the visitor knows the giver and has taken no quest yet
};
// The game offers a quest only to visitors between low and high. A minimum level at or below low changes nothing (0),
// and one above high would close the quest for everybody.
inline int useful_level(int level, int low, int high) { return level > low ? std::min(level, std::max(low, high)) : 0; }
// A visitor who has outgrown the required quest can never finish it. The chain lets them pass.
inline bool open(const Gate& gate, int level, const std::vector<Progress>& known) {
    if (level < gate.min_level) return false;
    if (!gate.after_giver || level > gate.after_max_level) return true;
    return std::any_of(known.begin(), known.end(),
                       [&](const Progress& row) { return row.giver == gate.after_giver && row.completed > gate.after_slot; });
}

// A quest in the world with the quests that come before it, as indices into the same list or -1.
struct Link {
    int previous = -1;  // the quest before it at the same giver
    int after = -1;     // the quest its rule requires
};
// True when `quest` can only start after `target`. A rule that closes such a circle would lock both.
inline bool depends_on(const std::vector<Link>& links, int quest, int target) {
    std::vector<char> seen(links.size());
    std::vector<int> open_list{quest};
    while (!open_list.empty()) {
        const int current = open_list.back();
        open_list.pop_back();
        if (current < 0 || size_t(current) >= links.size() || seen[size_t(current)]) continue;
        if (current == target) return true;
        seen[size_t(current)] = 1;
        open_list.push_back(links[size_t(current)].previous);
        open_list.push_back(links[size_t(current)].after);
    }
    return false;
}

// What the level cleanup of the game must leave alone.
struct Kept {
    bool running = true;   // unfinished quests that the visitor has outgrown
    bool finished = true;  // the memory of finished quests, so nobody repeats them
};
inline bool keeps(const Kept& kept, int completed, bool instance_running) {
    return (kept.running && completed >= 0 && instance_running) || (kept.finished && completed > 0);
}
}

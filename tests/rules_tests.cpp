#include "../src/rules.h"
#include <cstdio>

static int failures = 0;
static void check(bool value, const char* what) {
    if (value) return;
    ++failures;
    std::printf("failed: %s\n", what);
}

int main() {
    using namespace chains;
    int first = 0, second = 0;
    const Gate free;
    check(open(free, 1, {}), "a quest without a rule is open");

    Gate level;
    level.min_level = 5;
    check(!open(level, 4, {}), "below the minimum level");
    check(open(level, 5, {}), "at the minimum level");

    Gate after;
    after.after_giver = &first;
    after.after_slot = 1;
    after.after_max_level = 10;
    check(!open(after, 3, {}), "the visitor does not know the required giver");
    check(!open(after, 3, {{&first, -1}}), "the visitor only knows the required giver");
    check(!open(after, 3, {{&first, 1}}), "the visitor works on the required quest");
    check(open(after, 3, {{&first, 2}}), "the visitor finished the required quest");
    check(!open(after, 3, {{&second, 5}}), "progress at another giver does not count");
    check(!open(after, 10, {}), "the required quest is still possible");
    check(open(after, 11, {}), "the visitor has outgrown the required quest");

    // Giver A has quests 0 and 1, giver B has quest 2, giver C has quest 3.
    std::vector<Link> links{{-1, -1}, {0, -1}, {-1, 1}, {-1, 2}};
    check(depends_on(links, 3, 0), "a chain passes through the order at a giver");
    check(!depends_on(links, 0, 3), "the first quest depends on nothing");
    links[0].after = 3;
    check(depends_on(links, 0, 0), "a quest reaches itself");
    check(!depends_on(links, 3, 9), "a circle in the list ends the search");

    check(keeps({true, true}, 0, true), "an unfinished quest stays");
    check(!keeps({false, true}, 0, true), "an unfinished quest goes when the setting is off");
    check(keeps({false, true}, 1, false), "finished quests stay in memory");
    check(!keeps({true, false}, 1, false), "finished quests are forgotten when the setting is off");
    check(!keeps({true, true}, -1, false), "a giver without a taken quest stays with the game");

    check(useful_level(4, 3, 6) == 4, "a level inside the range counts");
    check(useful_level(3, 3, 6) == 0, "the lowest level of the range changes nothing");
    check(useful_level(9, 3, 6) == 6, "a level above the range stops at its end");
    check(useful_level(2, 1, 1) <= 1, "a quest for one level stays reachable");
    if (!failures) std::printf("ok\n");
    return failures;
}

// Quest chains: a giver hands out a quest only after the visitor finished another one or reached a level.
#include "mt2fw/plugin.h"
#include "native_routes.h"
#include "rules.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <nlohmann/json.hpp>

namespace chains {
namespace {
using Json = nlohmann::json;
constexpr const char* mod_id = "doodesch.quest-chains";

// Layout of MT2.exe, Steam build 26719430.
namespace game {
constexpr uintptr_t npc_vtable = 0x1748d20, quest_vtable = 0x1750fb0, toon_vtable = 0x174b230;
constexpr uintptr_t selection_manager = 0x13eb630, selection_vtable = 0x1726970;
constexpr size_t selected_objects = 0x28;
constexpr uintptr_t quest_manager = 0x13eb410, min_level = 0x4dc080, max_level = 0x4dc0e0;
constexpr uintptr_t character_types = 0x13eb7a0, find_character_type = 0x9f4a0;
constexpr int monster_types = 1;
constexpr size_t goal_monster_type = 0x2d0, character_type_name = 0xa8;  // virtual functions
struct Pin {
    uintptr_t rva;
    size_t length;
    const char* sha256;
};
constexpr Pin pins[] = {
    {min_level, 88, "00f990fdeeda98ec204ce30d983d756b1c25f9b3d372f5ec66cba75a499bb54f"},
    {max_level, 88, "a6bca1c0d307b5b00ca672b9b7967d93812b0ca2ef55a954e6ffe51f36a2ba8c"},
    {find_character_type, 39, "6c2580bee3659a900464da6d3605b5e2bd13f23760663ba4c6bc24ba909dd0cd"},
};
// Actor
constexpr size_t uid = 0x18, name = 0x38, position = 0x110, region = 0x178;
constexpr size_t region_name = 0x810, region_id = 0x834;
// Quest giver
constexpr size_t npc_type = 0x80c, npc_quests = 0x868;
// Quest
constexpr size_t quest_action = 0x78, quest_owner = 0xb8, quest_owner_proxy = 0xc0, quest_goal = 0xf0, quest_goal_proxy = 0xf8;
constexpr int no_action = 8;
// Visitor: the progress rows and the goals the visitor chooses from
constexpr size_t toon_level = 0x6f8, toon_progress = 0xaf8, toon_goals = 0xb28;
constexpr size_t row_giver = 0x40, row_giver_proxy = 0x48, row_completed = 0x50, row_quest = 0x98, row_quest_proxy = 0xa0, row_done = 0xae;
constexpr size_t goal_kind = 0x48, goal_giver = 0x130, goal_giver_proxy = 0x138;
constexpr int goal_get_quest = 7;
}
template <class T> T& at(const void* object, size_t offset) {
    return *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(object) + offset);
}
// A native array: data, count and capacity.
struct Array {
    void** data;
    int32_t count;
    int32_t capacity;
};
// A weak pointer of the game is dead when its proxy holds null.
void* weak(const void* object, size_t target, size_t proxy) {
    void** const link = at<void**>(object, proxy);
    return link && *link ? at<void*>(object, target) : nullptr;
}
std::string text(const void* object, size_t offset) {
    const auto* const data = at<const char*>(object, offset);
    const auto size = at<size_t>(object, offset + 8);
    return data && size <= 4096 ? std::string(data, size) : std::string();
}

using Collect = uint32_t (*)(void*, void*);
using Goals = void* (*)(void*);
using Cleanup = void (*)(void*);
using Level = int32_t (*)(void*);
using FindType = void* (*)(void*, int32_t, uint32_t);
using TypeName = const void* (*)(void*);

const MT2FW_Host* host = nullptr;
MT2FW_MT2_RoutesV1 routes{};
uintptr_t image = 0;
Collect original_collect = nullptr;
Goals original_goals = nullptr;
Cleanup original_cleanup = nullptr;
uint64_t subscriptions[4]{};

// What the visitors see. The game thread publishes a new one; a visitor may read it on any thread.
struct Closed {
    uint64_t uid = 0;
    std::vector<Gate> gates;  // one for each quest of the giver
};
struct Snapshot {
    std::unordered_map<const void*, Closed> givers;
    std::vector<const void*> required;  // givers whose finished quests open others
    Kept kept;
};
std::atomic<std::shared_ptr<const Snapshot>> published;
std::atomic<uint64_t> refused{0}, hidden{0}, resumed{0}, saved_rows{0};

std::vector<Progress> progress_of(const void* toon) {
    const auto& rows = at<Array>(toon, game::toon_progress);
    std::vector<Progress> known;
    known.reserve(size_t(std::max(rows.count, 0)));
    for (int32_t i = 0; i < rows.count; ++i)
        if (const void* const giver = weak(rows.data[i], game::row_giver, game::row_giver_proxy))
            known.push_back({giver, at<int32_t>(rows.data[i], game::row_completed)});
    return known;
}
const Closed* find(const Snapshot& snapshot, const void* giver) {
    const auto found = snapshot.givers.find(giver);
    return found != snapshot.givers.end() && at<uint64_t>(giver, game::uid) == found->second.uid ? &found->second : nullptr;
}
// The quest that this giver would hand to the visitor next.
bool next_is_open(const Closed& closed, const void* giver, int level, const std::vector<Progress>& known) {
    size_t slot = 0;
    for (const auto& row : known)
        if (row.giver == giver) slot = size_t(std::max(row.completed, 0));
    return slot >= closed.gates.size() || open(closed.gates[slot], level, known);
}

uint32_t collect(void* toon, void* giver) {
    if (const auto snapshot = published.load(); snapshot && giver) {
        const auto* const closed = find(*snapshot, giver);
        if (closed && !next_is_open(*closed, giver, at<int32_t>(toon, game::toon_level), progress_of(toon))) {
            ++refused;
            return 0;
        }
    }
    return original_collect(toon, giver);
}

// The game sends a visitor back to a giver only for the first quest, because it hands out the next one
// together with the reward. A quest that was closed at that moment needs the trip again.
void* goals(void* toon) {
    const auto snapshot = published.load();
    if (!snapshot || snapshot->givers.empty()) return original_goals(toon);
    const auto level = at<int32_t>(toon, game::toon_level);
    const auto known = progress_of(toon);
    std::vector<std::pair<void*, int32_t>> waiting;
    const auto rows = at<Array>(toon, game::toon_progress);
    for (int32_t i = 0; i < rows.count; ++i) {
        void* const row = rows.data[i];
        const void* const giver = weak(row, game::row_giver, game::row_giver_proxy);
        const auto* const closed = giver ? find(*snapshot, giver) : nullptr;
        const auto completed = at<int32_t>(row, game::row_completed);
        if (!closed || completed <= 0 || size_t(completed) >= closed->gates.size()) continue;
        const bool running = weak(row, game::row_quest, game::row_quest_proxy) && !at<uint8_t>(row, game::row_done);
        if (!running && open(closed->gates[size_t(completed)], level, known)) waiting.emplace_back(row, completed);
    }
    for (const auto& [row, completed] : waiting) at<int32_t>(row, game::row_completed) = -1;
    void* const result = original_goals(toon);
    for (const auto& [row, completed] : waiting) at<int32_t>(row, game::row_completed) = completed;
    resumed += waiting.size();

    auto& list = at<Array>(toon, game::toon_goals);
    int32_t count = 0;
    for (int32_t i = 0; i < list.count; ++i) {
        void* const goal = list.data[i];
        const void* const giver = goal && at<int32_t>(goal, game::goal_kind) == game::goal_get_quest
                                      ? weak(goal, game::goal_giver, game::goal_giver_proxy)
                                      : nullptr;
        const auto* const closed = giver ? find(*snapshot, giver) : nullptr;
        if (closed && !next_is_open(*closed, giver, level, known)) {
            using Delete = void (*)(void*);
            at<Delete*>(goal, 0)[1](goal);
            ++hidden;
        } else {
            list.data[count++] = goal;
        }
    }
    for (int32_t i = count; i < list.count; ++i) list.data[i] = nullptr;
    list.count = count;
    return result;
}

bool is_running(const void* row) {
    const void* const quest = weak(row, game::row_quest, game::row_quest_proxy);
    return quest && !at<uint8_t>(row, game::row_done) && at<int32_t>(quest, game::quest_action) != game::no_action &&
           weak(quest, game::quest_goal, game::quest_goal_proxy) && weak(quest, game::quest_owner, game::quest_owner_proxy);
}
// The game removes each row it finds, so the rows to keep leave the list during the original call.
void cleanup(void* toon) {
    const auto snapshot = published.load();
    if (!snapshot) return original_cleanup(toon);
    auto& rows = at<Array>(toon, game::toon_progress);
    std::vector<void*> kept;
    int32_t count = 0;
    for (int32_t i = 0; i < rows.count; ++i) {
        void* const row = rows.data[i];
        const void* const giver = weak(row, game::row_giver, game::row_giver_proxy);
        auto wanted = snapshot->kept;
        wanted.finished |= std::find(snapshot->required.begin(), snapshot->required.end(), giver) != snapshot->required.end();
        if (giver && keeps(wanted, at<int32_t>(row, game::row_completed), is_running(row)))
            kept.push_back(row);
        else
            rows.data[count++] = row;
    }
    rows.count = count;
    original_cleanup(toon);
    // The original only shortens the list, so the rows fit into the storage they came from.
    for (void* const row : kept) rows.data[rows.count++] = row;
    saved_rows += kept.size();
}

struct Hook {
    const char* target;
    void* detour;
    void** original;
    bool prepared = false, enabled = false;
};
Hook hooks[] = {
    {"quest.visitor.collect.3f1020", reinterpret_cast<void*>(&collect), reinterpret_cast<void**>(&original_collect)},
    {"quest.visitor.goals.3f11b0", reinterpret_cast<void*>(&goals), reinterpret_cast<void**>(&original_goals)},
    {"quest.visitor.level_cleanup.3efc50", reinterpret_cast<void*>(&cleanup), reinterpret_cast<void**>(&original_cleanup)},
};

// Everything below runs in framework callbacks on the game thread.
struct Place {
    std::string giver;
    int region = -1;
    float x = 0, z = 0;
    int slot = 0;
    std::string quest;
};
struct Quest {
    void* object = nullptr;
    void* giver = nullptr;
    uint64_t giver_uid = 0;
    Place place;
    std::string region;
    std::string title;  // the name as the game shows it
    int low = 0, high = 0;
};
// A rule names its quests by place, because the game gives every object a new address and UID on load.
struct Target {
    Place place;
    void* object = nullptr;  // null while the quest does not exist
    uint64_t giver_uid = 0;
};
struct Rule {
    Target quest;
    std::optional<Target> after;
    int min_level = 0;
};
std::vector<Quest> quests;  // the quests of a giver are neighbours, in their order
std::vector<Rule> rules;
Json stored = Json::array();
Kept kept;
bool world_open = false, blocked = false, window_open = false;
uint64_t next_check = 0, next_report = 0;
std::string last_failure, last_report, search, pick_search;
void *selected_giver = nullptr, *picking = nullptr;
void* world_selection = nullptr;  // the quest giver that the player selected in the game
bool tab_added = false, tab_rows = false;  // rows exist in the Quests tab of the game; they work in this world
Json tab_state;

Json request(const char* operation, const Json& arguments) {
    static std::vector<char> output(4 * 1024 * 1024);  // the smallest buffer the framework accepts
    const auto encoded = arguments.dump(-1, ' ', false, Json::error_handler_t::replace);
    const auto length = host->request(host->context, operation, encoded.c_str(), output.data(), output.size());
    if (!length || length > output.size()) throw std::runtime_error(std::string("No framework response for ") + operation);
    const auto response = Json::parse(output.data(), output.data() + length - 1);
    if (!response.value("ok", false)) throw std::runtime_error(std::string(operation) + ": " + response.value("error", std::string("failed")));
    return response.at("result");
}
void log(const char* level, const std::string& message) {
    try {
        request("log", {{"level", level}, {"message", message}});
    } catch (const std::exception& error) {
        OutputDebugStringA(("error: Quest Chains: " + message + "; log failed: " + error.what() + "\n").c_str());
    }
}
// A cause that repeats every update is written once.
void failure(const std::string& cause) {
    if (cause == last_failure) return;
    last_failure = cause;
    log("error", cause);
}

std::string sha256(const void* data, size_t length) {
    unsigned char hash[32]{};
    const auto status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(data)), ULONG(length), hash, sizeof hash);
    if (status < 0) throw std::runtime_error("SHA-256 failed: " + std::to_string(status));
    std::string result;
    for (const auto byte : hash) {
        result += "0123456789abcdef"[byte >> 4];
        result += "0123456789abcdef"[byte & 15];
    }
    return result;
}
// The framework names the hook targets only in the supported game build, so they need no pin here.
void prepare() {
    image = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& pin : game::pins)
        if (sha256(reinterpret_cast<const void*>(image + pin.rva), pin.length) != pin.sha256)
            throw std::runtime_error("This MT2.exe build is not supported. Quest chains stay off");
    const auto framework = GetModuleHandleW(L"MT2Framework.dll");
    const auto query = framework ? reinterpret_cast<MT2FW_MT2_QueryRoutesFn>(GetProcAddress(framework, "MT2FW_MT2_QueryRoutes")) : nullptr;
    if (!query) throw std::runtime_error("MT2 Mod Framework has no native routes");
    if (const auto result = query(host, MT2FW_MT2_ROUTES_VERSION, &routes, sizeof routes); result != MT2FW_MT2_OK) {
        routes = {};
        throw std::runtime_error("Native routes refused: " + std::to_string(result));
    }
}
void uninstall() {
    published.store(nullptr);
    bool removed = false, stuck = false;
    for (auto& hook : hooks) {
        if (!hook.prepared) continue;
        MT2FW_MT2_RouteReceipt receipt{};
        receipt.size = sizeof receipt;
        if (const auto result = routes.hook_remove(routes.context, hook.target, &receipt); result != MT2FW_MT2_OK) {
            log("error", std::string("Removal of hook ") + hook.target + " refused: " + std::to_string(result) + " " + receipt.cause);
            stuck = true;
        } else {
            hook.prepared = hook.enabled = false;
            removed = true;
        }
    }
    if (removed && !stuck) log("info", "Quest chains are off");
}
void install() {
    if (!routes.context) prepare();
    bool added = false;
    for (auto& hook : hooks) {
        if (hook.enabled) continue;
        MT2FW_MT2_RouteReceipt receipt{};
        receipt.size = sizeof receipt;
        auto result = MT2FW_MT2_OK;
        if (!hook.prepared) {
            result = routes.hook_prepare(routes.context, hook.target, hook.detour, &receipt);
            if (result == MT2FW_MT2_OK) {
                *hook.original = reinterpret_cast<void*>(receipt.trampoline);
                hook.prepared = true;
            }
        }
        if (result == MT2FW_MT2_OK) result = routes.hook_enable(routes.context, hook.target, &receipt);
        if (result != MT2FW_MT2_OK) {
            const std::string cause = receipt.cause;
            uninstall();
            throw std::runtime_error(std::string("Hook ") + hook.target + " refused: " + std::to_string(result) +
                                     (result == MT2FW_MT2_UNAVAILABLE ? ", install MT2 Mod Framework 0.8.0 or later " : " ") + cause);
        }
        hook.enabled = true;
        added = true;
    }
    if (added) log("info", "Quest chains are on");
}
bool singleplayer() {
    return request("patches.status", Json::object()).at("authority").at("api.time.set").at("allowed").get<bool>();
}

// A quest name can hold a placeholder for the monster type of its target. The game fills it the same way.
constexpr std::string_view monster_placeholder = "{monstertypename}";
std::string title(const Place& place, const std::string& monster = "monster") {
    auto name = place.quest.empty() ? std::string("Unnamed quest") : place.quest;
    if (const auto start = name.find(monster_placeholder); start != std::string::npos) name.replace(start, monster_placeholder.size(), monster);
    return name;
}
std::string monster_of(const void* quest) {
    void* const goal = weak(quest, game::quest_goal, game::quest_goal_proxy);
    void* const types = *reinterpret_cast<void**>(image + game::character_types);
    if (!goal || !types) return "monster";
    const auto type = reinterpret_cast<uint32_t (*)(void*)>(at<uintptr_t>(at<void*>(goal, 0), game::goal_monster_type))(goal);
    void* const found = reinterpret_cast<FindType>(image + game::find_character_type)(types, game::monster_types, type);
    if (!found) return "monster";
    const auto name = text(reinterpret_cast<TypeName>(at<uintptr_t>(at<void*>(found, 0), game::character_type_name))(found), 0);
    return name.empty() ? "monster" : name;
}
void read_quests() {
    quests.clear();
    const void* const manager = *reinterpret_cast<void**>(image + game::quest_manager);
    if (!manager) return;
    const auto& all = at<Array>(manager, 0x30);
    std::vector<void*> givers;
    for (int32_t i = 0; i < all.count; ++i) {
        void* const quest = all.data[i];
        if (!quest || at<uintptr_t>(quest, 0) != image + game::quest_vtable) continue;
        void* const giver = weak(quest, game::quest_owner, game::quest_owner_proxy);
        if (!giver || at<uintptr_t>(giver, 0) != image + game::npc_vtable || at<int32_t>(giver, game::npc_type) != 0) continue;
        if (std::find(givers.begin(), givers.end(), giver) == givers.end()) givers.push_back(giver);
    }
    for (void* const giver : givers) {
        const void* const region = at<void*>(giver, game::region);
        const auto& own = at<Array>(giver, game::npc_quests);
        for (int32_t slot = 0; slot < own.count; ++slot) {
            Quest row;
            row.object = own.data[slot];
            row.giver = giver;
            row.giver_uid = at<uint64_t>(giver, game::uid);
            row.place = {text(giver, game::name), region ? at<int32_t>(region, game::region_id) : -1, at<float>(giver, game::position),
                         at<float>(giver, game::position + 8), slot, text(row.object, game::name)};
            row.region = region ? text(region, game::region_name) : std::string();
            row.title = row.place.quest.find(monster_placeholder) == std::string::npos ? title(row.place) : title(row.place, monster_of(row.object));
            row.low = reinterpret_cast<Level>(image + game::min_level)(row.object);
            row.high = reinterpret_cast<Level>(image + game::max_level)(row.object);
            quests.push_back(std::move(row));
        }
    }
}
const Quest* quest_at(const void* object) {
    const auto found = std::find_if(quests.begin(), quests.end(), [&](const Quest& row) { return row.object == object; });
    return object && found != quests.end() ? &*found : nullptr;
}
// The quest of the nearest giver with the same name, region and quest name; its old position in the list wins.
const Quest* locate(const Place& place) {
    const Quest* best = nullptr;
    double best_distance = 0;
    for (const auto& row : quests) {
        if (row.place.giver != place.giver || row.place.region != place.region || row.place.quest != place.quest) continue;
        const double distance = std::hypot(row.place.x - place.x, row.place.z - place.z) + (row.place.slot == place.slot ? 0 : 0.01);
        if (best && distance >= best_distance) continue;
        best = &row;
        best_distance = distance;
    }
    return best;
}
// Follows a living quest through a rename or a move, and finds it again after a load or an undo.
void follow(Target& target) {
    const auto* found = quest_at(target.object);
    if (found && found->giver_uid != target.giver_uid) found = nullptr;
    if (!found) found = locate(target.place);
    target.object = found ? found->object : nullptr;
    target.giver_uid = found ? found->giver_uid : 0;
    if (found) target.place = found->place;
}

Json to_json(const Place& place) {
    return {{"giver", place.giver}, {"region", place.region}, {"x", place.x}, {"z", place.z}, {"slot", place.slot}, {"quest", place.quest}};
}
Place to_place(const Json& row) {
    return {row.at("giver"), row.at("region"), row.at("x"), row.at("z"), row.at("slot"), row.at("quest")};
}
void load_rules() {
    rules.clear();
    stored = request("storage.get", {{"key", "rules"}, {"default", Json::array()}, {"scope", "world"}});
    for (const auto& row : stored) {
        Rule rule;
        rule.quest.place = to_place(row.at("quest"));
        rule.min_level = row.at("min_level");
        if (row.contains("after")) rule.after = Target{to_place(row.at("after"))};
        rules.push_back(std::move(rule));
    }
}
void store_rules() {
    Json next = Json::array();
    for (const auto& rule : rules) {
        Json row = {{"quest", to_json(rule.quest.place)}, {"min_level", rule.min_level}};
        if (rule.after) row["after"] = to_json(rule.after->place);
        next.push_back(std::move(row));
    }
    if (next == stored) return;
    request("storage.set", {{"key", "rules"}, {"value", next}, {"scope", "world"}});
    stored = std::move(next);
}

Rule* rule_of(const void* object) {
    const auto found = std::find_if(rules.begin(), rules.end(), [&](const Rule& rule) { return object && rule.quest.object == object; });
    return found != rules.end() ? &*found : nullptr;
}
void publish() {
    auto next = std::make_shared<Snapshot>();
    next->kept = kept;
    size_t active = 0;
    for (const auto& rule : rules) {
        const auto* const quest = quest_at(rule.quest.object);
        if (!quest) continue;
        const auto* const after = rule.after ? quest_at(rule.after->object) : nullptr;
        if (!after && !rule.min_level) continue;
        ++active;
        auto& closed = next->givers[quest->giver];
        closed.uid = quest->giver_uid;
        closed.gates.resize(size_t(at<Array>(quest->giver, game::npc_quests).count));
        auto& gate = closed.gates[size_t(quest->place.slot)];
        gate.min_level = useful_level(rule.min_level, quest->low, quest->high);
        if (after) {
            gate.after_giver = after->giver;
            gate.after_slot = after->place.slot;
            gate.after_max_level = after->high;
            next->required.push_back(after->giver);
        }
    }
    published.store(std::move(next));
    const auto now = GetTickCount64();
    if (now < next_report) return;
    next_report = now + 60000;
    const auto report = std::to_string(quests.size()) + " quests, " + std::to_string(active) + " of " + std::to_string(rules.size()) +
                        " rules active, " + std::to_string(hidden) + " trips to closed quests avoided, " + std::to_string(refused) +
                        " pickups refused, " + std::to_string(resumed) + " trips resumed, " + std::to_string(saved_rows) + " quest records kept";
    if (report == last_report) return;
    last_report = report;
    log("info", report);
}
void refresh() {
    read_quests();
    for (auto& rule : rules) {
        follow(rule.quest);
        if (rule.after) follow(*rule.after);
    }
    store_rules();
    publish();
}

// The only quest giver among the objects that the player selected in the world.
void* giver_in_world() {
    const void* const manager = *reinterpret_cast<void**>(image + game::selection_manager);
    if (!manager || at<uintptr_t>(manager, 0) != image + game::selection_vtable) return nullptr;
    const auto& selected = at<Array>(manager, game::selected_objects);
    if (selected.count != 1) return nullptr;
    const auto found = std::find_if(quests.begin(), quests.end(), [&](const Quest& row) { return row.giver == selected.data[0]; });
    return found != quests.end() ? found->giver : nullptr;
}
// A click on a quest giver in the world does the same as a click in the list.
void follow_world() {
    void* const giver = giver_in_world();
    if (giver == std::exchange(world_selection, giver) || !giver) return;
    if (quest_at(picking)) {
        if (quest_at(picking)->giver != giver) pick_search = text(giver, game::name);
    } else {
        selected_giver = giver;
    }
}

// The window. Its state changes here take effect at the next update.
std::string name_or(const std::string& name, const char* fallback) { return name.empty() ? fallback : name; }
std::string title_of(const Target& target) {
    const auto* const quest = quest_at(target.object);
    return quest ? quest->title : title(target.place);
}
std::string levels(const Quest& quest) {
    return quest.low == quest.high ? "level " + std::to_string(quest.low) : "levels " + std::to_string(quest.low) + "-" + std::to_string(quest.high);
}
bool matches(const Quest& quest, const std::string& filter) {
    const auto lower = [](std::string value) {
        for (auto& letter : value)
            if (letter >= 'A' && letter <= 'Z') letter = char(letter + 32);
        return value;
    };
    const auto wanted = lower(filter);
    for (const auto* field : {&quest.place.giver, &quest.title, &quest.region})
        if (lower(*field).find(wanted) != std::string::npos) return true;
    return false;
}
Json label(const std::string& value, const char* tone = "") { return {{"type", "text"}, {"text", value}, {"tone", tone}}; }
Json button(const std::string& id, const std::string& value, double width = 0) {
    return {{"type", "button"}, {"id", id}, {"text", value}, {"width", width}};
}
Json row_of(Json children) { return {{"type", "columns"}, {"children", std::move(children)}}; }
std::string id_of(const char* action, const void* object) { return std::string(action) + ":" + std::to_string(reinterpret_cast<uintptr_t>(object)); }

std::vector<Link> links() {
    std::vector<Link> result(quests.size());
    for (size_t i = 0; i < quests.size(); ++i) {
        if (i && quests[i - 1].giver == quests[i].giver) result[i].previous = int(i) - 1;
        const auto* const rule = rule_of(quests[i].object);
        const auto* const after = rule && rule->after ? quest_at(rule->after->object) : nullptr;
        if (after) result[i].after = int(after - quests.data());
    }
    return result;
}
constexpr size_t most_rows = 40;

void chain_overview(Json& children) {
    constexpr size_t most_chains = 20;
    size_t chains = 0;
    children.push_back(label("Quests that wait for another giver", "heading"));
    for (const auto& rule : rules) {
        const auto* const later = quest_at(rule.quest.object);
        const auto* const first = rule.after ? quest_at(rule.after->object) : nullptr;
        if (!later || !first || ++chains > most_chains) continue;
        children.push_back({{"type", "selectable"}, {"id", id_of("show", later->object)}, {"title", first->title + "  >  " + later->title},
                            {"subtitle", name_or(first->place.giver, "Unnamed giver") + ", " + name_or(first->region, "Unnamed region") + "  >  " +
                                             name_or(later->place.giver, "Unnamed giver") + ", " + name_or(later->region, "Unnamed region")}});
    }
    if (!chains) children.push_back(label("None yet.", "muted"));
    if (chains > most_chains) children.push_back(label(std::to_string(chains - most_chains) + " more", "muted"));
    children.push_back(label("Since the game started: " + std::to_string(saved_rows) + " quests kept after level-ups, " + std::to_string(hidden) + " trips to closed quests avoided", "muted"));
    children.push_back({{"type", "separator"}});
}
// The window shows one page at a time, straight in its root panel, so it needs only one scrollbar.
void giver_page(Json& children) {
    chain_overview(children);
    children.push_back(label("Quest givers", "heading"));
    children.push_back(label("Click a quest giver in the world or choose one here.", "muted"));
    children.push_back({{"type", "input"}, {"id", "search"}, {"hint", "Search giver, quest or region"}, {"value", search}});
    size_t shown = 0, found = 0;
    for (size_t i = 0; i < quests.size();) {
        size_t end = i;
        bool match = false;
        size_t with_rule = 0;
        for (; end < quests.size() && quests[end].giver == quests[i].giver; ++end) {
            match |= matches(quests[end], search);
            with_rule += rule_of(quests[end].object) != nullptr;
        }
        if (match && ++found && shown < most_rows) {
            ++shown;
            auto detail = name_or(quests[i].region, "Unnamed region") + ", " + std::to_string(end - i) + (end - i == 1 ? " quest" : " quests");
            if (with_rule) detail += ", " + std::to_string(with_rule) + (with_rule == 1 ? " rule" : " rules");
            children.push_back({{"type", "selectable"}, {"id", id_of("giver", quests[i].giver)}, {"title", name_or(quests[i].place.giver, "Unnamed giver")},
                                {"subtitle", detail}});
        }
        i = end;
    }
    if (!found) children.push_back(label(quests.empty() ? "This world has no quests yet." : "No match.", "muted"));
    if (found > shown) children.push_back(label(std::to_string(found - shown) + " more. Use the search.", "muted"));
}
void quest_editor(Json& children, const Quest& quest) {
    const auto* const rule = rule_of(quest.object);
    const bool chained = rule && rule->after;
    const int level = rule ? useful_level(rule->min_level, quest.low, quest.high) : 0;
    std::string opens = "No condition";
    if (chained) {
        opens = std::string(quest.place.slot ? "Follows the quest above and waits for: " : "Waits for: ") + title_of(*rule->after) + " from " + name_or(rule->after->place.giver, "Unnamed giver");
        if (!quest_at(rule->after->object)) opens += " (missing, so it does not count)";
    } else if (quest.place.slot) {
        opens = "Follows the quest above";
    }
    if (level) opens += ", from level " + std::to_string(level);
    const auto action = [&](const char* name, const char* text, double width, bool enabled = true) {
        auto result = button(id_of(name, quest.object), text, width);
        result["disabled"] = !enabled;
        return result;
    };
    // Each quest takes two lines, so the usual five quests of a giver fit without scrolling.
    auto head = Json::array({label(std::to_string(quest.place.slot + 1) + ". " + quest.title + " (" + levels(quest) + ")")});
    if (chained) head.push_back(action("free", "Stop waiting", 150));
    head.push_back(action("pick", chained ? "Wait for another quest" : "Wait for a quest", 230));
    children.push_back(row_of(std::move(head)));
    auto state = Json::array({label(opens, chained || level ? "success" : "muted")});
    // The target sets the level range, so a quest for a single level has nothing to choose.
    if (quest.low < quest.high) {
        state.push_back(action("less", "Start level -", 140, level > 0));
        state.push_back(action("more", "Start level +", 140, std::max(level, quest.low) < quest.high));
    }
    children.push_back(state.size() == 1 ? std::move(state[0]) : row_of(std::move(state)));
    children.push_back({{"type", "separator"}});
}
void quest_page(Json& children) {
    children.push_back(button("back", "Back", 90));
    bool first = true;
    for (const auto& quest : quests) {
        if (quest.giver != selected_giver) continue;
        if (std::exchange(first, false)) children.push_back(label(name_or(quest.place.giver, "Unnamed giver") + ", " + name_or(quest.region, "Unnamed region"), "heading"));
        quest_editor(children, quest);
    }
    if (first) children.push_back(label("This quest giver no longer exists.", "muted"));
}
void pick_page(Json& children, const Quest& quest) {
    children.push_back(button("cancel", "Back", 90));
    children.push_back(label(quest.title + " waits for which quest?", "heading"));
    children.push_back({{"type", "input"}, {"id", "pick_search"}, {"hint", "Search giver, quest or region"}, {"value", pick_search}});
    const auto graph = links();
    const int target = int(&quest - quests.data());
    size_t shown = 0, found = 0;
    std::vector<size_t> order(quests.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_partition(order.begin(), order.end(), [&](size_t i) { return quests[i].place.region == quest.place.region; });
    for (const auto i : order) {
        const auto& other = quests[i];
        if (other.giver == quest.giver || !matches(other, pick_search) || depends_on(graph, int(i), target)) continue;
        if (++found > most_rows) continue;
        ++shown;
        children.push_back({{"type", "selectable"}, {"id", id_of("choose", other.object)}, {"title", other.title},
                            {"subtitle", name_or(other.place.giver, "Unnamed giver") + ", " + name_or(other.region, "Unnamed region") + ", " + levels(other)}});
    }
    if (!found) children.push_back(label("No quest of another giver can come first.", "muted"));
    if (found > shown) children.push_back(label(std::to_string(found - shown) + " more. Use the search.", "muted"));
}

Rule& edit(const Quest& quest) {
    if (auto* const rule = rule_of(quest.object)) return *rule;
    rules.push_back({{quest.place, quest.object, quest.giver_uid}, {}, 0});
    return rules.back();
}
void click(const std::string& id) {
    if (id == "back") {
        selected_giver = nullptr;
        return;
    }
    if (id == "cancel") {
        picking = nullptr;
        return;
    }
    const auto split = id.find(':');
    if (split == std::string::npos) return log("warn", "Unknown button " + id);
    const auto action = id.substr(0, split);
    void* const object = reinterpret_cast<void*>(std::stoull(id.substr(split + 1)));
    if (action == "giver") {
        selected_giver = object;
        picking = nullptr;
        return;
    }
    const auto* const quest = quest_at(object);
    if (!quest) return log("warn", "The quest of button " + action + " no longer exists");
    if (action == "show") {
        selected_giver = quest->giver;
    } else if (action == "pick") {
        picking = object;
        pick_search.clear();
    } else if (action == "choose") {
        const auto* const later = quest_at(picking);
        if (!later) return log("warn", "The quest to change no longer exists");
        edit(*later).after = Target{quest->place, quest->object, quest->giver_uid};
        log("info", "Rule: " + later->title + " from " + later->place.giver + " opens after " + quest->title + " from " + quest->place.giver);
        picking = nullptr;
    } else if (action == "free") {
        edit(*quest).after.reset();
    } else if (action == "less" || action == "more") {
        auto& level = edit(*quest).min_level;
        level = useful_level(std::max(level, quest->low) + (action == "more" ? 1 : -1), quest->low, quest->high);
    }
    std::erase_if(rules, [](const Rule& rule) { return !rule.after && !rule.min_level; });
}
// Which quests of a giver wait for another giver, by their number in the list of the game.
std::string waiting_quests(uint64_t giver_uid) {
    std::string numbers;
    size_t count = 0;
    for (const auto& quest : quests) {
        const auto* const rule = quest.giver_uid == giver_uid ? rule_of(quest.object) : nullptr;
        if (!rule || !rule->after || !quest_at(rule->after->object)) continue;
        numbers += (count++ ? ", " : "") + std::to_string(quest.place.slot + 1);
    }
    if (!count) return "No quest waits for another giver";
    return (count == 1 ? "Quest " + numbers + " waits" : "Quests " + numbers + " wait") + " for another giver";
}
// A status line and a button in the Quests tab of the game. The tab has room for three rows of a mod, so the
// quests themselves are changed in the window of this mod.
void quests_tab() {
    if (!tab_rows) return;
    try {
        const auto shown = request("ui.rows", {{"place", "npc.quests"}, {"rows", tab_state}});
        if (!shown.at("available").get<bool>()) {
            tab_rows = false;
            return log("warn", "The Quests tab of the game differs. Open Quest Chains from the Mods window.");
        }
        if (!shown.at("visible").get<bool>()) return;
        const auto uid = std::stoull(shown.at("uid").get<std::string>());
        const auto quest = std::find_if(quests.begin(), quests.end(), [&](const Quest& row) { return row.giver_uid == uid; });
        const bool usable = !blocked && quest != quests.end();
        tab_state = {{"state", {{"visible", usable}, {"text", usable ? waiting_quests(uid) : ""}}}, {"open", {{"visible", usable}}}};
        if (!usable || shown.at("clicked").empty()) return;
        window_open = true;
        picking = nullptr;
        selected_giver = world_selection = quest->giver;
        log("info", "Opened from the Quests tab of " + quest->place.giver);
    } catch (const std::exception& error) {
        tab_rows = false;
        log("error", std::string("Quests tab: ") + error.what());
    }
}
void MT2FW_CALL on_render(void*, const char*, size_t) {
    if (world_open) quests_tab();
    try {
        if (request("ui.app", {{"id", "main"}, {"title", "Quest Chains"}}).at("open_requested").get<bool>()) {
            window_open = true;
            world_selection = nullptr;  // open at the giver that is selected now
        }
        if (!window_open) return;
        Json content = Json::array();
        if (!last_failure.empty()) content.push_back(label(last_failure, "error"));
        else if (!world_open) content.push_back(label("Load a world first.", "muted"));
        else if (blocked) content.push_back(label("Quest chains are off in co-op sessions.", "muted"));
        else {
            follow_world();
            if (const auto* const quest = quest_at(picking)) pick_page(content, *quest);
            else if (selected_giver) quest_page(content);
            else giver_page(content);
        }
        const auto result = request("ui.document", {{"document", {{"id", "main"}, {"title", "Quest Chains"}, {"width", 860}, {"height", 720},
                                                                  {"content", {{"type", "panel"}, {"id", "root"}, {"children", std::move(content)}}}}}});
        window_open = result.at("open").get<bool>();
        const auto values = result.value("values", Json::object());
        search = values.value("search", search);
        pick_search = values.value("pick_search", pick_search);
        for (const auto& id : result.value("clicked", Json::array())) {
            click(id.get<std::string>());
            next_check = 0;
        }
    } catch (const std::exception& error) {
        window_open = false;
        failure(std::string("Window: ") + error.what());
    }
}
void MT2FW_CALL on_update(void*, const char*, size_t) {
    const auto now = GetTickCount64();
    if (!world_open || now < next_check) return;
    next_check = now + 500;
    try {
        blocked = !singleplayer();
        if (blocked) return uninstall();
        kept.running = request("config.get", {{"key", "keep_quests"}}).get<bool>();
        kept.finished = request("config.get", {{"key", "quests_once"}}).get<bool>();
        install();
        refresh();
        last_failure.clear();
    } catch (const std::exception& error) {
        published.store(nullptr);
        next_check = now + 5000;
        failure(error.what());
    }
}
void close_world() {
    world_open = false;
    uninstall();
    quests.clear();
    rules.clear();
    stored = Json::array();
    selected_giver = picking = world_selection = nullptr;
}
void MT2FW_CALL on_world_leave(void*, const char*, size_t) { close_world(); }
void MT2FW_CALL on_world_ready(void*, const char*, size_t) {
    last_failure.clear();
    tab_rows = tab_added;
    tab_state = {{"state", {{"visible", false}}}, {"open", {{"visible", false}}}};
    try {
        load_rules();
        world_open = true;
        next_check = 0;
    } catch (const std::exception& error) {
        // Without this stop, the next change would overwrite rules that could not be read.
        close_world();
        failure(std::string("The rules of this world are unreadable: ") + error.what());
    }
}
void unsubscribe() {
    for (auto& subscription : subscriptions)
        if (subscription) host->unsubscribe(host->context, std::exchange(subscription, 0));
}
}
}

extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginQuery(MT2FW_PluginInfo* info) {
    if (!info || info->size < sizeof *info || info->abi_version != MT2FW_ABI_VERSION) return 0;
    info->id = chains::mod_id;
    info->version = CHAINS_VERSION;
    return 1;
}
extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginLoad(const MT2FW_Host* api) {
    using namespace chains;
    if (!api || api->size < sizeof *api || api->abi_version != MT2FW_ABI_VERSION) return 0;
    host = api;
    try {
        request("config.define", {{"key", "keep_quests"}, {"schema", {{"type", "boolean"}, {"default", true}, {"label", "Keep quests after a level-up"}, {"description", "A visitor finishes a running quest even after levelling past it."}}}});
        request("config.define", {{"key", "quests_once"}, {"schema", {{"type", "boolean"}, {"default", true}, {"label", "Never repeat a finished quest"}, {"description", "Visitors remember their finished quests after a level-up."}}}});
        tab_added = request("ui.add_rows", {{"place", "npc.quests"}, {"rows", {{{"id", "state"}, {"type", "text"}},
                                                                                 {{"id", "open"}, {"type", "button"}, {"text", "Quest Chains..."}}}}}).get<bool>();
        if (!tab_added) log("warn", "Other mods use all rows of the Quests tab. Open Quest Chains from the Mods window.");
        subscriptions[0] = host->subscribe(host->context, "update", on_update, nullptr);
        subscriptions[1] = host->subscribe(host->context, "render", on_render, nullptr);
        subscriptions[2] = host->subscribe(host->context, "world_ready", on_world_ready, nullptr);
        subscriptions[3] = host->subscribe(host->context, "world_leave", on_world_leave, nullptr);
        for (const auto subscription : subscriptions)
            if (!subscription) throw std::runtime_error("Event subscription failed");
        return 1;
    } catch (const std::exception& error) {
        failure(std::string("Load: ") + error.what());
        unsubscribe();
        host = nullptr;
        return 0;
    }
}
extern "C" MT2FW_EXPORT void MT2FW_CALL MT2FW_PluginShutdown() {
    using namespace chains;
    if (!host) return;
    unsubscribe();
    uninstall();
    host = nullptr;
}

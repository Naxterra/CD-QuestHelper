#include "qh_model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace nax::qh {

namespace {

constexpr float kPi = 3.14159265358979323846f;

char lower_ascii(char c) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

} // namespace

bool is_coord_nonzero(float x, float y, float z) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
        return false;
    }
    return (std::fabs(x) > 1.0f || std::fabs(z) > 1.0f) &&
           std::fabs(x) < 500000.0f && std::fabs(y) < 500000.0f && std::fabs(z) < 500000.0f;
}

bool is_exact_coord_source(CoordSource src) noexcept {
    return src == CoordSource::DirectMission ||
           src == CoordSource::StageStatic ||
           src == CoordSource::LiveWorldActor ||
           src == CoordSource::NpcSchedule;
}

float horizontal_distance(float x1, float z1, float x2, float z2) noexcept {
    const float dx = x2 - x1;
    const float dz = z2 - z1;
    return std::sqrt(dx * dx + dz * dz);
}

float compute_bearing_deg(float px, float pz, float tx, float tz) noexcept {
    const float dx = tx - px;
    const float dz = tz - pz;
    if (std::fabs(dx) < 1e-4f && std::fabs(dz) < 1e-4f) {
        return 0.0f;
    }
    // BlackSpace world coordinates: +Z = North, +X = East (Hernand Castle confirmed: Turnali timber ESE has +X, -Z).
    float rad = std::atan2(dx, dz);
    float deg = rad * (180.0f / kPi);
    if (deg < 0.0f) {
        deg += 360.0f;
    }
    return deg;
}

const char* bearing_to_compass(float bearing_deg) noexcept {
    static constexpr const char* kDirs[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    float norm = std::fmod(bearing_deg, 360.0f);
    if (norm < 0.0f) {
        norm += 360.0f;
    }
    const int idx = static_cast<int>(std::floor((norm + 22.5f) / 45.0f)) & 7;
    return kDirs[idx];
}

std::string format_distance(float meters) {
    if (!std::isfinite(meters) || meters < 0.0f) {
        return "--";
    }
    char buf[32];
    if (meters >= 1000.0f) {
        std::snprintf(buf, sizeof(buf), "%.2f km", meters / 1000.0f);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f m", meters);
    }
    return buf;
}

std::string format_elevation_delta(float player_y, float target_y) {
    if (!std::isfinite(player_y) || !std::isfinite(target_y)) {
        return {};
    }
    const float dy = target_y - player_y;
    if (std::fabs(dy) < 2.5f) {
        return {};
    }
    char buf[32];
    if (dy > 0.0f) {
        std::snprintf(buf, sizeof(buf), " \xE2\x86\x91%.0fm", dy); // UTF-8 ↑
    } else {
        std::snprintf(buf, sizeof(buf), " \xE2\x86\x93%.0fm", -dy); // UTF-8 ↓
    }
    return buf;
}

std::string format_coords(float x, float y, float z) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "(%.0f, %.0f, %.0f)", x, y, z);
    return buf;
}

bool contains_icase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (lower_ascii(haystack[i + j]) != lower_ascii(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

QuestCategory classify_quest_category(
    std::string_view mission_internal,
    std::string_view parent_quest_internal,
    uint8_t mission_group_flag) noexcept {
    if (contains_icase(mission_internal, "Challenge_") ||
        contains_icase(mission_internal, "ShadowTemple_") ||
        contains_icase(mission_internal, "Maze_") ||
        contains_icase(mission_internal, "Mission_Legendanimal_") ||
        contains_icase(mission_internal, "Mission_MiniGame_") ||
        contains_icase(mission_internal, "GameplayVariable_") ||
        contains_icase(parent_quest_internal, "Challenge")) {
        return QuestCategory::Challenge;
    }
    if (contains_icase(parent_quest_internal, "Main") ||
        contains_icase(mission_internal, "MainQuest") ||
        contains_icase(mission_internal, "Quest_Intro") ||
        contains_icase(mission_internal, "MeetAlustain") ||
        contains_icase(parent_quest_internal, "MeetAlustain") ||
        contains_icase(parent_quest_internal, "Intro") ||
        contains_icase(parent_quest_internal, "Quest_BloodCoronation_") ||
        contains_icase(parent_quest_internal, "Quest_SplitHorn_") ||
        contains_icase(parent_quest_internal, "Quest_Graymane_") ||
        contains_icase(parent_quest_internal, "Quest_BlackBear_") ||
        contains_icase(parent_quest_internal, "Quest_Kliff_") ||
        mission_group_flag == 0u) {
        return QuestCategory::Main;
    }
    if (contains_icase(parent_quest_internal, "Faction") ||
        contains_icase(parent_quest_internal, "MerchantStory") ||
        contains_icase(parent_quest_internal, "CitizenStory") ||
        contains_icase(parent_quest_internal, "Operation") ||
        contains_icase(parent_quest_internal, "Daily") ||
        contains_icase(parent_quest_internal, "Node_") ||
        contains_icase(mission_internal, "HernandCastle_") ||
        contains_icase(mission_internal, "CalphadeCastle_") ||
        contains_icase(mission_internal, "DemenissCastle_") ||
        contains_icase(mission_internal, "DelesyiaCastle_") ||
        contains_icase(mission_internal, "Varnia_") ||
        contains_icase(mission_internal, "Pailune_")) {
        return QuestCategory::Faction;
    }
    return QuestCategory::Side;
}

void resolve_best_objective(QuestEntry& entry, float player_x, float player_z) {
    entry.best_coord = ObjectiveCoord{};
    entry.best_coord_step_index = -1;
    entry.best_coord_is_upcoming = false;
    entry.distance_m = -1.0f;
    entry.bearing_deg = 0.0f;
    entry.compass_dir.clear();

    // 1. Prefer the currently active step's coordinate if valid (preferring non-landmark over LandmarkFallback).
    if (entry.active_step_index >= 0 &&
        static_cast<size_t>(entry.active_step_index) < entry.steps.size()) {
        const auto& active = entry.steps[static_cast<size_t>(entry.active_step_index)];
        if (active.coord.valid && active.coord.source != CoordSource::LandmarkFallback) {
            entry.best_coord = active.coord;
            entry.best_coord_step_index = entry.active_step_index;
            entry.best_coord_is_upcoming = false;
        }
    }

    // 2. Otherwise pick the earliest non-completed step that has a non-landmark coordinate.
    if (!entry.best_coord.valid) {
        const size_t start_idx = (entry.active_step_index >= 0)
            ? static_cast<size_t>(entry.active_step_index)
            : 0u;
        for (size_t i = start_idx; i < entry.steps.size(); ++i) {
            if (entry.steps[i].status != StepStatus::Completed &&
                entry.steps[i].coord.valid &&
                entry.steps[i].coord.source != CoordSource::LandmarkFallback) {
                entry.best_coord = entry.steps[i].coord;
                entry.best_coord_step_index = static_cast<int32_t>(i);
                entry.best_coord_is_upcoming = (static_cast<int32_t>(i) != entry.active_step_index);
                break;
            }
        }
    }

    // 3. Any step in the chain with a non-landmark coordinate (e.g. quest giver / return location).
    if (!entry.best_coord.valid) {
        for (size_t i = 0; i < entry.steps.size(); ++i) {
            if (entry.steps[i].coord.valid && entry.steps[i].coord.source != CoordSource::LandmarkFallback) {
                entry.best_coord = entry.steps[i].coord;
                entry.best_coord_step_index = static_cast<int32_t>(i);
                entry.best_coord_is_upcoming = true;
                break;
            }
        }
    }

    // 4. Last resort (overlay-only, never placed on World Map): approximate landmark fallback.
    if (!entry.best_coord.valid) {
        for (size_t i = 0; i < entry.steps.size(); ++i) {
            if (entry.steps[i].coord.valid) {
                entry.best_coord = entry.steps[i].coord;
                entry.best_coord_step_index = static_cast<int32_t>(i);
                entry.best_coord_is_upcoming = (static_cast<int32_t>(i) != entry.active_step_index);
                break;
            }
        }
    }

    if (entry.best_coord.valid && is_coord_nonzero(player_x, 0.0f, player_z)) {
        entry.distance_m = horizontal_distance(player_x, player_z, entry.best_coord.x, entry.best_coord.z);
        entry.bearing_deg = compute_bearing_deg(player_x, player_z, entry.best_coord.x, entry.best_coord.z);
        entry.compass_dir = bearing_to_compass(entry.bearing_deg);
    }
}

std::vector<size_t> filter_and_sort_quests(
    const std::vector<QuestEntry>& quests,
    QuestCategory category_filter,
    bool show_world_encounters,
    bool show_challenges,
    std::string_view search_query,
    QuestSortMode sort_mode) {

    std::vector<size_t> out;
    out.reserve(quests.size());

    for (size_t i = 0; i < quests.size(); ++i) {
        const auto& q = quests[i];
        if (category_filter == QuestCategory::Available) {
            // Available tab shows unlocked, unaccepted quests (0x0101 / 0x0201) ready to pick up from quest givers.
            if (q.lifecycle != QuestLifecycleStatus::NotStarted || !q.is_available_quest) {
                continue;
            }
            if (!show_challenges && q.category == QuestCategory::Challenge) {
                continue;
            }
        } else if (category_filter == QuestCategory::Completed) {
            if (q.lifecycle != QuestLifecycleStatus::Completed) {
                continue;
            }
            if (!show_challenges && q.category == QuestCategory::Challenge) {
                continue;
            }
        } else if (category_filter == QuestCategory::World) {
            // World tab shows unaccepted world triggers (plus challenges only when show_challenges is enabled).
            if (q.is_active_journal_quest || q.lifecycle == QuestLifecycleStatus::Completed || q.is_available_quest) {
                continue;
            }
            if (!show_challenges && q.category == QuestCategory::Challenge) {
                continue;
            }
        } else if (category_filter == QuestCategory::Challenge) {
            if (q.category != QuestCategory::Challenge) {
                continue;
            }
        } else {
            // Active tab shows accepted journal quests unless show_world_encounters is on;
            // Main/Faction/Side tabs also include unlocked Available quests (e.g. 0/10 newly unlocked chapters).
            if (q.lifecycle == QuestLifecycleStatus::Completed) {
                continue;
            }
            const bool allow_avail = (category_filter != QuestCategory::All) && q.is_available_quest;
            if (!show_world_encounters && !q.is_active_journal_quest && !allow_avail) {
                continue;
            }
            if (!show_challenges && q.category == QuestCategory::Challenge) {
                continue;
            }
            if (category_filter != QuestCategory::All && q.category != category_filter) {
                continue;
            }
        }
        if (!search_query.empty()) {
            bool matched = contains_icase(q.title, search_query) ||
                           contains_icase(q.description, search_query) ||
                           contains_icase(q.parent_quest_title, search_query) ||
                           contains_icase(q.internal_name, search_query);
            if (!matched) {
                for (const auto& step : q.steps) {
                    if (contains_icase(step.objective_text, search_query) ||
                        contains_icase(step.coord.stage_name, search_query)) {
                        matched = true;
                        break;
                    }
                    for (const auto& req : step.required_items) {
                        if (contains_icase(req.display_name, search_query) ||
                            contains_icase(req.internal_name, search_query)) {
                            matched = true;
                            break;
                        }
                    }
                    if (matched) break;
                }
            }
            if (!matched) {
                continue;
            }
        }
        out.push_back(i);
    }

    auto title_less_icase = [](std::string_view a, std::string_view b) noexcept -> bool {
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i) {
            const char ca = lower_ascii(a[i]);
            const char cb = lower_ascii(b[i]);
            if (ca != cb) {
                return ca < cb;
            }
        }
        return a.size() < b.size();
    };

    // Identify NotStarted quests that are chain-locked behind an earlier incomplete mission in the same questline.
    std::unordered_map<uint16_t, uint16_t> min_incomplete_by_parent;
    min_incomplete_by_parent.reserve(128);
    for (const auto& q : quests) {
        if (q.parent_quest_idx == 0xFFFFu || q.lifecycle == QuestLifecycleStatus::Completed) {
            continue;
        }
        auto it = min_incomplete_by_parent.find(q.parent_quest_idx);
        if (it == min_incomplete_by_parent.end() || q.mission_idx < it->second) {
            min_incomplete_by_parent[q.parent_quest_idx] = q.mission_idx;
        }
    }
    auto availability_tier = [&](const QuestEntry& q) noexcept -> uint8_t {
        if (q.lifecycle == QuestLifecycleStatus::Completed) {
            return 3u;
        }
        if (q.is_active_journal_quest || q.lifecycle == QuestLifecycleStatus::InProgress) {
            return 0u;
        }
        if (q.parent_quest_idx != 0xFFFFu) {
            const auto it = min_incomplete_by_parent.find(q.parent_quest_idx);
            if (it != min_incomplete_by_parent.end() && q.mission_idx > it->second) {
                return 2u; // Locked behind an earlier incomplete step in the same questline
            }
        }
        return q.is_available_quest ? 0u : 1u;
    };

    const bool sort_by_distance_first =
        (sort_mode == QuestSortMode::Distance) ||
        (sort_mode == QuestSortMode::Recent &&
         (category_filter == QuestCategory::World ||
          category_filter == QuestCategory::Available ||
          category_filter == QuestCategory::Completed));

    std::sort(out.begin(), out.end(), [&](size_t a_idx, size_t b_idx) {
        const auto& a = quests[a_idx];
        const auto& b = quests[b_idx];

        if (sort_mode == QuestSortMode::Name) {
            if (title_less_icase(a.title, b.title)) return true;
            if (title_less_icase(b.title, a.title)) return false;
            return a.mission_key < b.mission_key;
        }

        // Always rank obtainable (In Progress & unlocked Available) quests ahead of chain-locked/unavailable ones.
        const uint8_t ta = availability_tier(a);
        const uint8_t tb = availability_tier(b);
        if (ta != tb) {
            return ta < tb;
        }

        // Accepted active journal quests rank ahead of unaccepted world encounters in Recent mode.
        if (sort_mode == QuestSortMode::Recent && a.is_active_journal_quest != b.is_active_journal_quest) {
            return a.is_active_journal_quest;
        }
        if (!sort_by_distance_first && a.is_active_journal_quest && a.accept_timestamp != b.accept_timestamp) {
            return a.accept_timestamp > b.accept_timestamp;
        }
        // Quests with resolved coordinates ahead of ones without.
        if (a.best_coord.valid != b.best_coord.valid) {
            return a.best_coord.valid;
        }
        // Closer objectives first using exact meter buckets to preserve strict weak ordering.
        const bool a_has_dist = std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool b_has_dist = std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (a_has_dist != b_has_dist) {
            return a_has_dist;
        }
        if (a_has_dist && b_has_dist) {
            const int a_bucket = static_cast<int>(std::floor(a.distance_m));
            const int b_bucket = static_cast<int>(std::floor(b.distance_m));
            if (a_bucket != b_bucket) {
                return a_bucket < b_bucket;
            }
        }
        if (a.accept_timestamp != b.accept_timestamp) {
            return a.accept_timestamp > b.accept_timestamp;
        }
        if (title_less_icase(a.title, b.title)) return true;
        if (title_less_icase(b.title, a.title)) return false;
        return a.mission_key < b.mission_key;
    });

    return out;
}

std::vector<std::string> tokenize_identifier(std::string_view name) {
    std::vector<std::string> tokens;
    std::string cur;
    auto flush = [&]() {
        if (cur.size() >= 3) {
            // Skip generic structural prefixes/suffixes
            if (cur != "item" && cur != "quest" && cur != "mission" && cur != "gimmick" &&
                cur != "scenecollector" && cur != "static" && cur != "normal" && cur != "start" &&
                cur != "node" && cur != "her" && cur != "npc" && cur != "unique" && cur != "shop") {
                tokens.push_back(cur);
            }
        }
        cur.clear();
    };

    for (size_t i = 0; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (c == '_' || c == '-' || c == ' ' || c == '/' || c == '.' || std::isdigit(c)) {
            flush();
        } else if (std::isupper(c)) {
            if (!cur.empty() && std::islower(static_cast<unsigned char>(name[i - 1]))) {
                flush();
            }
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else if (std::isalpha(c)) {
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else {
            flush();
        }
    }
    flush();
    return tokens;
}

WorldRegion classify_region_from_identifier(std::string_view identifier) noexcept {
    if (contains_icase(identifier, "_Alustin_Journal") ||
        contains_icase(identifier, "Archive")) {
        return WorldRegion::Archive;
    }
    if (contains_icase(identifier, "_Her_") ||
        contains_icase(identifier, "Hernand")) {
        return WorldRegion::Hernand;
    }
    if (contains_icase(identifier, "_Pai_") ||
        contains_icase(identifier, "_Kwe_") ||
        contains_icase(identifier, "Pailune") ||
        contains_icase(identifier, "Kweiden")) {
        return WorldRegion::Pailune;
    }
    if (contains_icase(identifier, "_Dem_") ||
        contains_icase(identifier, "Demeniss")) {
        return WorldRegion::Demeniss;
    }
    if (contains_icase(identifier, "_Del_") ||
        contains_icase(identifier, "_Cal_") ||
        contains_icase(identifier, "Delesyia") ||
        contains_icase(identifier, "Calphade")) {
        return WorldRegion::Delesyia;
    }
    if (contains_icase(identifier, "_Crim_") ||
        contains_icase(identifier, "_CD_") ||
        contains_icase(identifier, "Tashkalp") ||
        contains_icase(identifier, "Tommaso") ||
        contains_icase(identifier, "CrimsonDesert")) {
        return WorldRegion::CrimsonDesert;
    }
    if (contains_icase(identifier, "_Abyss_") ||
        contains_icase(identifier, "AbyssIsland") ||
        contains_icase(identifier, "Abyss")) {
        return WorldRegion::Abyss;
    }
    return WorldRegion::All;
}

namespace {
inline const char* pick_lang_str(UiLanguage lang, const char* en, const char* de, const char* zh) noexcept {
    switch (lang) {
        case UiLanguage::German:  return de;
        case UiLanguage::Chinese: return zh;
        case UiLanguage::English:
        default:                  return en;
    }
}
} // namespace

const char* region_display_name(WorldRegion region, UiLanguage lang) noexcept {
    switch (region) {
        case WorldRegion::All:           return pick_lang_str(lang, "All", "Alle", "全部");
        case WorldRegion::Hernand:       return pick_lang_str(lang, "Hernand", "Hernand", "赫南德");
        case WorldRegion::Pailune:       return pick_lang_str(lang, "Pailune", "Pailune", "帕伊卢内");
        case WorldRegion::Demeniss:      return pick_lang_str(lang, "Demeniss", "Demeniss", "德梅尼斯");
        case WorldRegion::Delesyia:      return pick_lang_str(lang, "Delesyia", "Delesyia", "德莱西亚");
        case WorldRegion::CrimsonDesert: return pick_lang_str(lang, "Desert", "W\xC3\xBCste", "红色沙漠");
        case WorldRegion::Abyss:         return pick_lang_str(lang, "Abyss", "Abyss", "深渊");
        case WorldRegion::Archive:       return pick_lang_str(lang, "Archive", "Archiv", "档案");
    }
    return pick_lang_str(lang, "All", "Alle", "全部");
}

std::vector<size_t> filter_and_sort_memory_fragments(
    const std::vector<MemoryFragmentEntry>& fragments,
    WorldRegion region_filter,
    bool show_learned,
    std::string_view search_query) {

    std::vector<size_t> out;
    out.reserve(fragments.size());

    for (size_t i = 0; i < fragments.size(); ++i) {
        const auto& mf = fragments[i];
        if (!show_learned && mf.is_learned) {
            continue;
        }
        if (region_filter != WorldRegion::All && mf.region != region_filter) {
            continue;
        }
        if (!search_query.empty()) {
            const bool matched =
                contains_icase(mf.title, search_query) ||
                contains_icase(mf.description, search_query) ||
                contains_icase(mf.group_label, search_query) ||
                contains_icase(mf.internal_name, search_query) ||
                contains_icase(region_display_name(mf.region, UiLanguage::English), search_query) ||
                contains_icase(region_display_name(mf.region, UiLanguage::German), search_query) ||
                contains_icase(region_display_name(mf.region, UiLanguage::Chinese), search_query);
            if (!matched) {
                continue;
            }
        }
        out.push_back(i);
    }

    std::sort(out.begin(), out.end(), [&](size_t a_idx, size_t b_idx) {
        const auto& a = fragments[a_idx];
        const auto& b = fragments[b_idx];
        // Unlearned fragments always rank ahead of already-learned ones when both are shown.
        if (a.is_learned != b.is_learned) {
            return !a.is_learned;
        }
        const bool a_has_dist = std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool b_has_dist = std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (a_has_dist != b_has_dist) {
            return a_has_dist;
        }
        if (a_has_dist && b_has_dist) {
            const int a_bucket = static_cast<int>(std::floor(a.distance_m));
            const int b_bucket = static_cast<int>(std::floor(b.distance_m));
            if (a_bucket != b_bucket) {
                return a_bucket < b_bucket;
            }
        }
        if (a.title != b.title) {
            return a.title < b.title;
        }
        return a.knowledge_key < b.knowledge_key;
    });

    return out;
}

std::vector<size_t> filter_and_sort_bounties(
    const std::vector<BountyEntry>& bounties,
    WorldRegion region_filter,
    bool show_completed,
    std::string_view search_query) {

    std::vector<size_t> out;
    out.reserve(bounties.size());

    for (size_t i = 0; i < bounties.size(); ++i) {
        const auto& b = bounties[i];
        if (!show_completed && b.status == BountyStatus::Completed) {
            continue;
        }
        if (region_filter != WorldRegion::All && b.region != region_filter) {
            continue;
        }
        if (!search_query.empty()) {
            const bool matched =
                contains_icase(b.title, search_query) ||
                contains_icase(b.description, search_query) ||
                contains_icase(b.region_title, search_query) ||
                contains_icase(b.internal_name, search_query) ||
                contains_icase(region_display_name(b.region, UiLanguage::English), search_query) ||
                contains_icase(region_display_name(b.region, UiLanguage::German), search_query) ||
                contains_icase(region_display_name(b.region, UiLanguage::Chinese), search_query);
            if (!matched) {
                continue;
            }
        }
        out.push_back(i);
    }

    auto status_rank = [](BountyStatus s) noexcept -> int {
        switch (s) {
            case BountyStatus::Active:      return 0;
            case BountyStatus::NotAccepted: return 1;
            case BountyStatus::Completed:   return 2;
        }
        return 3;
    };

    std::sort(out.begin(), out.end(), [&](size_t a_idx, size_t b_idx) {
        const auto& a = bounties[a_idx];
        const auto& b = bounties[b_idx];
        const int ra = status_rank(a.status);
        const int rb = status_rank(b.status);
        if (ra != rb) {
            return ra < rb;
        }
        if (a.outlaw_coord.valid != b.outlaw_coord.valid) {
            return a.outlaw_coord.valid;
        }
        const bool a_has_dist = std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool b_has_dist = std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (a_has_dist != b_has_dist) {
            return a_has_dist;
        }
        if (a_has_dist && b_has_dist) {
            const int a_bucket = static_cast<int>(std::floor(a.distance_m));
            const int b_bucket = static_cast<int>(std::floor(b.distance_m));
            if (a_bucket != b_bucket) {
                return a_bucket < b_bucket;
            }
        }
        if (a.title != b.title) {
            return a.title < b.title;
        }
        return a.mission_key < b.mission_key;
    });

    return out;
}

const char* teleporter_kind_display_name(TeleporterKind kind, UiLanguage lang) noexcept {
    switch (kind) {
        case TeleporterKind::Field:     return pick_lang_str(lang, "Field Nexus", "Feld-Nexus", "野外传送点");
        case TeleporterKind::SkyIsland: return pick_lang_str(lang, "Sky Island", "Himmelsinsel", "浮空岛");
        case TeleporterKind::Housing:   return pick_lang_str(lang, "Housing", "Unterkunft", "住宅");
        case TeleporterKind::Quest:     return pick_lang_str(lang, "Quest Island", "Quest-Insel", "任务岛屿");
        case TeleporterKind::BossRush:  return pick_lang_str(lang, "Boss Rush", "Boss Rush", "首领连战");
    }
    return pick_lang_str(lang, "Field Nexus", "Feld-Nexus", "野外传送点");
}

std::vector<size_t> filter_and_sort_teleporters(
    const std::vector<TeleporterEntry>& teleporters,
    WorldRegion region_filter,
    bool show_unlocked,
    std::string_view search_query) {

    std::vector<size_t> out;
    out.reserve(teleporters.size());

    for (size_t i = 0; i < teleporters.size(); ++i) {
        const auto& tp = teleporters[i];
        if (!show_unlocked && tp.is_unlocked) {
            continue;
        }
        if (region_filter != WorldRegion::All && tp.region != region_filter) {
            continue;
        }
        if (!search_query.empty()) {
            const bool matched =
                contains_icase(tp.title, search_query) ||
                contains_icase(tp.near_landmark, search_query) ||
                contains_icase(tp.internal_name, search_query) ||
                contains_icase(region_display_name(tp.region, UiLanguage::English), search_query) ||
                contains_icase(region_display_name(tp.region, UiLanguage::German), search_query) ||
                contains_icase(region_display_name(tp.region, UiLanguage::Chinese), search_query) ||
                contains_icase(teleporter_kind_display_name(tp.kind, UiLanguage::English), search_query) ||
                contains_icase(teleporter_kind_display_name(tp.kind, UiLanguage::German), search_query) ||
                contains_icase(teleporter_kind_display_name(tp.kind, UiLanguage::Chinese), search_query);
            if (!matched) {
                continue;
            }
        }
        out.push_back(i);
    }

    std::sort(out.begin(), out.end(), [&](size_t a_idx, size_t b_idx) {
        const auto& a = teleporters[a_idx];
        const auto& b = teleporters[b_idx];
        // Missing teleporters rank ahead of already-acquired ones when both are shown.
        if (a.is_unlocked != b.is_unlocked) {
            return !a.is_unlocked;
        }
        const bool a_has_dist = std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool b_has_dist = std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (a_has_dist != b_has_dist) {
            return a_has_dist;
        }
        if (a_has_dist && b_has_dist) {
            const int a_bucket = static_cast<int>(std::floor(a.distance_m));
            const int b_bucket = static_cast<int>(std::floor(b.distance_m));
            if (a_bucket != b_bucket) {
                return a_bucket < b_bucket;
            }
        }
        if (a.title != b.title) {
            return a.title < b.title;
        }
        return a.knowledge_key < b.knowledge_key;
    });

    return out;
}

TeleporterMapIconDecision decide_teleporter_map_icon(
    uint16_t vanilla_texture_id,
    bool is_unlocked,
    bool reveal_missing_on_map) noexcept {

    TeleporterMapIconDecision out{};
    if (vanilla_texture_id != kTexAbyssRuinsEnabled && vanilla_texture_id != kTexAbyssRuinsSkyEnabled) {
        out.should_show = true;
        out.allow_fast_travel = true;
        out.target_texture_id = vanilla_texture_id;
        out.remove_opposite_texture_id = 0xFFFFu;
        return out;
    }

    const uint16_t disabled_tex = (vanilla_texture_id == kTexAbyssRuinsSkyEnabled)
        ? kTexAbyssRuinsSkyDisabled
        : kTexAbyssRuinsDisabled;

    if (is_unlocked) {
        out.should_show = true;
        out.allow_fast_travel = true;
        out.target_texture_id = vanilla_texture_id;
        out.remove_opposite_texture_id = disabled_tex;
        return out;
    }

    if (reveal_missing_on_map) {
        out.should_show = true;
        out.allow_fast_travel = false;
        out.target_texture_id = disabled_tex;
        out.remove_opposite_texture_id = vanilla_texture_id;
        out.target_template_name = (vanilla_texture_id == kTexAbyssRuinsSkyEnabled)
            ? kMapIconTemplateMissingSky
            : kMapIconTemplateMissingField;
        return out;
    }

    out.should_show = false;
    out.allow_fast_travel = false;
    out.target_texture_id = 0xFFFFu;
    out.remove_opposite_texture_id = disabled_tex;
    return out;
}

bool is_puzzle_gimmick_minimap_texture(uint16_t texture_id) noexcept {
    switch (texture_id) {
        case 0x00C8u: // Gimmick_GreyManeTemple
        case 0x00CAu: // Gimmick_SeniaVillage_statue
        case 0x00DAu: // Gimmick_Tesla_Coil_Pillar
        case 0x00DBu: // Gimmick_Tesla_Coil_Holder
        case 0x00DCu: // Gimmick_Tesla_Coil_Fusion
        case 0x00DDu: // Gimmick_Tesla_Coil_Fusion_On
        case 0x00DEu: // Gimmick_Tesla_Coil_Operator
        case 0x00DFu: // Gimmick_Tesla_Coil_Operator_On
        case 0x00E0u: // Gimmick_kusunsla_lamp_parts
        case 0x00E1u: // Gimmick_kusunsla_lamp_parts_on
        case 0x00E2u: // Gimmick_kusunsla_lamp_core
        case 0x00E3u: // Gimmick_Transmitter_00
        case 0x00E4u: // Gimmick_Power_Button_00
        case 0x00E5u: // Gimmick_Controller_Platform_00
        case 0x00E6u: // Gimmick_Push_Switch_00
        case 0x00E7u: // Gimmick_Battery_00
        case 0x00E8u: // Gimmick_Battery_Slot_00
        case 0x00E9u: // Gimmick_Battery_Slot_On_00
        case 0x00EAu: // Gimmick_Battery_01
        case 0x00EBu: // Gimmick_Battery_Slot_01
        case 0x00ECu: // Gimmick_Battery_Slot_On_01
        case 0x00F0u: // Gimmick_Buddha_Hand
        case 0x00F1u: // Gimmick_Buddha_Base
        case 0x00F2u: // Gimmick_Buddha_Body
        case 0x00F3u: // Gimmick_Buddha_Fusion
        case 0x012Cu: // Gimmick_Terraformer
        case 0x012Du: // Gimmick_Switch
        case 0x012Eu: // Gimmick_Cpu_core
        case 0x0134u: // GimmickFlag
        case 0x0135u: // GimmickFlagFusion
        case 0x0136u: // GimmickStoneGate00
        case 0x0137u: // GimmickLinkBand
        case 0x0139u: // GimmickBox00
        case 0x013Au: // GimmickPillar
        case 0x013Bu: // GimmickTransmissionTower
        case 0x013Cu: // GimmickFlagHolder
        case 0x013Du: // GimmickHexeTowerProtect
        case 0x013Eu: // GimmickAbyssBattery00
        case 0x013Fu: // GimmickAbyssGate00
        case 0x0140u: // GimmickAbyssArtifactCube01
        case 0x0141u: // GimmickProtectiveStone01
        case 0x0144u: // GimmickjailMetal01
        case 0x0145u: // GimmickjailMetal00
        case 0x0149u: // GimmickKuKuBattery
        case 0x014Eu: // Gimmick_Installation_Bomb
        case 0x014Fu: // Gimmick_ATAG_Tunnel
        case 0x0151u: // Gimmick_Abyssmark_Part
        case 0x0152u: // Gimmick_Antumbra_Tokamak_00
        case 0x0153u: // Gimmick_Antumbra_Tokamak_01
        case 0x0154u: // Gimmick_Antumbra_Tokamak_Battery
        case 0x0155u: // Gimmick_Antumbra_Tokamak_Pillar_Part
        case 0x0156u: // Gimmick_Antumbra_Tokamak_Pillar_Base
        case 0x0157u: // Gimmick_Antumbra_Tokamak_Pillar
        case 0x0164u: // Gimmick_Leviakan_Core
            return true;
        default:
            return false;
    }
}

bool is_mirrorable_minimap_texture(uint16_t texture_id) noexcept {
    if (is_puzzle_gimmick_minimap_texture(texture_id)) {
        return true;
    }
    switch (texture_id) {
        case kTexDeadBodyLootable:
        case kTexDeadBodyLootableSub:
        case kTexTreasureBox:
        case kTexDropItem:
        case kTexOceanDropBox:
        case kTexSomethingItem00:
        case kTexAbyssTreasureBox:
        case kTexAbyssTreasureBoxOpened:
        case kTexPositionFishingSpot:
        case kTexDialogIcon:
        case kTexDialogInteraction:
        case kTexGimmickItemBackPack:
        case kTexMapSignUnknown:
        case kTexMapSignExclamation:
        case kTexGimmickMapEgg:
        case kTexKnowledgeBoardpaper:
        case kTexRequestBoard:
        case kTexNpcPatrigio:
        case kTexNpcWanderingMerchant:
        case kTexNpcSmuggler:
        case kTexNpcLegendary:
        case kTexNpcSecret:
        case kTexNpcRare:
            return true;
        default:
            return false;
    }
}

// Verified templates present in Pearl Abyss's "WorldmapIcon" UI sheet (via live UIStringTable + wm_root+0x158),
// used as fallback when a Minimap-only template (such as "MapIcon_DropItem" or "MapIcon_DialogIcon_Interaction")
// only exists in "MiniMapIcon" and causes WorldMap::addIcon -> createWorldMapIcon to return nullptr.
const char* world_map_fallback_template_for_minimap_texture(uint16_t texture_id) noexcept {
    switch (texture_id) {
        case kTexDeadBodyLootable:
        case kTexDeadBodyLootableSub:
        case kTexTreasureBox:
        case kTexDropItem:
        case kTexOceanDropBox:
        case kTexSomethingItem00:
        case kTexAbyssTreasureBox:
        case kTexGimmickItemBackPack:
        case kTexGimmickMapEgg:
            return "MapIcon_Gimmick_Facility(LevelTreasureBox)";
        case kTexAbyssTreasureBoxOpened:
            return "MapIcon_Gimmick_Facility(LevelTreasureBoxOpened)";
        case kTexNpcPatrigio:
        case kTexNpcWanderingMerchant:
        case kTexNpcSmuggler:
        case kTexNpcLegendary:
        case kTexNpcSecret:
        case kTexNpcRare:
            return "MapIcon_QuestShopIcon";
        case kTexMapSignExclamation:
            return "MapIcon_Gimmick(SignExclamation)";
        case kTexPositionFishingSpot:
        case kTexDialogIcon:
        case kTexDialogInteraction:
        case kTexMapSignUnknown:
        case kTexKnowledgeBoardpaper:
        case kTexRequestBoard:
            return "MapIcon_UnknownShopIcon";
        default:
            break;
    }
    if (is_puzzle_gimmick_minimap_texture(texture_id)) {
        switch (texture_id) {
            case 0x00E4u: // Gimmick_Power_Button_00
            case 0x00E6u: // Gimmick_Push_Switch_00
            case 0x00E8u: // Gimmick_Battery_Slot_00
            case 0x00E9u: // Gimmick_Battery_Slot_On_00
            case 0x00EBu: // Gimmick_Battery_Slot_01
            case 0x00ECu: // Gimmick_Battery_Slot_On_01
            case 0x012Du: // Gimmick_Switch
                return "MapIcon_Gimmick_Object(Bell_00)";
            default:
                return "MapIcon_Mission_StandStone";
        }
    }
    return nullptr;
}

const char* minimap_icon_category_label(uint16_t texture_id, UiLanguage lang) noexcept {
    switch (texture_id) {
        case kTexDeadBodyLootable:
        case kTexDeadBodyLootableSub:
            return pick_lang_str(lang, "Lootable Corpse", "Pluenderbare Leiche", "可搜刮尸体");
        case kTexTreasureBox:
            return pick_lang_str(lang, "Treasure Chest", "Schatztruhe", "宝箱");
        case kTexDropItem:
            return pick_lang_str(lang, "Dropped Item", "Abgelegter Gegenstand", "掉落物品");
        case kTexOceanDropBox:
            return pick_lang_str(lang, "Ocean Drop Crate", "Treibgut-Kiste", "海上漂流箱");
        case kTexSomethingItem00:
            return pick_lang_str(lang, "Ground Item", "Fundstueck", "地面物品");
        case kTexAbyssTreasureBox:
            return pick_lang_str(lang, "Abyss Treasure Chest", "Abyss-Schatztruhe", "深渊宝箱");
        case kTexAbyssTreasureBoxOpened:
            return pick_lang_str(lang, "Opened Abyss Chest", "Geoeffnete Abyss-Truhe", "已开启深渊宝箱");
        case kTexPositionFishingSpot:
            return pick_lang_str(lang, "Fishing Spot", "Angelplatz", "钓鱼点");
        case kTexDialogIcon:
            return pick_lang_str(lang, "NPC Dialogue", "Gespraech", "NPC对话");
        case kTexDialogInteraction:
            return pick_lang_str(lang, "Interaction / Dialogue", "Interaktion / Gespraech", "交互 / 对话");
        case kTexGimmickItemBackPack:
            return pick_lang_str(lang, "Item Stash", "Beutel / Vorrat", "物资袋");
        case kTexMapSignUnknown:
            return pick_lang_str(lang, "Unknown Point of Interest", "Unbekannter Ort", "未知兴趣点");
        case kTexMapSignExclamation:
            return pick_lang_str(lang, "Point of Interest", "Wichtiger Hinweis", "重要提示点");
        case kTexGimmickMapEgg:
            return pick_lang_str(lang, "Collectible Egg", "Sammel-Ei", "可收集蛋");
        case kTexKnowledgeBoardpaper:
            return pick_lang_str(lang, "Knowledge / Book", "Wissen / Buch", "知识 / 书籍");
        case kTexRequestBoard:
            return pick_lang_str(lang, "Request Board", "Auftragsbrett", "委托板");
        case kTexNpcPatrigio:
            return pick_lang_str(lang, "Patrigio (Night Vendor)", "Patrigio (Geheimhaendler)", "帕特里吉奥（秘密商人）");
        case kTexNpcWanderingMerchant:
            return pick_lang_str(lang, "Wandering Merchant", "Wanderhaendler", "流浪商人");
        case kTexNpcSmuggler:
            return pick_lang_str(lang, "Smuggler", "Schmuggler", "走私商");
        case kTexNpcLegendary:
            return pick_lang_str(lang, "Legendary Merchant", "Legendaerer Haendler", "传奇商人");
        case kTexNpcSecret:
            return pick_lang_str(lang, "Secret Merchant", "Geheimhaendler", "秘密商人");
        case kTexNpcRare:
            return pick_lang_str(lang, "Rare Merchant", "Seltener Haendler", "稀有商人");
        case 0x00E7u:
        case 0x00EAu:
        case 0x013Eu:
        case 0x0149u:
        case 0x0154u:
            return pick_lang_str(lang, "Power Source / Battery", "Energiequelle / Batterie", "能源 / 电池");
        case 0x00E8u:
        case 0x00E9u:
        case 0x00EBu:
        case 0x00ECu:
            return pick_lang_str(lang, "Battery Slot", "Batterie-Steckplatz", "电池插槽");
        case 0x00E3u:
        case 0x00E4u:
        case 0x00E5u:
        case 0x00E6u:
        case 0x012Cu:
        case 0x012Du:
        case 0x013Bu:
            return pick_lang_str(lang, "Puzzle Switch / Control", "Raetsel-Schalter / Steuerung", "解谜开关 / 控制器");
        case 0x00DAu:
        case 0x00DBu:
        case 0x00DCu:
        case 0x00DDu:
        case 0x00DEu:
        case 0x00DFu:
            return pick_lang_str(lang, "Tesla Coil", "Tesla-Spule", "特斯拉线圈");
        case 0x00E0u:
        case 0x00E1u:
        case 0x00E2u:
        case 0x012Eu:
        case 0x0140u:
        case 0x0151u:
        case 0x0155u:
        case 0x0164u:
            return pick_lang_str(lang, "Puzzle Core / Part", "Raetsel-Kern / Bauteil", "解谜核心 / 零件");
        default:
            if (is_puzzle_gimmick_minimap_texture(texture_id)) {
                return pick_lang_str(lang, "Quest / Puzzle Object", "Quest- / Raetselobjekt", "任务 / 解谜机关");
            }
            return pick_lang_str(lang, "Minimap Marker", "Minikarten-Markierung", "小地图标记");
    }
}

const char* minimap_icon_explanation_hint(uint16_t texture_id, UiLanguage lang) noexcept {
    switch (texture_id) {
        case kTexTreasureBox:
            return pick_lang_str(
                lang,
                "Open this chest to collect loot and region rewards.",
                "Oeffne diese Truhe fuer Beute und Regionsbelohnungen.",
                "打开此宝箱以获取战利品与区域奖励。");
        case kTexAbyssTreasureBox:
            return pick_lang_str(
                lang,
                "Abyss treasure chest; may require clearing nearby puzzle or enemies.",
                "Abyss-Schatztruhe; erfordert eventuell ein nahes Raetsel oder Gegner.",
                "深渊宝箱；可能需要先解开附近机关或击败敌人。");
        case kTexKnowledgeBoardpaper:
            return pick_lang_str(
                lang,
                "Inspect this note or book to unlock its Knowledge entry.",
                "Untersuche dieses Buch oder diese Notiz fuer einen Wissenseintrag.",
                "调查此笔记或书籍以解锁知识条目。");
        case kTexRequestBoard:
            return pick_lang_str(
                lang,
                "Check this board to pick up local bounties and residents' requests.",
                "Pruefe dieses Brett fuer lokale Kopfgelder und Bewohner-Auftraege.",
                "查看此委托板以接取当地悬赏和居民委托。");
        case kTexNpcPatrigio:
        case kTexNpcWanderingMerchant:
        case kTexNpcSmuggler:
        case kTexNpcLegendary:
        case kTexNpcSecret:
        case kTexNpcRare:
            return pick_lang_str(
                lang,
                "Special vendor offering rare or rotating goods.",
                "Spezialhaendler mit seltenen oder wechselnden Waren.",
                "出售稀有或轮换商品的特殊商人。");
        case 0x00E7u:
        case 0x00EAu:
        case 0x013Eu:
        case 0x0149u:
        case 0x0154u:
            return pick_lang_str(
                lang,
                "Carry or move this power source into a nearby battery slot or conduit.",
                "Trage oder bewege diese Energiequelle in einen nahen Batterie-Steckplatz.",
                "搬运此能源或电池并将其放入附近的电池插槽或导管。");
        case 0x00E8u:
        case 0x00E9u:
        case 0x00EBu:
        case 0x00ECu:
            return pick_lang_str(
                lang,
                "Insert a nearby power source or battery here to power the mechanism.",
                "Setze hier eine nahe Energiequelle ein, um den Mechanismus zu aktivieren.",
                "在此插入附近的能源或电池以启动机关。");
        case 0x00E3u:
        case 0x00E4u:
        case 0x00E5u:
        case 0x00E6u:
        case 0x012Cu:
        case 0x012Du:
        case 0x013Bu:
            return pick_lang_str(
                lang,
                "Activate or toggle this switch to trigger the connected puzzle.",
                "Betaetige diesen Schalter, um das verbundene Raetsel auszuloesen.",
                "启动或切换此开关以触发关联的解谜机关。");
        case 0x00DAu:
        case 0x00DBu:
        case 0x00DCu:
        case 0x00DDu:
        case 0x00DEu:
        case 0x00DFu:
            return pick_lang_str(
                lang,
                "Conduct or align energy through this Tesla coil to complete the circuit.",
                "Leite Energie durch diese Tesla-Spule, um den Stromkreis zu schliessen.",
                "通过此特斯拉线圈传导或对齐能量以接通电路。");
        case 0x00E0u:
        case 0x00E1u:
        case 0x00E2u:
        case 0x012Eu:
        case 0x0140u:
        case 0x0151u:
        case 0x0155u:
        case 0x0164u:
            return pick_lang_str(
                lang,
                "Interactive puzzle component needed to unlock a nearby mechanism.",
                "Interaktives Raetsel-Bauteil zum Freischalten eines nahen Mechanismus.",
                "用于解锁附近机关的交互式解谜部件。");
        default:
            if (is_puzzle_gimmick_minimap_texture(texture_id)) {
                return pick_lang_str(
                    lang,
                    "Interactive quest or puzzle mechanism; inspect or use Axiom Force nearby.",
                    "Interaktives Quest- oder Raetselobjekt; untersuchen oder Axiom-Kraft nutzen.",
                    "任务或解谜交互机关；靠近调查或使用公理之力。");
            }
            return "";
    }
}

std::string build_minimap_tooltip_description(
    uint16_t texture_id,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z) {

    std::string desc = minimap_icon_category_label(texture_id, lang);
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(target_x, target_y, target_z)) {
        const float dist = horizontal_distance(player_x, player_z, target_x, target_z);
        const char* dir = bearing_to_compass(compute_bearing_deg(player_x, player_z, target_x, target_z));
        const std::string elev = format_elevation_delta(player_y, target_y);
        desc += "  |  ";
        desc += format_distance(dist);
        if (dir && dir[0] != '\0') {
            desc += " ";
            desc += dir;
        }
        desc += elev;
    }
    const char* hint = minimap_icon_explanation_hint(texture_id, lang);
    if (hint && hint[0] != '\0') {
        desc += "\n";
        desc += hint;
    }
    return desc;
}

namespace {

char ascii_lower_ch(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool is_ascii_alnum_ch(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}

bool is_ascii_lower_ch(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return u >= 'a' && u <= 'z';
}

bool is_ascii_upper_ch(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return u >= 'A' && u <= 'Z';
}

bool is_ascii_digit_ch(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return u >= '0' && u <= '9';
}

}  // namespace

// Case-insensitive match anchored on word/underscore/camelCase/letter-to-digit boundaries so short tokens
// like "ore", "crow", "stag", "shop", "stable", "pear", "hide", "fur", or "erz" never match
// unrelated substrings ("Forest", "Crowd", "Stage", "Bishop", "Constable", "Spear", "Hideout",
// "Furnace", "Kerze"). Tokens ending in '_' act as prefix tokens (left boundary only).
bool contains_word_icase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    const bool is_prefix_tok = (needle.back() == '_');
    const size_t max_pos = haystack.size() - needle.size();
    for (size_t pos = 0; pos <= max_pos; ++pos) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (ascii_lower_ch(haystack[pos + j]) != ascii_lower_ch(needle[j])) {
                match = false;
                break;
            }
        }
        if (!match) {
            continue;
        }
        // Left boundary: start of string, non-alnum separator, or camelCase transition.
        const bool left_ok = (pos == 0) ||
            !is_ascii_alnum_ch(haystack[pos - 1]) ||
            (is_ascii_lower_ch(haystack[pos - 1]) && is_ascii_upper_ch(haystack[pos]));
        if (!left_ok) {
            continue;
        }
        if (is_prefix_tok) {
            return true;
        }
        // Right boundary: end of string, non-alnum separator, camelCase transition, letter-to-digit transition, or simple plural 's'.
        const size_t end = pos + needle.size();
        auto right_boundary = [&](size_t idx) noexcept -> bool {
            return (idx >= haystack.size()) ||
                !is_ascii_alnum_ch(haystack[idx]) ||
                (idx > 0 && is_ascii_lower_ch(haystack[idx - 1]) && is_ascii_upper_ch(haystack[idx])) ||
                (idx > 0 && !is_ascii_digit_ch(haystack[idx - 1]) && is_ascii_digit_ch(haystack[idx]));
        };
        if (right_boundary(end)) {
            return true;
        }
        if (end < haystack.size() && ascii_lower_ch(haystack[end]) == 's' && right_boundary(end + 1)) {
            return true;
        }
    }
    return false;
}

bool is_decorative_clutter_prop(std::string_view internal_name) noexcept {
    if (internal_name.empty()) {
        return true;
    }
    // Never treat legitimate gatherable/lootable terms containing ambiguous substrings as clutter.
    static constexpr std::string_view kProtectedGatherTokens[] = {
        "collectable",
        "harvestable",
        "lootable",
        "vegetable",
        "herb_bed",
        "ore_bed",
        "treasure",
        "chest",
        "barley",
        "wheat",
        "crop",
        "grain",
        "farm",
        "field",
        "potato",
        "carrot",
        "corn",
        "pumpkin",
        "apple",
        "grape",
        "fruit",
        "cotton",
        "flax",
        "olive",
        "herb",
        "flower",
        "mushroom",
        "berry",
        "ore",
        "vein",
        "mine_",
        "kusunsla",
        "lamp_core",
        "lamp_parts",
    };
    for (const std::string_view keep : kProtectedGatherTokens) {
        if (contains_word_icase(internal_name, keep)) {
            return false;
        }
    }
    static constexpr std::string_view kClutterTokens[] = {
        "collection_prop",
        "prop_bottle",
        "prop_cup",
        "prop_ceramic",
        "prop_pot",
        "prop_vase",
        "prop_plate",
        "prop_bowl",
        "prop_jug",
        "prop_barrel",
        "prop_crate",
        "prop_box",
        "prop_jar",
        "prop_mug",
        "prop_bucket",
        "prop_basket",
        "_door",
        "door_",
        "_chair",
        "chair_",
        "_table",
        "table_",
        "_fence",
        "fence_",
        "_bridge",
        "bridge_",
        "_wall",
        "wall_",
        "_torch",
        "torch_",
        "_candle",
        "candle_",
        "_lamp",
        "lamp_",
        "_lantern",
        "lantern_",
        "_bed_",
        "bed_prop",
        "_bench",
        "bench_",
        "_shelf",
        "shelf_",
        "_window",
        "window_",
        "_curtain",
        "curtain_",
        "_carpet",
        "carpet_",
        "_rug_",
        "painting",
        "bookshelf",
        "_stool",
        "stool_",
        "signpost",
    };
    for (const std::string_view tok : kClutterTokens) {
        if (contains_icase(internal_name, tok)) {
            return true;
        }
    }
    return false;
}

bool is_wildlife_actor(std::string_view internal_name, std::string_view display_name) noexcept {
    static constexpr std::string_view kWildlifeTokens[] = {
        "boar", "deer", "stag", "elk", "wolf", "bear", "fox", "rabbit", "hare",
        "goat", "sheep", "cow", "bull", "pig", "chicken", "rooster", "hen", "duck",
        "goose", "turkey", "bird", "crow", "eagle", "hawk", "fish", "crab", "turtle",
        "frog", "snake", "lizard", "gazelle", "antelope", "buffalo", "bison", "hyena",
        "lion", "panther", "cougar", "animal", "wildlife", "beast", "ani_", "wild_",
        "butterfly", "beetle", "insect", "squirrel", "badger", "otter", "beaver",
        "wildschwein", "hirsch", "reh", "baer", "fuchs", "hase", "kaninchen",
        "ziege", "schaf", "kuh", "schwein", "huhn", "vogel", "fisch",
    };
    for (const std::string_view tok : kWildlifeTokens) {
        if (contains_word_icase(internal_name, tok) || contains_word_icase(display_name, tok)) {
            return true;
        }
    }
    return false;
}

bool is_crop_or_gather_resource(std::string_view internal_name, std::string_view display_name) noexcept {
    static constexpr std::string_view kGatherTokens[] = {
        "barley", "wheat", "crop", "grain", "corn", "maize", "oat", "rye", "rice",
        "potato", "carrot", "cabbage", "turnip", "onion", "garlic", "pumpkin", "squash",
        "tomato", "pepper", "bean", "apple", "pear", "grape", "olive", "orange", "lemon",
        "peach", "plum", "fruit", "vegetable", "cotton", "flax", "hemp", "hay", "straw",
        "ore", "iron", "copper", "tin", "silver", "gold", "coal", "crystal", "gem",
        "herb", "flower", "mushroom", "berry", "berries", "tree_", "log_", "wood_",
        "mine_", "vein", "gather", "collect_", "harvest", "plant", "bush",
        "gerste", "weizen", "getreide", "kartoffel", "kraeuter", "pilz", "beere", "erz", "eisen",
    };
    for (const std::string_view tok : kGatherTokens) {
        if (contains_word_icase(internal_name, tok) || contains_word_icase(display_name, tok)) {
            return true;
        }
    }
    return false;
}

bool is_puzzle_or_quest_gimmick(std::string_view internal_name, std::string_view display_name) noexcept {
    if (is_decorative_clutter_prop(internal_name)) {
        return false;
    }
    static constexpr std::string_view kPuzzleTokens[] = {
        "battery", "kuku", "kiln", "generator", "tokamak", "tesla", "kusunsla",
        "abyssmark", "artifactcube", "artifact_cube", "cpu_core", "lamp_core",
        "lamp_parts", "power_button", "push_switch", "transmitter", "terraformer",
        "leviakan_core", "protectivestone", "protective_stone", "hexe_tower",
        "hexetower", "linkband", "stonegate", "installation_bomb", "flagholder",
        "buddha_hand", "buddha_base", "buddha_body", "buddha_fusion",
        "greymanetemple", "seniavillage_statue",
        "batterie", "energiequelle", "ofen", "schalter",
    };
    for (const std::string_view tok : kPuzzleTokens) {
        if (contains_word_icase(internal_name, tok) || contains_word_icase(display_name, tok)) {
            return true;
        }
    }
    return false;
}

bool is_merchant_npc(std::string_view internal_name, std::string_view display_name) noexcept {
    static constexpr std::string_view kMerchantTokens[] = {
        "merchant", "vendor", "shop", "shopkeeper", "trader", "blacksmith", "alchemist",
        "grocer", "butcher", "baker", "innkeeper", "stable", "stablemaster",
        "haendler", "schmied", "wirt",
    };
    for (const std::string_view tok : kMerchantTokens) {
        if (contains_word_icase(internal_name, tok) || contains_word_icase(display_name, tok)) {
            return true;
        }
    }
    return false;
}

void expand_search_synonyms(std::string_view text, std::vector<std::string>& out_tokens) {
    auto add_unique = [&](const char* tok) {
        for (const auto& existing : out_tokens) {
            if (existing.size() == std::strlen(tok) && contains_icase(existing, tok)) {
                return;
            }
        }
        out_tokens.emplace_back(tok);
    };
    if (contains_word_icase(text, "wood") || contains_word_icase(text, "timber") ||
        contains_word_icase(text, "lumber") || contains_word_icase(text, "holz") ||
        contains_icase(text, "木")) {
        add_unique("tree");
        add_unique("lumber");
        add_unique("wood");
        add_unique("log");
    }
    if (contains_word_icase(text, "iron") || contains_word_icase(text, "ore") ||
        contains_word_icase(text, "stone") || contains_word_icase(text, "copper") ||
        contains_word_icase(text, "silver") || contains_word_icase(text, "gold") ||
        contains_word_icase(text, "erz") || contains_word_icase(text, "eisen") ||
        contains_icase(text, "矿") || contains_icase(text, "铁")) {
        add_unique("ore");
        add_unique("mine");
        add_unique("rock");
        add_unique("vein");
    }
    if (contains_word_icase(text, "herb") || contains_word_icase(text, "plant") ||
        contains_word_icase(text, "flower") || contains_word_icase(text, "kraut") ||
        contains_word_icase(text, "kraeuter") || contains_word_icase(text, "blume") ||
        contains_icase(text, "草") || contains_icase(text, "花")) {
        add_unique("herb");
        add_unique("flower");
        add_unique("plant");
    }
    if (contains_word_icase(text, "barley") || contains_word_icase(text, "wheat") ||
        contains_word_icase(text, "grain") || contains_word_icase(text, "crop") ||
        contains_word_icase(text, "gerste") || contains_word_icase(text, "weizen") ||
        contains_icase(text, "麦") || contains_icase(text, "谷")) {
        add_unique("barley");
        add_unique("wheat");
        add_unique("grain");
        add_unique("crop");
        add_unique("farm");
        add_unique("field");
        add_unique("harvest");
    }
    if (contains_word_icase(text, "meat") || contains_word_icase(text, "fleisch") ||
        contains_word_icase(text, "hide") || contains_word_icase(text, "leather") ||
        contains_word_icase(text, "pelt") || contains_word_icase(text, "fur") ||
        contains_word_icase(text, "bone") || contains_word_icase(text, "tallow") ||
        contains_icase(text, "肉") || contains_icase(text, "皮") || contains_icase(text, "野猪") ||
        contains_icase(text, "鹿") || contains_icase(text, "狼")) {
        add_unique("boar");
        add_unique("deer");
        add_unique("stag");
        add_unique("elk");
        add_unique("wolf");
        add_unique("bear");
        add_unique("fox");
        add_unique("rabbit");
        add_unique("goat");
        add_unique("sheep");
        add_unique("cow");
        add_unique("pig");
        add_unique("animal");
        add_unique("wildlife");
    }
    if (contains_word_icase(text, "power") || contains_word_icase(text, "fuel") ||
        contains_word_icase(text, "battery") || contains_word_icase(text, "kiln") ||
        contains_word_icase(text, "generator") || contains_word_icase(text, "repair") ||
        contains_word_icase(text, "ignite") || contains_word_icase(text, "energy") ||
        contains_word_icase(text, "core") || contains_word_icase(text, "coil") ||
        contains_word_icase(text, "tokamak") || contains_word_icase(text, "switch") ||
        contains_word_icase(text, "mechanism") || contains_word_icase(text, "energie") ||
        contains_word_icase(text, "batterie") || contains_word_icase(text, "brennstoff") ||
        contains_word_icase(text, "reparatur") || contains_word_icase(text, "ofen") ||
        contains_icase(text, "电池") || contains_icase(text, "能源") ||
        contains_icase(text, "核心") || contains_icase(text, "开关") ||
        contains_icase(text, "线圈")) {
        add_unique("battery");
        add_unique("kuku");
        add_unique("power");
        add_unique("fuel");
        add_unique("kiln");
        add_unique("generator");
        add_unique("core");
        add_unique("coil");
        add_unique("tokamak");
        add_unique("switch");
        add_unique("lamp");
        add_unique("cube");
        add_unique("transmitter");
    }
}

std::string format_drop_summary(const std::vector<std::string>& drop_names, UiLanguage lang) {
    if (drop_names.empty()) {
        return {};
    }
    std::string res = pick_lang_str(lang, "Drops: ", "Beute: ", "掉落: ");
    const size_t lim = (drop_names.size() < 2u) ? drop_names.size() : 2u;
    for (size_t i = 0; i < lim; ++i) {
        if (i > 0) {
            res += ", ";
        }
        res += drop_names[i];
    }
    if (drop_names.size() > lim) {
        res += " +";
        res += std::to_string(drop_names.size() - lim);
    }
    return res;
}

NearbyAllResourcesDecision classify_nearby_all_resources(
    bool is_gimmick,
    bool has_direct_item,
    bool is_housing_gimmick,
    bool is_catchable_critter,
    std::string_view internal_name,
    std::string_view display_name,
    const std::vector<std::string>& drop_display_names,
    UiLanguage lang) {
    NearbyAllResourcesDecision out{};
    if (has_direct_item) {
        out.matched = true;
        out.kind = NearbyTargetKind::Loot;
        out.matched_for = pick_lang_str(lang, "Dropped Item", "Gegenstand (Boden)", "掉落物品");
        return out;
    }
    const std::string drop_str = format_drop_summary(drop_display_names, lang);
    if (is_gimmick) {
        if (is_housing_gimmick) {
            return out;
        }
        if (contains_word_icase(internal_name, "treasure") ||
            contains_word_icase(internal_name, "chest") ||
            contains_word_icase(internal_name, "box_")) {
            out.matched = true;
            out.kind = NearbyTargetKind::Loot;
            out.matched_for = drop_str.empty() ? pick_lang_str(lang, "Treasure", "Truhe", "宝箱") : drop_str;
            return out;
        }
        if (!drop_display_names.empty()) {
            out.matched = true;
            out.kind = NearbyTargetKind::Gatherable;
            out.matched_for = drop_str;
            return out;
        }
        if (is_puzzle_or_quest_gimmick(internal_name, display_name)) {
            out.matched = true;
            out.kind = NearbyTargetKind::Gatherable;
            out.matched_for = pick_lang_str(lang, "Puzzle / Power Source", "Raetsel / Energiequelle", "解谜 / 能源");
            return out;
        }
        if (is_crop_or_gather_resource(internal_name, display_name)) {
            out.matched = true;
            out.kind = NearbyTargetKind::Gatherable;
            out.matched_for = pick_lang_str(lang, "Resource", "Ressource", "资源");
            return out;
        }
        return out;
    }

    // Characters: wildlife/huntable animals, catchable critters, enemies with loot, Unique NPCs, and merchants.
    const bool wildlife = is_catchable_critter || is_wildlife_actor(internal_name, display_name);
    if (wildlife) {
        out.matched = true;
        out.kind = NearbyTargetKind::Wildlife;
        out.matched_for = drop_str.empty() ? pick_lang_str(lang, "Wildlife", "Wildtier", "野生动物") : drop_str;
        return out;
    }
    if (contains_icase(internal_name, "MON_") && !drop_display_names.empty()) {
        out.matched = true;
        out.kind = NearbyTargetKind::Enemy;
        out.matched_for = drop_str;
        return out;
    }
    if (contains_icase(internal_name, "Unique_")) {
        out.matched = true;
        out.kind = NearbyTargetKind::Npc;
        out.matched_for = pick_lang_str(lang, "Unique NPC", "Einzigartiger NSC", "特殊NPC");
        return out;
    }
    if (is_merchant_npc(internal_name, display_name)) {
        out.matched = true;
        out.kind = NearbyTargetKind::Npc;
        out.matched_for = pick_lang_str(lang, "Merchant", "Haendler", "商人");
        return out;
    }
    return out;
}

std::string format_friendly_gimmick_name(std::string_view internal_name) {
    if (internal_name.empty()) {
        return {};
    }
    // Split on '_' and strip technical prefixes and pure numeric/index suffixes.
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < internal_name.size()) {
        while (i < internal_name.size() && (internal_name[i] == '_' || internal_name[i] == ' ')) {
            ++i;
        }
        const size_t start = i;
        while (i < internal_name.size() && internal_name[i] != '_' && internal_name[i] != ' ') {
            ++i;
        }
        if (i <= start) {
            continue;
        }
        const std::string_view tok = internal_name.substr(start, i - start);
        bool all_digits = true;
        for (char c : tok) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) {
            continue;
        }
        // Skip common internal engine prefixes and region/asset tags.
        if (contains_icase(tok, "gimmick") && tok.size() == 7) continue;
        if (contains_icase(tok, "collect") && (tok.size() == 7 || tok.size() == 10)) continue;
        if (contains_icase(tok, "prop") && tok.size() == 4) continue;
        if (contains_icase(tok, "obj") && tok.size() == 3) continue;
        if (contains_icase(tok, "lvl") && tok.size() == 3) continue;
        if (contains_icase(tok, "field") && tok.size() == 5) continue;
        if (tok.size() == 1 && std::isalpha(static_cast<unsigned char>(tok[0]))) continue;

        std::string clean(tok);
        for (size_t k = 0; k < clean.size(); ++k) {
            const unsigned char ch = static_cast<unsigned char>(clean[k]);
            clean[k] = static_cast<char>(k == 0 ? std::toupper(ch) : std::tolower(ch));
        }
        parts.push_back(std::move(clean));
    }

    if (parts.empty()) {
        return std::string(internal_name);
    }
    std::string out;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out += ' ';
        out += parts[k];
    }
    return out;
}

bool match_dynamic_quest_landmark(
    const std::vector<NamedLandmarkEntry>& landmarks,
    std::string_view step_title,
    std::string_view quest_title,
    std::string_view step_desc,
    std::string_view quest_desc,
    std::string_view stage_name,
    ObjectiveCoord& out_coord) {
    if (landmarks.empty()) {
        return false;
    }

    auto find_best_in_text = [&](std::string_view haystack) -> const NamedLandmarkEntry* {
        if (haystack.empty()) {
            return nullptr;
        }
        const NamedLandmarkEntry* best = nullptr;
        for (const auto& lm : landmarks) {
            if (lm.name.size() < 5u || !is_coord_nonzero(lm.x, lm.y, lm.z)) {
                continue;
            }
            if (contains_word_icase(haystack, lm.name)) {
                if (!best || lm.name.size() > best->name.size()) {
                    best = &lm;
                }
            }
        }
        return best;
    };

    const NamedLandmarkEntry* matched = find_best_in_text(step_title);
    if (!matched) {
        matched = find_best_in_text(quest_title);
    }
    if (!matched) {
        matched = find_best_in_text(step_desc);
    }
    if (!matched) {
        matched = find_best_in_text(quest_desc);
    }
    if (!matched && !stage_name.empty()) {
        // Fallback: match underscore-delimited stage segments (preserving CamelCase like
        // "ScholastoneInstitute" or "LioncrestManor") against both Node_<Region>_<Tail>
        // and space-stripped localized landmark names.
        std::vector<std::string_view> stage_segs;
        size_t pos = 0;
        while (pos < stage_name.size()) {
            const size_t us = stage_name.find('_', pos);
            const size_t end = (us == std::string_view::npos) ? stage_name.size() : us;
            if (end > pos) {
                stage_segs.push_back(stage_name.substr(pos, end - pos));
            }
            if (us == std::string_view::npos) {
                break;
            }
            pos = us + 1u;
        }

        auto strip_spaces_lower = [](std::string_view s) -> std::string {
            std::string out;
            out.reserve(s.size());
            for (char ch : s) {
                const unsigned char uch = static_cast<unsigned char>(ch);
                if (std::isalnum(uch)) {
                    out.push_back(static_cast<char>(std::tolower(uch)));
                }
            }
            return out;
        };

        const NamedLandmarkEntry* best = nullptr;
        size_t best_len = 0;
        for (const auto& lm : landmarks) {
            if (!is_coord_nonzero(lm.x, lm.y, lm.z)) {
                continue;
            }
            std::string cand_tail;
            if (!lm.internal_id.empty()) {
                std::string_view tail = lm.internal_id;
                if (tail.size() > 5u && tail.substr(0, 5) == "Node_") {
                    tail.remove_prefix(5);
                    const size_t us = tail.find('_');
                    if (us != std::string_view::npos && us <= 4u && us + 1u < tail.size()) {
                        tail.remove_prefix(us + 1u);
                    }
                }
                cand_tail = strip_spaces_lower(tail);
            }
            const std::string cand_name = strip_spaces_lower(lm.name);

            auto try_candidate = [&](const std::string& cand) {
                if (cand.size() < 6u) {
                    return;
                }
                for (const std::string_view seg : stage_segs) {
                    if (seg.size() < cand.size()) {
                        continue;
                    }
                    const std::string seg_low = strip_spaces_lower(seg);
                    if (seg_low == cand || (cand.size() >= 7u && seg_low.rfind(cand, 0) == 0)) {
                        if (cand.size() > best_len) {
                            best = &lm;
                            best_len = cand.size();
                        }
                        break;
                    }
                }
            };
            try_candidate(cand_tail);
            try_candidate(cand_name);
        }
        matched = best;
    }

    if (!matched) {
        return false;
    }
    out_coord.valid = true;
    out_coord.x = matched->x;
    out_coord.y = matched->y;
    out_coord.z = matched->z;
    out_coord.source = CoordSource::LandmarkFallback;
    out_coord.stage_name = "Landmark: " + matched->name;
    return true;
}

bool is_hideable_learned_memory_level_gimmick(std::string_view level_gimmick_name) noexcept {
    // Only hide one-time collectible Visione Memory Fragments (Visione_Chip and Visione_Chip_Sector).
    // Never hide Visione_Chip_Boss, which renders repeatable boss rematch markers on the World Map and Minimap.
    return level_gimmick_name == "Visione_Chip" || level_gimmick_name == "Visione_Chip_Sector";
}

QuestMapIconDecision decide_quest_map_icon(
    QuestLifecycleStatus status,
    QuestCategory category,
    bool is_exact_coord,
    bool show_quests_on_map,
    bool show_not_started,
    bool show_in_progress,
    bool show_completed,
    bool show_challenges,
    bool nearby_only,
    float distance_m,
    float nearby_radius_m) noexcept {
    QuestMapIconDecision dec{};
    if (!show_quests_on_map || !is_exact_coord) {
        return dec;
    }
    if (category == QuestCategory::Challenge && !show_challenges) {
        return dec;
    }
    if (nearby_only) {
        if (!std::isfinite(distance_m) || distance_m < 0.0f ||
            !std::isfinite(nearby_radius_m) || distance_m > nearby_radius_m) {
            return dec;
        }
    }
    switch (status) {
        case QuestLifecycleStatus::NotStarted:
            if (!show_not_started) {
                return dec;
            }
            dec.should_show = true;
            dec.texture_id = kTexQuestNotStarted;
            dec.fallback_template = "MapIcon_Gimmick(SignExclamation)";
            return dec;
        case QuestLifecycleStatus::InProgress:
            if (!show_in_progress) {
                return dec;
            }
            dec.should_show = true;
            dec.texture_id = kTexQuestInProgress;
            dec.fallback_template = "MapIcon_AreaMission(Target)";
            return dec;
        case QuestLifecycleStatus::Completed:
            if (!show_completed) {
                return dec;
            }
            dec.should_show = true;
            dec.texture_id = kTexQuestCompleted;
            dec.fallback_template = "MapIcon_Actor(TargetChecked)";
            return dec;
    }
    return dec;
}

const char* quest_lifecycle_display_name(QuestLifecycleStatus status, UiLanguage lang) noexcept {
    switch (status) {
        case QuestLifecycleStatus::NotStarted:
            return pick_lang_str(lang, "Not Started", "Nicht gestartet", "\xE6\x9C\xAA\xE5\xBC\x80\xE5\xA7\x8B");
        case QuestLifecycleStatus::InProgress:
            return pick_lang_str(lang, "In Progress", "In Arbeit", "\xE8\xBF\x9B\xE8\xA1\x8C\xE4\xB8\xAD");
        case QuestLifecycleStatus::Completed:
            return pick_lang_str(lang, "Completed", "Abgeschlossen", "\xE5\xB7\xB2\xE5\xAE\x8C\xE6\x88\x90");
    }
    return pick_lang_str(lang, "Quest", "Quest", "\xE4\xBB\xBB\xE5\x8A\xA1");
}

const char* quest_category_display_name(QuestCategory category, UiLanguage lang) noexcept {
    switch (category) {
        case QuestCategory::Main:
            return pick_lang_str(lang, "Main Quest", "Hauptquest", "\xE4\xB8\xBB\xE7\xBA\xBF\xE4\xBB\xBB\xE5\x8A\xA1");
        case QuestCategory::Faction:
            return pick_lang_str(lang, "Faction Quest", "Fraktionsquest", "\xE9\x98\xB5\xE8\x90\xA5\xE4\xBB\xBB\xE5\x8A\xA1");
        case QuestCategory::Side:
            return pick_lang_str(lang, "Side Quest", "Nebenquest", "\xE6\x94\xAF\xE7\xBA\xBF\xE4\xBB\xBB\xE5\x8A\xA1");
        case QuestCategory::Challenge:
            return pick_lang_str(lang, "Challenge", "Herausforderung", "\xE6\x8C\x91\xE6\x88\x98");
        case QuestCategory::World:
            return pick_lang_str(lang, "World Encounter", "Welt-Ereignis", "\xE4\xB8\x96\xE7\x95\x8C\xE4\xBA\x8B\xE4\xBB\xB6");
        case QuestCategory::Available:
            return pick_lang_str(lang, "Available Quest", "Verf\xC3\xBCgbare Quest", "\xE5\x8F\xAF\xE6\x8E\xA5\xE4\xBB\xBB\xE5\x8A\xA1");
        case QuestCategory::Completed:
            return pick_lang_str(lang, "Completed Quest", "Abgeschlossene Quest", "\xE5\xB7\xB2\xE5\xAE\x8C\xE6\x88\x90\xE4\xBB\xBB\xE5\x8A\xA1");
        case QuestCategory::All:
        default:
            return pick_lang_str(lang, "Quest", "Quest", "\xE4\xBB\xBB\xE5\x8A\xA1");
    }
}

namespace {

std::string sanitize_tooltip_explanation(std::string_view raw, size_t max_bytes = 180u) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), max_bytes));
    bool in_tag = false;
    bool prev_space = true;
    for (size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '<') {
            in_tag = true;
            if (!prev_space && !out.empty()) {
                out.push_back(' ');
                prev_space = true;
            }
            continue;
        }
        if (in_tag) {
            if (c == '>') {
                in_tag = false;
            }
            continue;
        }
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_space && !out.empty()) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(c);
            prev_space = false;
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    if (out.size() > max_bytes) {
        size_t cut = max_bytes;
        // Avoid splitting a multi-byte UTF-8 sequence.
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0u) == 0x80u) {
            --cut;
        }
        const size_t sp = out.rfind(' ', cut);
        if (sp != std::string::npos && sp + 24u >= cut) {
            cut = sp;
        }
        out.resize(cut);
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        out += "...";
    }
    return out;
}

} // namespace

std::string build_quest_map_tooltip_description(
    QuestLifecycleStatus status,
    QuestCategory category,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z,
    std::string_view explanation) {
    std::string desc = quest_lifecycle_display_name(status, lang);
    desc += " - ";
    desc += quest_category_display_name(category, lang);
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(target_x, target_y, target_z)) {
        const float dist = horizontal_distance(player_x, player_z, target_x, target_z);
        const float bearing = compute_bearing_deg(player_x, player_z, target_x, target_z);
        desc += "\n";
        desc += format_distance(dist);
        desc += " ";
        desc += bearing_to_compass(bearing);
        desc += format_elevation_delta(player_y, target_y);
    }
    const std::string clean_exp = sanitize_tooltip_explanation(explanation, 160u);
    if (!clean_exp.empty()) {
        desc += "\n";
        desc += clean_exp;
    }
    return desc;
}

std::string build_mod_pin_tooltip_description(
    std::string_view label,
    std::string_view detail,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z) {
    (void)lang;
    std::string desc = sanitize_tooltip_explanation(label, 120u);
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(target_x, target_y, target_z)) {
        const float dist = horizontal_distance(player_x, player_z, target_x, target_z);
        const float bearing = compute_bearing_deg(player_x, player_z, target_x, target_z);
        if (!desc.empty()) {
            desc += "\n";
        }
        desc += format_distance(dist);
        desc += " ";
        desc += bearing_to_compass(bearing);
        desc += format_elevation_delta(player_y, target_y);
    }
    const std::string clean_detail = sanitize_tooltip_explanation(detail, 180u);
    if (!clean_detail.empty() && clean_detail != desc) {
        if (!desc.empty()) {
            desc += "\n";
        }
        desc += clean_detail;
    }
    return desc;
}

std::string build_teleporter_map_tooltip_description(
    const TeleporterEntry& tp,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z) {
    std::string desc = pick_lang_str(lang, "Missing", "Fehlt", "未激活");
    desc += " - ";
    desc += teleporter_kind_display_name(tp.kind, lang);
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(tp.x, tp.y, tp.z)) {
        const float dist = horizontal_distance(player_x, player_z, tp.x, tp.z);
        const float bearing = compute_bearing_deg(player_x, player_z, tp.x, tp.z);
        desc += "  |  ";
        desc += format_distance(dist);
        desc += " ";
        desc += bearing_to_compass(bearing);
        desc += format_elevation_delta(player_y, tp.y);
    }
    const std::string hint = teleporter_unlock_hint(tp, lang);
    if (!hint.empty()) {
        desc += "\n";
        desc += sanitize_tooltip_explanation(hint, 180u);
    } else {
        desc += "\n";
        desc += pick_lang_str(
            lang,
            "Stand on the Abyss Nexus pad to activate fast travel.",
            "Stelle dich auf das Abyss-Nexus-Pad, um die Schnellreise freizuschalten.",
            "站到深渊节点传送台上即可永久激活快速传送。");
    }
    return desc;
}

MerchantCategory classify_merchant_category(std::string_view hint) noexcept {
    if (contains_icase(hint, "blacksmith") || contains_icase(hint, "smith") ||
        contains_icase(hint, "repair") || contains_icase(hint, "forge") ||
        contains_icase(hint, "schmied") || contains_icase(hint, "\xE9\x93\x81\xE5\x8C\xA0")) {
        return MerchantCategory::Blacksmith;
    }
    if (contains_icase(hint, "weapon") || contains_icase(hint, "waffe") ||
        contains_icase(hint, "\xE6\xAD\xA6\xE5\x99\xA8")) {
        return MerchantCategory::Weapon;
    }
    if (contains_icase(hint, "armor") || contains_icase(hint, "armour") ||
        contains_icase(hint, "ruestung") || contains_icase(hint, "r\xC3\xBCstung") ||
        contains_icase(hint, "\xE9\x98\xB2\xE5\x85\xB7") || contains_icase(hint, "\xE6\x8A\xA4\xE7\x94\xB2")) {
        return MerchantCategory::Armor;
    }
    if (contains_icase(hint, "alchem") || contains_icase(hint, "potion") ||
        contains_icase(hint, "apothecar") || contains_icase(hint, "herb") ||
        contains_icase(hint, "medicine") || contains_icase(hint, "elixir") ||
        contains_icase(hint, "apothek") || contains_icase(hint, "trank") ||
        contains_icase(hint, "\xE7\x82\xBC\xE9\x87\x91") || contains_icase(hint, "\xE8\x8D\xAF")) {
        return MerchantCategory::Apothecary;
    }
    if (contains_icase(hint, "stable") || contains_icase(hint, "horse") ||
        contains_icase(hint, "mount") || contains_icase(hint, "stall") ||
        contains_icase(hint, "pferd") || contains_icase(hint, "\xE9\xA9\xAC\xE5\x8E\xA9")) {
        return MerchantCategory::Stable;
    }
    if (contains_icase(hint, "cook") || contains_icase(hint, "food") ||
        contains_icase(hint, "inn") || contains_icase(hint, "tavern") ||
        contains_icase(hint, "bakery") || contains_icase(hint, "butcher") ||
        contains_icase(hint, "grocer") || contains_icase(hint, "kitchen") ||
        contains_icase(hint, "koch") || contains_icase(hint, "wirt") ||
        contains_icase(hint, "\xE9\xA3\x9F\xE5\x93\x81") || contains_icase(hint, "\xE6\x97\x85\xE5\xBA\x97")) {
        return MerchantCategory::Cook;
    }
    if (contains_icase(hint, "tailor") || contains_icase(hint, "cloth") ||
        contains_icase(hint, "costume") || contains_icase(hint, "dye") ||
        contains_icase(hint, "outfit") || contains_icase(hint, "schneider") ||
        contains_icase(hint, "\xE8\xA3\x81\xE7\xBC\x9D") || contains_icase(hint, "\xE6\x9C\x8D\xE8\xA3\x85")) {
        return MerchantCategory::Tailor;
    }
    if (contains_icase(hint, "barber") || contains_icase(hint, "hair") ||
        contains_icase(hint, "beauty") || contains_icase(hint, "barbier") ||
        contains_icase(hint, "\xE7\x90\x86\xE5\x8F\x91")) {
        return MerchantCategory::Barber;
    }
    if (contains_icase(hint, "warehouse") || contains_icase(hint, "storage") ||
        contains_icase(hint, "bank") || contains_icase(hint, "vault") ||
        contains_icase(hint, "lager") || contains_icase(hint, "\xE4\xBB\x93\xE5\xBA\x93")) {
        return MerchantCategory::Storage;
    }
    if (contains_icase(hint, "trade") || contains_icase(hint, "caravan") ||
        contains_icase(hint, "market") || contains_icase(hint, "handel") ||
        contains_icase(hint, "\xE8\xB4\xB8\xE6\x98\x93")) {
        return MerchantCategory::Trade;
    }
    if (contains_icase(hint, "jewel") || contains_icase(hint, "accessory") ||
        contains_icase(hint, "crystal") || contains_icase(hint, "gem") ||
        contains_icase(hint, "juwel") || contains_icase(hint, "\xE7\x8F\xA0\xE5\xAE\x9D")) {
        return MerchantCategory::Jeweler;
    }
    if (contains_icase(hint, "material") || contains_icase(hint, "craft") ||
        contains_icase(hint, "tool") || contains_icase(hint, "lumber") ||
        contains_icase(hint, "carpenter") || contains_icase(hint, "\xE6\x9D\x90\xE6\x96\x99")) {
        return MerchantCategory::Material;
    }
    if (contains_icase(hint, "furniture") || contains_icase(hint, "housing") ||
        contains_icase(hint, "moebel") || contains_icase(hint, "m\xC3\xB6" "bel") ||
        contains_icase(hint, "\xE5\xAE\xB6\xE5\x85\xB7")) {
        return MerchantCategory::Furniture;
    }
    if (contains_icase(hint, "fish") || contains_icase(hint, "wharf") ||
        contains_icase(hint, "ferry") || contains_icase(hint, "ship") ||
        contains_icase(hint, "fisch") || contains_icase(hint, "\xE9\x92\x93\xE9\xB1\xBC")) {
        return MerchantCategory::Fishing;
    }
    if (contains_icase(hint, "general") || contains_icase(hint, "goods") ||
        contains_icase(hint, "misc") || contains_icase(hint, "normal") ||
        contains_icase(hint, "sundr") || contains_icase(hint, "gemischt") ||
        contains_icase(hint, "\xE6\x9D\x82\xE8\xB4\xA7")) {
        return MerchantCategory::GeneralGoods;
    }
    if (contains_icase(hint, "book") || contains_icase(hint, "librar") ||
        contains_icase(hint, "scroll") || contains_icase(hint, "buch") ||
        contains_icase(hint, "\xE4\xB9\xA6\xE5\x95\x86")) {
        return MerchantCategory::Bookseller;
    }
    if (contains_icase(hint, "smuggler") || contains_icase(hint, "patrigio") ||
        contains_icase(hint, "secret") || contains_icase(hint, "geheim") ||
        contains_icase(hint, "\xE7\xA7\x98\xE5\xAF\x86")) {
        return MerchantCategory::Secret;
    }
    return MerchantCategory::Unknown;
}

const char* merchant_category_display_name(MerchantCategory category, UiLanguage lang) noexcept {
    switch (category) {
        case MerchantCategory::Blacksmith:
            return pick_lang_str(lang, "Blacksmith", "Schmied", "\xE9\x93\x81\xE5\x8C\xA0");
        case MerchantCategory::Weapon:
            return pick_lang_str(lang, "Weapon Merchant", "Waffenhaendler", "\xE6\xAD\xA6\xE5\x99\xA8\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Armor:
            return pick_lang_str(lang, "Armor Merchant", "Ruestungshaendler", "\xE9\x98\xB2\xE5\x85\xB7\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Apothecary:
            return pick_lang_str(lang, "Alchemist / Apothecary", "Alchemist / Apotheker", "\xE7\x82\xBC\xE9\x87\x91 / \xE8\x8D\xAF\xE5\x89\x82\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Stable:
            return pick_lang_str(lang, "Stable Keeper", "Stallmeister", "\xE9\xA9\xAC\xE5\x8E\xA9\xE7\xAE\xA1\xE7\x90\x86\xE5\x91\x98");
        case MerchantCategory::Cook:
            return pick_lang_str(lang, "Food / Innkeeper", "Wirt / Lebensmittelhaendler", "\xE9\xA3\x9F\xE5\x93\x81 / \xE6\x97\x85\xE5\xBA\x97\xE8\x80\x81\xE6\x9D\xBF");
        case MerchantCategory::Tailor:
            return pick_lang_str(lang, "Tailor / Clothier", "Schneider", "\xE8\xA3\x81\xE7\xBC\x9D / \xE6\x9C\x8D\xE8\xA3\x85\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Barber:
            return pick_lang_str(lang, "Barber", "Barbier", "\xE7\x90\x86\xE5\x8F\x91\xE5\xB8\x88");
        case MerchantCategory::Storage:
            return pick_lang_str(lang, "Storage Keeper", "Lagerverwalter", "\xE4\xBB\x93\xE5\xBA\x93\xE7\xAE\xA1\xE7\x90\x86\xE5\x91\x98");
        case MerchantCategory::Trade:
            return pick_lang_str(lang, "Trade Manager", "Handelsverwalter", "\xE8\xB4\xB8\xE6\x98\x93\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Jeweler:
            return pick_lang_str(lang, "Jeweler / Accessories", "Juwelier", "\xE7\x8F\xA0\xE5\xAE\x9D / \xE9\xA5\xB0\xE5\x93\x81\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Material:
            return pick_lang_str(lang, "Material / Craft Merchant", "Materialhaendler", "\xE6\x9D\x90\xE6\x96\x99 / \xE5\xB7\xA5\xE5\x85\xB7\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Furniture:
            return pick_lang_str(lang, "Furniture Merchant", "Moebelhaendler", "\xE5\xAE\xB6\xE5\x85\xB7\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Fishing:
            return pick_lang_str(lang, "Fishing / Wharf Merchant", "Fischerei- / Hafenhaendler", "\xE9\x92\x93\xE9\xB1\xBC / \xE7\xA0\x81\xE5\xA4\xB4\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::GeneralGoods:
            return pick_lang_str(lang, "General Goods Merchant", "Gemischtwarenhaendler", "\xE6\x9D\x82\xE8\xB4\xA7\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Bookseller:
            return pick_lang_str(lang, "Bookseller", "Buchhaendler", "\xE4\xB9\xA6\xE5\x95\x86");
        case MerchantCategory::Secret:
            return pick_lang_str(lang, "Secret Merchant", "Geheimhaendler", "\xE7\xA7\x98\xE5\xAF\x86\xE5\x95\x86\xE4\xBA\xBA");
        case MerchantCategory::Unknown:
        case MerchantCategory::Count:
        default:
            return pick_lang_str(lang, "Merchant", "Haendler", "\xE5\x95\x86\xE4\xBA\xBA");
    }
}

std::string format_merchant_category_label(std::string_view tex_name_or_tpl, UiLanguage lang) {
    return merchant_category_display_name(classify_merchant_category(tex_name_or_tpl), lang);
}

std::string build_undiscovered_merchant_tooltip_description(
    std::string_view tex_name_or_tpl,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z) {
    std::string desc = format_merchant_category_label(tex_name_or_tpl, lang);
    desc += " (";
    desc += pick_lang_str(lang, "Undiscovered", "Unentdeckt", "\xE6\x9C\xAA\xE5\x8F\x91\xE7\x8E\xB0");
    desc += ")";
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(target_x, target_y, target_z)) {
        const float dist = horizontal_distance(player_x, player_z, target_x, target_z);
        const float bearing = compute_bearing_deg(player_x, player_z, target_x, target_z);
        desc += "  |  ";
        desc += format_distance(dist);
        desc += " ";
        desc += bearing_to_compass(bearing);
        desc += format_elevation_delta(player_y, target_y);
    }
    return desc;
}

void build_undiscovered_merchant_tooltip(
    std::string_view localized_role,
    std::string_view npc_name,
    std::string_view fallback_hint,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z,
    std::string& out_title,
    std::string& out_desc) {
    if (!localized_role.empty()) {
        out_title.assign(localized_role.data(), localized_role.size());
    } else {
        out_title = format_merchant_category_label(fallback_hint, lang);
    }

    out_desc = pick_lang_str(lang, "Undiscovered", "Unentdeckt", "\xE6\x9C\xAA\xE5\x8F\x91\xE7\x8E\xB0");
    if (!npc_name.empty() && npc_name != out_title) {
        out_desc += " - ";
        out_desc.append(npc_name.data(), npc_name.size());
    }
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(target_x, target_y, target_z)) {
        const float dist = horizontal_distance(player_x, player_z, target_x, target_z);
        const float bearing = compute_bearing_deg(player_x, player_z, target_x, target_z);
        out_desc += "  |  ";
        out_desc += format_distance(dist);
        out_desc += " ";
        out_desc += bearing_to_compass(bearing);
        out_desc += format_elevation_delta(player_y, target_y);
    }
}

void build_undiscovered_poi_tooltip(
    std::string_view localized_title,
    std::string_view localized_desc,
    std::string_view fallback_hint,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z,
    std::string& out_title,
    std::string& out_desc) {
    if (!localized_title.empty() && localized_title != "???") {
        out_title.assign(localized_title.data(), localized_title.size());
    } else if (!fallback_hint.empty()) {
        out_title = format_friendly_gimmick_name(fallback_hint);
    } else {
        out_title = pick_lang_str(lang, "Undiscovered Location", "Unentdeckter Ort", "\xE6\x9C\xAA\xE5\x8F\x91\xE7\x8E\xB0\xE5\x9C\xB0\xE7\x82\xB9");
    }

    out_desc = pick_lang_str(lang, "Undiscovered", "Unentdeckt", "\xE6\x9C\xAA\xE5\x8F\x91\xE7\x8E\xB0");
    if (is_coord_nonzero(player_x, player_y, player_z) && is_coord_nonzero(target_x, target_y, target_z)) {
        const float dist = horizontal_distance(player_x, player_z, target_x, target_z);
        const float bearing = compute_bearing_deg(player_x, player_z, target_x, target_z);
        out_desc += "  |  ";
        out_desc += format_distance(dist);
        out_desc += " ";
        out_desc += bearing_to_compass(bearing);
        out_desc += format_elevation_delta(player_y, target_y);
    }
    if (!localized_desc.empty() && localized_desc != "???" && localized_desc != out_title) {
        out_desc += "\n";
        out_desc.append(localized_desc.data(), localized_desc.size());
    }
}

CompletionPoiKind classify_completion_poi_kind(
    std::string_view internal_name,
    std::string_view group_name) noexcept {
    auto has_any = [](std::string_view s, std::initializer_list<const char*> toks) noexcept -> bool {
        for (const char* t : toks) {
            if (contains_icase(s, t)) return true;
        }
        return false;
    };
    if (has_any(group_name, {"mount", "horse", "tame", "taming", "ride", "riding", "reittier", "pferd"}) ||
        has_any(internal_name, {"mount", "horse", "tame", "taming", "wyvern", "bear_ride", "wolf_ride", "mech_ride"})) {
        return CompletionPoiKind::MountTaming;
    }
    if (has_any(group_name, {"faction", "guild", "reputation", "territory", "control", "fraktion", "gilde"}) ||
        has_any(internal_name, {"faction", "reputation", "guild_", "clan_", "greymane", "blackbear", "control_"})) {
        return CompletionPoiKind::Faction;
    }
    if (has_any(group_name, {"puzzle", "chest", "treasure", "riddle", "device", "truhe", "raetsel"}) ||
        has_any(internal_name, {"puzzle", "treasure", "chest", "box_", "battery", "tokamak", "tesla", "switch", "riddle"})) {
        return CompletionPoiKind::WorldPuzzleChest;
    }
    if (has_any(group_name, {"book", "lore", "journal", "codex", "note", "document", "letter", "scroll", "buch", "wissen", "knowledge"}) ||
        has_any(internal_name, {"book", "lore", "boardpaper", "note_", "letter_", "diary", "codex", "scroll", "memo"})) {
        return CompletionPoiKind::KnowledgeBook;
    }
    return CompletionPoiKind::LandmarkPoi;
}

const char* completion_poi_kind_display_name(CompletionPoiKind kind, UiLanguage lang) noexcept {
    switch (kind) {
        case CompletionPoiKind::All:
            return pick_lang_str(lang, "All", "Alle", "\xE5\x85\xA8\xE9\x83\xA8");
        case CompletionPoiKind::LandmarkPoi:
            return pick_lang_str(lang, "POIs", "Orte", "\xE5\x9C\xB0\xE6\xA0\x87");
        case CompletionPoiKind::KnowledgeBook:
            return pick_lang_str(lang, "Knowledge", "Wissen", "\xE7\x9F\xA5\xE8\xAF\x86");
        case CompletionPoiKind::MountTaming:
            return pick_lang_str(lang, "Mounts", "Reittiere", "\xE5\x9D\x90\xE9\xAA\x91");
        case CompletionPoiKind::Faction:
            return pick_lang_str(lang, "Factions", "Fraktionen", "\xE9\x98\xB5\xE8\x90\xA5");
        case CompletionPoiKind::WorldPuzzleChest:
            return pick_lang_str(lang, "Puzzles", "Raetsel", "\xE8\xB0\x9C\xE9\xA2\x98");
    }
    return "POIs";
}

const char* cleanup_target_kind_display_name(CleanupTargetKind kind, UiLanguage lang) noexcept {
    switch (kind) {
        case CleanupTargetKind::Quest:
            return pick_lang_str(lang, "Quest", "Quest", "\xE4\xBB\xBB\xE5\x8A\xA1");
        case CleanupTargetKind::Memory:
            return pick_lang_str(lang, "Memory", "Erinnerung", "\xE8\xAE\xB0\xE5\xBF\x86");
        case CleanupTargetKind::Bounty:
            return pick_lang_str(lang, "Bounty", "Kopfgeld", "\xE6\x82\xAC\xE8\xB5\x8F");
        case CleanupTargetKind::Teleporter:
            return pick_lang_str(lang, "Abyss Nexus", "Abyss-Nexus", "\xE6\xB7\xB1\xE6\xB8\x8A\xE6\x9E\xA2\xE7\xBA\xBD");
        case CleanupTargetKind::Poi:
            return pick_lang_str(lang, "Discovery", "Entdeckung", "\xE6\x8E\xA2\xE7\xB4\xA2");
    }
    return "Target";
}

std::vector<RegionCompletionSummary> compute_region_completion_summaries(const QuestWorldSnapshot& snap) {
    constexpr WorldRegion kRegions[] = {
        WorldRegion::All,
        WorldRegion::Hernand,
        WorldRegion::Pailune,
        WorldRegion::Demeniss,
        WorldRegion::Delesyia,
        WorldRegion::CrimsonDesert,
        WorldRegion::Abyss,
        WorldRegion::Archive,
    };
    std::vector<RegionCompletionSummary> out;
    out.reserve(std::size(kRegions));
    for (WorldRegion r : kRegions) {
        RegionCompletionSummary s{};
        s.region = r;
        out.push_back(s);
    }

    auto slot_for = [&](WorldRegion r) -> size_t {
        switch (r) {
            case WorldRegion::Hernand: return 1;
            case WorldRegion::Pailune: return 2;
            case WorldRegion::Demeniss: return 3;
            case WorldRegion::Delesyia: return 4;
            case WorldRegion::CrimsonDesert: return 5;
            case WorldRegion::Abyss: return 6;
            case WorldRegion::Archive: return 7;
            default: return 0;
        }
    };

    auto bump = [&](CompletionCounter RegionCompletionSummary::* member, WorldRegion r, bool done) {
        (out[0].*member).total += 1u;
        if (done) (out[0].*member).done += 1u;
        const size_t idx = slot_for(r);
        if (idx > 0 && idx < out.size()) {
            (out[idx].*member).total += 1u;
            if (done) (out[idx].*member).done += 1u;
        }
    };

    for (const auto& q : snap.quests) {
        if (q.category == QuestCategory::World) continue;
        bump(&RegionCompletionSummary::quests, q.region, q.lifecycle == QuestLifecycleStatus::Completed);
    }
    for (const auto& m : snap.memory_fragments) {
        bump(&RegionCompletionSummary::memories, m.region, m.is_learned);
    }
    for (const auto& b : snap.bounties) {
        bump(&RegionCompletionSummary::bounties, b.region, b.status == BountyStatus::Completed);
    }
    for (const auto& tp : snap.teleporters) {
        bump(&RegionCompletionSummary::teleporters, tp.region, tp.is_unlocked);
    }
    for (const auto& p : snap.completion_pois) {
        switch (p.kind) {
            case CompletionPoiKind::MountTaming:
                bump(&RegionCompletionSummary::mounts, p.region, p.is_completed);
                break;
            case CompletionPoiKind::Faction:
                bump(&RegionCompletionSummary::factions, p.region, p.is_completed);
                break;
            case CompletionPoiKind::WorldPuzzleChest:
                bump(&RegionCompletionSummary::puzzles, p.region, p.is_completed);
                break;
            default:
                bump(&RegionCompletionSummary::pois, p.region, p.is_completed);
                break;
        }
    }
    return out;
}

std::vector<size_t> filter_and_sort_completion_pois(
    const std::vector<CompletionPoiEntry>& pois,
    WorldRegion region_filter,
    CompletionPoiKind kind_filter,
    bool show_completed,
    std::string_view search_query) {
    std::vector<size_t> out;
    out.reserve(pois.size());
    for (size_t i = 0; i < pois.size(); ++i) {
        const auto& p = pois[i];
        if (!show_completed && p.is_completed) continue;
        if (region_filter != WorldRegion::All && p.region != region_filter) continue;
        if (kind_filter != CompletionPoiKind::All && p.kind != kind_filter) continue;
        if (!search_query.empty()) {
            const bool hit = contains_icase(p.title, search_query) ||
                             contains_icase(p.subtitle, search_query) ||
                             contains_icase(p.internal_name, search_query);
            if (!hit) continue;
        }
        out.push_back(i);
    }
    std::sort(out.begin(), out.end(), [&](size_t a, size_t b) {
        const auto& pa = pois[a];
        const auto& pb = pois[b];
        if (pa.is_completed != pb.is_completed) return !pa.is_completed;
        const bool ha = pa.has_coord && pa.distance_m >= 0.0f;
        const bool hb = pb.has_coord && pb.distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb && std::fabs(pa.distance_m - pb.distance_m) > 1.0f) {
            return pa.distance_m < pb.distance_m;
        }
        return pa.title < pb.title;
    });
    return out;
}

VendorItemCategory classify_vendor_item_category(
    std::string_view item_internal,
    std::string_view item_name,
    std::string_view merchant_role) noexcept {
    auto has_any = [&](std::initializer_list<const char*> needles) noexcept -> bool {
        for (const char* n : needles) {
            if (contains_icase(item_internal, n) || contains_icase(item_name, n)) {
                return true;
            }
        }
        return false;
    };
    if (has_any({"permit", "ticket", "deed", "voucher", "contract", "blueprint", "recipe", "scroll",
                 "strongbox", "key", "book", "tome", "journal", "letter", "map", "token", "emblem"})) {
        return VendorItemCategory::SpecialMisc;
    }
    if (has_any({"barding", "saddle", "stirrup", "horse", "mount", "chamfron", "horseshoe", "wagon", "ship", "boat"})) {
        return VendorItemCategory::MountsTransport;
    }
    if (has_any({"sword", "blade", "axe", "bow", "spear", "shield", "armor", "plate", "helm", "helmet",
                 "cloak", "gauntlet", "glove", "boot", "greave", "cuirass", "tunic", "hat", "hood",
                 "ring", "necklace", "earring", "belt", "amulet", "weapon", "equip", "outfit", "costume", "attire"})) {
        return VendorItemCategory::WeaponsGear;
    }
    if (has_any({"potion", "elixir", "tonic", "bandage", "salve", "food", "bread", "meat", "stew", "soup",
                 "cheese", "wine", "beer", "herb", "apple", "berry", "fish", "arrow", "bolt",
                 "ammo", "bomb", "grenade", "flask", "meal", "ration", "juice"})) {
        return VendorItemCategory::ConsumablesFood;
    }
    if (has_any({"iron", "steel", "copper", "silver", "gold", "ingot", "leather", "hide", "pelt",
                 "wood", "timber", "plank", "cloth", "fabric", "linen", "silk", "wool", "thread",
                 "stone", "brick", "crystal", "shard", "bone", "feather", "coal", "dye",
                 "powder", "dust", "seed", "grain", "wheat", "barley", "flour", "nail", "rope"})) {
        return VendorItemCategory::MaterialsCrafting;
    }
    if (contains_icase(merchant_role, "stable") || contains_icase(merchant_role, "mount")) {
        return VendorItemCategory::MountsTransport;
    }
    if (contains_icase(merchant_role, "blacksmith") || contains_icase(merchant_role, "weapon") ||
        contains_icase(merchant_role, "armor") || contains_icase(merchant_role, "tailor") ||
        contains_icase(merchant_role, "jewel")) {
        return VendorItemCategory::WeaponsGear;
    }
    if (contains_icase(merchant_role, "apothec") || contains_icase(merchant_role, "alchem") ||
        contains_icase(merchant_role, "cook") || contains_icase(merchant_role, "tavern") ||
        contains_icase(merchant_role, "inn") || contains_icase(merchant_role, "baker") ||
        contains_icase(merchant_role, "butcher") || contains_icase(merchant_role, "grocer") ||
        contains_icase(merchant_role, "fish")) {
        return VendorItemCategory::ConsumablesFood;
    }
    if (contains_icase(merchant_role, "material") || contains_icase(merchant_role, "lumber") ||
        contains_icase(merchant_role, "mine") || contains_icase(merchant_role, "craft")) {
        return VendorItemCategory::MaterialsCrafting;
    }
    return VendorItemCategory::SpecialMisc;
}

const char* vendor_item_category_label(VendorItemCategory cat, UiLanguage lang) noexcept {
    switch (cat) {
        case VendorItemCategory::All:               return pick_lang_str(lang, "All", "Alle", "全部");
        case VendorItemCategory::WeaponsGear:       return pick_lang_str(lang, "Gear", "Ausruest.", "装备");
        case VendorItemCategory::ConsumablesFood:   return pick_lang_str(lang, "Food/Ammo", "Verbrauch", "消耗品");
        case VendorItemCategory::MaterialsCrafting: return pick_lang_str(lang, "Materials", "Material", "材料");
        case VendorItemCategory::MountsTransport:   return pick_lang_str(lang, "Mounts", "Reittiere", "坐骑");
        case VendorItemCategory::SpecialMisc:       return pick_lang_str(lang, "Misc", "Sonstiges", "其他");
    }
    return "All";
}

std::vector<VendorDirectoryEntry> build_vendor_directory(
    const std::vector<VendorItemOffer>& offers,
    WorldRegion region_filter,
    bool buyable_only) {
    std::unordered_map<uint32_t, size_t> idx_by_npc;
    std::vector<VendorDirectoryEntry> out;
    out.reserve(512);
    for (const auto& v : offers) {
        if (buyable_only && !v.is_buyable) continue;
        if (region_filter != WorldRegion::All && v.region != region_filter) continue;
        const auto cat = classify_vendor_item_category(v.item_internal, v.item_name, v.merchant_role);
        const uint32_t bit = 1u << static_cast<uint32_t>(cat);
        auto it = idx_by_npc.find(v.npc_sched_idx);
        if (it == idx_by_npc.end()) {
            idx_by_npc[v.npc_sched_idx] = out.size();
            VendorDirectoryEntry e{};
            e.npc_sched_idx = v.npc_sched_idx;
            e.category = v.category;
            e.region = v.region;
            e.merchant_name = v.merchant_name;
            e.merchant_role = v.merchant_role;
            e.buyable_count = v.is_buyable ? 1u : 0u;
            e.total_count = 1u;
            e.category_mask = bit;
            e.has_coord = v.has_coord;
            e.x = v.x;
            e.y = v.y;
            e.z = v.z;
            e.distance_m = v.distance_m;
            e.compass_dir = v.compass_dir;
            out.push_back(std::move(e));
        } else {
            auto& e = out[it->second];
            ++e.total_count;
            if (v.is_buyable) ++e.buyable_count;
            e.category_mask |= bit;
            if (!e.has_coord && v.has_coord) {
                e.has_coord = true;
                e.x = v.x;
                e.y = v.y;
                e.z = v.z;
                e.distance_m = v.distance_m;
                e.compass_dir = v.compass_dir;
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const VendorDirectoryEntry& a, const VendorDirectoryEntry& b) {
        const bool ha = a.has_coord && std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool hb = b.has_coord && std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb) {
            const int da = static_cast<int>(std::floor(a.distance_m));
            const int db = static_cast<int>(std::floor(b.distance_m));
            if (da != db) return da < db;
        }
        if (a.buyable_count != b.buyable_count) return a.buyable_count > b.buyable_count;
        return a.merchant_name < b.merchant_name;
    });
    return out;
}

std::vector<size_t> filter_and_sort_vendor_offers(
    const std::vector<VendorItemOffer>& offers,
    WorldRegion region_filter,
    bool buyable_only,
    std::string_view search_query,
    VendorItemCategory category_filter,
    uint32_t filter_npc_sched_idx) {
    std::vector<size_t> out;
    out.reserve(offers.size());
    for (size_t i = 0; i < offers.size(); ++i) {
        const auto& v = offers[i];
        if (filter_npc_sched_idx != 0xFFFFFFFFu && v.npc_sched_idx != filter_npc_sched_idx) continue;
        if (buyable_only && !v.is_buyable) continue;
        if (region_filter != WorldRegion::All && v.region != region_filter) continue;
        if (category_filter != VendorItemCategory::All) {
            const auto cat = classify_vendor_item_category(v.item_internal, v.item_name, v.merchant_role);
            if (cat != category_filter) continue;
        }
        if (!search_query.empty()) {
            const bool hit = contains_icase(v.item_name, search_query) ||
                             contains_icase(v.item_internal, search_query) ||
                             contains_icase(v.merchant_name, search_query) ||
                             contains_icase(v.merchant_role, search_query) ||
                             contains_icase(v.unlock_hint, search_query);
            if (!hit) continue;
        }
        out.push_back(i);
    }
    std::sort(out.begin(), out.end(), [&](size_t a, size_t b) {
        const auto& va = offers[a];
        const auto& vb = offers[b];
        if (va.is_buyable != vb.is_buyable) return va.is_buyable;
        const bool ha = va.has_coord && std::isfinite(va.distance_m) && va.distance_m >= 0.0f;
        const bool hb = vb.has_coord && std::isfinite(vb.distance_m) && vb.distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb) {
            const int da = static_cast<int>(std::floor(va.distance_m));
            const int db = static_cast<int>(std::floor(vb.distance_m));
            if (da != db) return da < db;
        }
        if (va.item_name != vb.item_name) return va.item_name < vb.item_name;
        return va.merchant_name < vb.merchant_name;
    });
    return out;
}

std::vector<ProgressionGuideItem> build_progression_guide(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    UiLanguage lang,
    uint32_t category_mask) {
    std::vector<ProgressionGuideItem> out;
    out.reserve(128);
    if (category_mask == 0u) {
        category_mask = kCleanupMaskAll;
    }

    const bool have_player = is_coord_nonzero(snap.player_x, snap.player_y, snap.player_z);

    if ((category_mask & kCleanupMaskQuests) != 0u) {
    // Group all quests by parent_quest_idx so we can identify questline order, active steps,
    // what completing an active step unlocks next, and which not-started steps are locked behind an earlier step.
    std::unordered_map<uint16_t, std::vector<const QuestEntry*>> chains;
    for (const auto& q : snap.quests) {
        if (q.parent_quest_idx != 0xFFFFu) {
            chains[q.parent_quest_idx].push_back(&q);
        }
    }
    for (auto& kv : chains) {
        std::sort(kv.second.begin(), kv.second.end(), [](const QuestEntry* a, const QuestEntry* b) {
            return a->mission_idx < b->mission_idx;
        });
    }

    for (const auto& q : snap.quests) {
        if (q.lifecycle == QuestLifecycleStatus::Completed) continue;
        if (q.category == QuestCategory::Challenge && !q.is_active_journal_quest) continue;
        if (region_filter != WorldRegion::All && q.region != region_filter) continue;
        // Bounties are listed cleanly from snap.bounties below so they are not duplicated as a fake 12-step questline.
        if (contains_icase(q.internal_name, "_Wanted") || contains_icase(q.title, "Bounty Notice")) continue;

        const ObjectiveCoord& best = q.best_coord;
        const bool has_best = best.valid && is_coord_nonzero(best.x, best.y, best.z);
        ProgressionGuideItem item{};
        item.kind = CleanupTargetKind::Quest;
        item.unique_id = q.mission_key;
        item.region = q.region;
        item.title = q.title;
        item.questline_name = !q.parent_quest_title.empty()
            ? q.parent_quest_title
            : std::string(quest_category_display_name(q.category, lang));
        item.is_main_story = (q.category == QuestCategory::Main);
        if (has_best) {
            item.has_coord = true;
            item.x = best.x;
            item.y = best.y;
            item.z = best.z;
            item.is_sky_layer = (best.y > 1200.0f);
            if (have_player) {
                item.distance_m = horizontal_distance(snap.player_x, snap.player_z, best.x, best.z);
                item.compass_dir = bearing_to_compass(compute_bearing_deg(snap.player_x, snap.player_z, best.x, best.z));
            }
        }

        // Analyze questline chain position and earlier/next missions.
        size_t pos_in_chain = 0;
        size_t chain_len = 1;
        const QuestEntry* earlier_incomplete = nullptr;
        const QuestEntry* next_in_chain = nullptr;
        if (q.parent_quest_idx != 0xFFFFu) {
            const auto cit = chains.find(q.parent_quest_idx);
            if (cit != chains.end() && cit->second.size() > 1) {
                const auto& vec = cit->second;
                chain_len = vec.size();
                for (size_t i = 0; i < vec.size(); ++i) {
                    if (vec[i]->mission_key == q.mission_key) {
                        pos_in_chain = i;
                        if (i + 1 < vec.size() && vec[i + 1]->lifecycle != QuestLifecycleStatus::Completed) {
                            next_in_chain = vec[i + 1];
                        }
                        break;
                    }
                    if (vec[i]->lifecycle != QuestLifecycleStatus::Completed) {
                        earlier_incomplete = vec[i];
                    }
                }
            }
        }

        if (q.is_active_journal_quest || q.lifecycle == QuestLifecycleStatus::InProgress) {
            item.tier = ProgressionTier::ActiveQuestline;
            item.status_badge = pick_lang_str(lang, "ACTIVE", "AKTIV", "进行中");
            if (chain_len > 1 && next_in_chain) {
                char buf[256];
                std::snprintf(buf, sizeof(buf),
                    pick_lang_str(lang,
                        "Questline step %zu/%zu (%s). Finish this to unlock: %s.",
                        "Questreihe Schritt %zu/%zu (%s). Schaltet frei: %s.",
                        "任务线第 %zu/%zu 步（%s）。完成后解锁：%s。"),
                    pos_in_chain + 1, chain_len, item.questline_name.c_str(), next_in_chain->title.c_str());
                item.unlock_explanation = buf;
            } else if (chain_len > 1) {
                char buf[256];
                std::snprintf(buf, sizeof(buf),
                    pick_lang_str(lang,
                        "Final step %zu/%zu of %s. Follow the current objective to finish this questline.",
                        "Letzter Schritt %zu/%zu von %s. Folge dem Ziel zum Abschluss.",
                        "最终步 %zu/%zu（%s）。跟随目标完成该任务线。"),
                    pos_in_chain + 1, chain_len, item.questline_name.c_str());
                item.unlock_explanation = buf;
            } else {
                item.unlock_explanation = pick_lang_str(lang,
                    "Active in your journal. Pin and complete the current objective.",
                    "Aktiv im Tagebuch. Ziel markieren und abschliessen.",
                    "已在日志中激活，可直接标记并完成当前目标。");
            }
        } else if (earlier_incomplete != nullptr) {
            item.tier = ProgressionTier::LockedPrerequisite;
            item.status_badge = pick_lang_str(lang, "LOCKED", "GESPERRT", "未解锁");
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                pick_lang_str(lang,
                    "Locked step %zu/%zu: complete '%s' first to unlock this path.",
                    "Gesperrter Schritt %zu/%zu: Schliesse zuerst '%s' ab.",
                    "未解锁步骤 %zu/%zu：请先完成 '%s'。"),
                pos_in_chain + 1, chain_len, earlier_incomplete->title.c_str());
            item.unlock_explanation = buf;
        } else {
            item.tier = ProgressionTier::UnlockedNextStep;
            item.status_badge = pick_lang_str(lang, "UNLOCKED", "OFFEN", "可接取");
            if (chain_len > 1 && next_in_chain) {
                char buf[256];
                std::snprintf(buf, sizeof(buf),
                    pick_lang_str(lang,
                        "Starts questline (%s, %zu steps) -> unlocks '%s'. If NPC has no dialogue, raise Trust or check time of day.",
                        "Startet Questreihe (%s, %zu Schritte) -> '%s'. Ohne Dialog: Vertrauen/Tageszeit pruefen.",
                        "开启任务线（%s，共 %zu 步）-> 解锁 '%s'。若NPC无对话请提升好感或检查时间。"),
                    item.questline_name.c_str(), chain_len, next_in_chain->title.c_str());
                item.unlock_explanation = buf;
            } else {
                item.unlock_explanation = pick_lang_str(lang,
                    "Available to start. If the quest giver offers no dialogue yet, raise NPC Trust ('?' topics) or check time of day.",
                    "Bereit zum Start. Wenn der NPC keinen Dialog anbietet, Vertrauen ('?'-Themen) erhoehen oder Tageszeit pruefen.",
                    "可接取任务。若NPC暂未提供对话，请先通过 '?' 话题提升好感度或检查游戏时间。");
            }
        }
        out.push_back(std::move(item));
    }
    } // end kCleanupMaskQuests

    // Include missing Visione Memory Fragments when kCleanupMaskMemories is enabled.
    if ((category_mask & kCleanupMaskMemories) != 0u) {
        std::vector<const MemoryFragmentEntry*> missing_mems;
        for (const auto& m : snap.memory_fragments) {
            if (m.is_learned) continue;
            if (region_filter != WorldRegion::All && m.region != region_filter) continue;
            if (!is_coord_nonzero(m.x, m.y, m.z)) continue;
            missing_mems.push_back(&m);
        }
        std::sort(missing_mems.begin(), missing_mems.end(), [](const MemoryFragmentEntry* a, const MemoryFragmentEntry* b) {
            const bool ha = std::isfinite(a->distance_m) && a->distance_m >= 0.0f;
            const bool hb = std::isfinite(b->distance_m) && b->distance_m >= 0.0f;
            if (ha != hb) return ha;
            if (ha && hb) {
                const int da = static_cast<int>(std::floor(a->distance_m));
                const int db = static_cast<int>(std::floor(b->distance_m));
                if (da != db) return da < db;
            }
            return a->knowledge_key < b->knowledge_key;
        });
        const size_t mem_cap = (category_mask == kCleanupMaskMemories) ? 60u : 15u;
        for (size_t i = 0; i < missing_mems.size() && i < mem_cap; ++i) {
            const auto* m = missing_mems[i];
            ProgressionGuideItem item{};
            item.kind = CleanupTargetKind::Memory;
            item.unique_id = m->knowledge_key;
            item.region = m->region;
            item.title = m->title;
            item.questline_name = !m->group_label.empty()
                ? m->group_label
                : std::string(pick_lang_str(lang, "Visione Memory", "Erinnerung", "记忆碎片"));
            item.tier = ProgressionTier::UnlockedNextStep;
            item.status_badge = pick_lang_str(lang, "MEMORY", "ERINN.", "记忆");
            item.is_sky_layer = (m->y > 1200.0f);
            item.has_coord = true;
            item.x = m->x;
            item.y = m->y;
            item.z = m->z;
            item.distance_m = m->distance_m;
            item.compass_dir = m->compass_dir;
            item.unlock_explanation = !m->description.empty()
                ? m->description
                : std::string(pick_lang_str(lang,
                    "Unlearned Visione Memory Fragment. Approach and interact with it to learn.",
                    "Ungelerntes Erinnerungsfragment. Naehe suchen und interagieren.",
                    "未学习的记忆碎片。靠近并交互即可获取。"));
            out.push_back(std::move(item));
        }
    }

    // Include open/active Bounties in the selected region.
    if ((category_mask & kCleanupMaskBounties) != 0u) {
    for (const auto& b : snap.bounties) {
        if (b.status == BountyStatus::Completed) continue;
        if (region_filter != WorldRegion::All && b.region != region_filter) continue;
        ProgressionGuideItem item{};
        item.kind = CleanupTargetKind::Bounty;
        item.unique_id = b.mission_key;
        item.region = b.region;
        item.title = b.title;
        item.questline_name = pick_lang_str(lang, "Regional Bounty", "Kopfgeld", "区域悬赏");
        const ObjectiveCoord& bc = b.outlaw_coord.valid ? b.outlaw_coord : b.turnin_coord;
        if (bc.valid && is_coord_nonzero(bc.x, bc.y, bc.z)) {
            item.has_coord = true;
            item.x = bc.x;
            item.y = bc.y;
            item.z = bc.z;
            item.is_sky_layer = (bc.y > 1200.0f);
            if (have_player) {
                item.distance_m = horizontal_distance(snap.player_x, snap.player_z, bc.x, bc.z);
                item.compass_dir = bearing_to_compass(compute_bearing_deg(snap.player_x, snap.player_z, bc.x, bc.z));
            }
        }
        if (b.status == BountyStatus::Active) {
            item.tier = ProgressionTier::ActiveQuestline;
            item.status_badge = pick_lang_str(lang, "BOUNTY", "KOPFGELD", "悬赏中");
            item.unlock_explanation = pick_lang_str(lang,
                "Active bounty: defeat the outlaw and turn in at the regional board.",
                "Aktives Kopfgeld: Ziel besiegen und am regionalen Brett abgeben.",
                "进行中的悬赏：追踪击败目标后返回区域悬赏板交付。");
        } else {
            item.tier = ProgressionTier::UnlockedNextStep;
            item.status_badge = pick_lang_str(lang, "BOUNTY", "KOPFGELD", "悬赏");
            item.unlock_explanation = pick_lang_str(lang,
                "Pick up this poster from the regional Bounty Board first, then defeat the outlaw.",
                "Zuerst am regionalen Kopfgeldbrett annehmen, dann Ziel besiegen.",
                "先在区域悬赏板接取通缉令，然后击败目标。");
        }
        out.push_back(std::move(item));
    }
    } // end kCleanupMaskBounties

    // Include missing Abyss Nexus teleporters (with clear Abyss / Sky Layer explanation).
    if ((category_mask & kCleanupMaskTeleporters) != 0u) {
    std::vector<const TeleporterEntry*> missing_tps;
    for (const auto& tp : snap.teleporters) {
        if (tp.is_unlocked) continue;
        if (region_filter != WorldRegion::All && tp.region != region_filter) continue;
        if (!is_coord_nonzero(tp.x, tp.y, tp.z)) continue;
        missing_tps.push_back(&tp);
    }
    std::sort(missing_tps.begin(), missing_tps.end(), [](const TeleporterEntry* a, const TeleporterEntry* b) {
        const bool ha = std::isfinite(a->distance_m) && a->distance_m >= 0.0f;
        const bool hb = std::isfinite(b->distance_m) && b->distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb) {
            const int da = static_cast<int>(std::floor(a->distance_m));
            const int db = static_cast<int>(std::floor(b->distance_m));
            if (da != db) return da < db;
        }
        return a->knowledge_key < b->knowledge_key;
    });
    const size_t tp_cap = (region_filter == WorldRegion::Abyss) ? 30u : 12u;
    for (size_t i = 0; i < missing_tps.size() && i < tp_cap; ++i) {
        const auto* tp = missing_tps[i];
        ProgressionGuideItem item{};
        item.kind = CleanupTargetKind::Teleporter;
        item.unique_id = tp->knowledge_key;
        item.region = tp->region;
        item.title = tp->title;
        item.questline_name = pick_lang_str(lang, "Abyss Nexus", "Abyss-Nexus", "深渊枢纽");
        item.tier = ProgressionTier::UnlockedNextStep;
        item.is_sky_layer = (tp->kind == TeleporterKind::SkyIsland || tp->region == WorldRegion::Abyss || tp->y > 1200.0f);
        item.has_coord = true;
        item.x = tp->x;
        item.y = tp->y;
        item.z = tp->z;
        item.distance_m = tp->distance_m;
        item.compass_dir = tp->compass_dir;
        if (item.is_sky_layer) {
            item.status_badge = pick_lang_str(lang, "ABYSS", "ABYSS", "深渊层");
            item.unlock_explanation = pick_lang_str(lang,
                "Abyss / Sky layer Nexus. Advance Main & Abyss story quests to unseal new Abyss sections, then attune this pedestal.",
                "Abyss-/Himmelsschicht-Nexus. Haupt- & Abyss-Story weiterspielen, um neue Sektionen zu oeffnen, dann aktivieren.",
                "深渊/天空层枢纽。推进主线与深渊剧情解锁新的深渊区域后，交互激活此传送点。");
        } else {
            item.status_badge = pick_lang_str(lang, "NEXUS", "NEXUS", "传送点");
            item.unlock_explanation = pick_lang_str(lang,
                "Unattuned Abyss Nexus teleporter. Approach and interact with the pedestal to unlock fast travel.",
                "Inaktiver Abyss-Nexus. Naehe suchen und Podest aktivieren fuer Schnellreise.",
                "未激活的深渊枢纽传送点。靠近并与底座交互即可解锁快速传送。");
        }
        out.push_back(std::move(item));
    }
    } // end kCleanupMaskTeleporters

    // Include missing POIs / Knowledge / Mounts / Factions / Puzzles when kCleanupMaskPois is enabled.
    if ((category_mask & kCleanupMaskPois) != 0u) {
        std::vector<const CompletionPoiEntry*> missing_pois;
        for (const auto& p : snap.completion_pois) {
            if (p.is_completed) continue;
            if (region_filter != WorldRegion::All && p.region != region_filter) continue;
            if (!p.has_coord || !is_coord_nonzero(p.x, p.y, p.z)) continue;
            missing_pois.push_back(&p);
        }
        std::sort(missing_pois.begin(), missing_pois.end(), [](const CompletionPoiEntry* a, const CompletionPoiEntry* b) {
            const bool ha = std::isfinite(a->distance_m) && a->distance_m >= 0.0f;
            const bool hb = std::isfinite(b->distance_m) && b->distance_m >= 0.0f;
            if (ha != hb) return ha;
            if (ha && hb) {
                const int da = static_cast<int>(std::floor(a->distance_m));
                const int db = static_cast<int>(std::floor(b->distance_m));
                if (da != db) return da < db;
            }
            return a->unique_id < b->unique_id;
        });
        const size_t poi_cap = (category_mask == kCleanupMaskPois) ? 80u : 20u;
        for (size_t i = 0; i < missing_pois.size() && i < poi_cap; ++i) {
            const auto* p = missing_pois[i];
            ProgressionGuideItem item{};
            item.kind = CleanupTargetKind::Poi;
            item.unique_id = p->unique_id;
            item.region = p->region;
            item.title = p->title;
            item.questline_name = !p->subtitle.empty()
                ? p->subtitle
                : std::string(completion_poi_kind_display_name(p->kind, lang));
            item.tier = ProgressionTier::UnlockedNextStep;
            item.status_badge = pick_lang_str(lang, "POI", "ORT", "探索");
            item.is_sky_layer = (p->region == WorldRegion::Abyss || p->y > 1200.0f);
            item.has_coord = true;
            item.x = p->x;
            item.y = p->y;
            item.z = p->z;
            item.distance_m = p->distance_m;
            item.compass_dir = p->compass_dir;
            item.unlock_explanation = !p->description.empty()
                ? p->description
                : (item.is_sky_layer
                    ? std::string(pick_lang_str(lang,
                        "Sky / Abyss layer discovery. Switch World Map to Sky Layer (Middle Mouse / R3) and enter via a ground Spire gate.",
                        "Himmelsschicht-Entdeckung. Weltkarte per Mausrad / R3 auf Himmelsschicht umschalten.",
                        "天空/深渊层探索点。在地图按中键 / R3 切换至天空层，通过地面尖塔进入。"))
                    : std::string(pick_lang_str(lang,
                        "Undiscovered location or knowledge entry. Pin and visit this coordinate to discover it.",
                        "Unentdeckter Ort oder Wissenseintrag. Markieren und besuchen zum Entdecken.",
                        "未发现的地标或知识条目。标记并前往该坐标即可解锁。")));
            out.push_back(std::move(item));
        }
    }

    // Sort: Active Questlines first (Main Story first, then nearest), then Unlocked Next Steps (Quests -> Bounties -> Teleporters), then Locked Prerequisites.
    std::sort(out.begin(), out.end(), [](const ProgressionGuideItem& a, const ProgressionGuideItem& b) {
        if (a.tier != b.tier) return static_cast<uint8_t>(a.tier) < static_cast<uint8_t>(b.tier);
        if (a.tier == ProgressionTier::ActiveQuestline && a.is_main_story != b.is_main_story) {
            return a.is_main_story;
        }
        if (a.kind != b.kind) return static_cast<uint8_t>(a.kind) < static_cast<uint8_t>(b.kind);
        const bool ha = a.has_coord && std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool hb = b.has_coord && std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb) {
            const int da = static_cast<int>(std::floor(a.distance_m));
            const int db = static_cast<int>(std::floor(b.distance_m));
            if (da != db) return da < db;
        }
        return a.title < b.title;
    });
    return out;
}

std::string build_region_progression_hint(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    UiLanguage lang) {
    if (region_filter == WorldRegion::Abyss) {
        uint32_t abyss_tp_done = 0, abyss_tp_tot = 0;
        for (const auto& tp : snap.teleporters) {
            if (tp.region == WorldRegion::Abyss || tp.kind == TeleporterKind::SkyIsland) {
                ++abyss_tp_tot;
                if (tp.is_unlocked) ++abyss_tp_done;
            }
        }
        char buf[320];
        std::snprintf(buf, sizeof(buf),
            pick_lang_str(lang,
                "Abyss Guide (%u/%u Sky Nexus attuned): Sealed Abyss sections unlock via Main Story & Abyss questlines. Attune each Nexus pedestal to open fast travel to higher sky islands.",
                "Abyss-Guide (%u/%u Himmels-Nexus aktiv): Versiegelte Abyss-Sektionen oeffnen ueber Haupt- & Abyss-Quests. Aktiviere jedes Podest fuer weitere Inseln.",
                "深渊指引（已激活 %u/%u 天空枢纽）：未开放的深渊区域需推进主线与深渊任务解锁，激活各枢纽后可前往更多空岛。"),
            abyss_tp_done, abyss_tp_tot);
        return buf;
    }
    return pick_lang_str(lang,
        "Order: Active questlines first -> Unlocked next steps -> Locked prerequisites. If an unlocked NPC has no dialogue, raise NPC Trust ('?' chat topics) or check time of day.",
        "Reihenfolge: Aktive Questreihen -> Offene Schritte -> Gesperrte Voraussetzungen. Ohne NPC-Dialog: Vertrauen ('?'-Themen) oder Tageszeit pruefen.",
        "排序：进行中任务线 -> 可接取步骤 -> 未解锁前置。若可接取NPC无对话，请通过 '?' 话题提升好感度或检查时间。");
}

PuzzleGuideCategory classify_puzzle_guide_category(
    std::string_view internal_name,
    std::string_view title,
    std::string_view subtitle,
    bool is_sky_or_abyss) noexcept {
    auto has_any = [&](std::initializer_list<const char*> needles) noexcept -> bool {
        for (const char* n : needles) {
            if (contains_icase(internal_name, n) || contains_icase(title, n) || contains_icase(subtitle, n)) {
                return true;
            }
        }
        return false;
    };
    if (has_any({"brazier", "torch", "flame", "fire", "cresset", "slumber", "frost", "lightning", "storm", "element"})) {
        return PuzzleGuideCategory::BrazierElemental;
    }
    if (has_any({"statue", "ruin", "pillar", "sunrise", "pedestal", "altar", "monolith", "sanctum"})) {
        return PuzzleGuideCategory::StatueRuin;
    }
    if (is_sky_or_abyss || has_any({"abyss", "spire", "skybridge", "sky_island", "skyisland", "nexus", "portal", "restoration", "axiom"})) {
        return PuzzleGuideCategory::AbyssUnlock;
    }
    return PuzzleGuideCategory::ChestMechanism;
}

namespace {

struct SpecificPuzzleSolution {
    const char* name_substr;
    const char* en;
    const char* de;
};

constexpr SpecificPuzzleSolution kSpecificPuzzleSolutions[] = {
    {"tree of slumber",
     "Sword-stab central pillar slots: 1) Opposite entrance, rotate CW until left ring sits just above ground; 2) Move 1 slot CW, rotate CW until left pillar locks flush; 3) Move 1 slot CW, rotate CCW until all pillars glow blue. Jump into lava to reset.",
     "Schwertstich in zentrale Saeulen-Slots: 1) Gegenueber Eingang, im Uhrzeigersinn bis linker Ring knapp ueber Boden liegt; 2) 1 Slot weiter CW, drehen bis linke Saeule buendig einrastet; 3) 1 Slot weiter CW, gegen Uhrzeigersinn bis alle blau leuchten."},
    {"sanctorum of darkness",
     "Drop to lower level for Frozen Battery under force field; hit grey pillar with Axiom Force, ride moving platform to lantern to power 2nd laser, glide across and use Blinding Flash on 2nd light source, then Axiom Force + Force Push the terminal.",
     "Unten Gefrorene Batterie unter Kraftfeld holen, graue Saeule mit Axiom-Kraft treffen, Plattform zur Laterne fahren (2. Laser), hinuebergleiten, Blendblitz auf 2. Lichtquelle, dann Axiom-Kraft + Machtstoss auf Terminal."},
    {"loop of life",
     "Take the left path atop Sanctorum of Darkness to the teleporter. Ascend the shifting vertical platforms using Force Palm bursts, slot the ascending power batteries into the central pedestals to stabilize the path, then hit the exit switch.",
     "Linken Pfad auf dem Sanctorum of Darkness zum Teleporter nehmen. Bewegliche Plattformen mit Machthand-Schueben erklimmen, Batterien in zentrale Podeste einsetzen und Ausgangsschalter betaetigen."},
    {"ice cradle",
     "Musical chiming room (buttons 1-5 left to right): hit with Focus Light in exact order 5 -> 1 -> 2 -> 3 -> 4 -> 5 -> 1 -> 1. Then return to the prior room and Force Palm (R3) up through the ceiling opening. (Chest: block floor lasers with an Abyss Fragment.)",
     "Klang-Raetsel (Knoepfe 1-5 von links nach rechts): Mit Fokuslicht exakt 5 -> 1 -> 2 -> 3 -> 4 -> 5 -> 1 -> 1 treffen. Zurueck im Vorraum per Machthand (R3) durch die Deckenoeffnung hochkatapultieren."},
    {"courtyard of precision",
     "Use Bow Focus Shot to lock onto all floating yellow squares simultaneously and release before they rotate out of alignment. Repeat counter-clockwise around the courtyard (unlocks Lightning).",
     "Mit Bogen-Fokusschuss alle schwebenden gelben Quadrate gleichzeitig anvisieren und abfeuern, bevor sie sich wegdrehen. Gegen den Uhrzeigersinn wiederholen (schaltet Blitz frei)."},
    {"secret garden",
     "Accessed via Sanctorum of Insight: drop south, place the floating cube with Axiom Force as a stepping stone to the flat power cell on the far right, slot it under the left laser ball, and aim the beam onto the top-right square target.",
     "Ueber Sanctorum of Insight: Nach Sueden absteigen, schwebenden Wuerfel mit Axiom-Kraft als Trittstein zur flachen Energiezelle rechts setzen, unter linker Laserkugel einlegen und Strahl auf oberes rechtes Ziel richten."},
    {"skyloop bridge",
     "Match the reference setup on the close-left ring: adjust the 3 far-left rings and both right-side pillars to mirror its exact layout. Falling off resets progress.",
     "Vorlage am nahen linken Ring spiegeln: die 3 hinteren linken Ringe und beide rechten Saeulen exakt gleich ausrichten. Abstuerzen setzt das Raetsel zurueck."},
    {"roots of truth",
     "Slot scattered cubes into their receptacles to open paths. For high gaps: Double Jump, trigger Force Palm 3 times in quick succession, then Glide.",
     "Verstreute Wuerfel in die Fassungen setzen. Fuer hohe Luecken: Doppelsprung, 3x schnell hintereinander Machthand ausloesen und dann gleiten."},
    {"riddle square",
     "Timed aerial ring-racing trial (unlocks Storm Veil / Wind Lv.1): keep boost active continuously and pre-aim your camera toward each next ring before clearing the current one.",
     "Zeitkritischer Flug-Ring-Parcours (schaltet Sturm/Wind Lv.1 frei): Boost durchgehend halten und Kamera schon vor jedem Ring auf den naechsten ausrichten."},
    {"sanctum of transcendence",
     "Blast the heavy locked door with a charged Force Palm, smash the destructible bismuth walls to free trapped energy cores, and slot them into the central circular mechanism.",
     "Schwere Tuer mit aufgeladener Machthand aufsprengen, zerstoerbare Wismut-Waende einschlagen, um Energiekerne zu befreien, und alle Kerne in den zentralen Mechanismus einsetzen."},
    {"path of serpents",
     "Near Bowsprit Cape: gather standard and medium batteries (check elevated ledges) to power the structure, then weave through the winding laser corridor to restore the Abyss.",
     "Nahe Bowsprit Cape: Standard- und mittlere Batterien (auch auf erhoehten Simsen) einsammeln, Struktur mit Strom versorgen und durch den gewundenen Laserkorridor navigieren."},
    {"passage of malice",
     "Accessed via Spire of Frost: disable entry lasers via nearby power conduits, then move reflective blocks to align the internal beam path and clear the corrupted nodes (rewards Fruit of Life & Frostward II).",
     "Ueber Turm des Frosts: Eingangslaser ueber Stromleitungen deaktivieren, reflektierende Bloecke zur Strahlausrichtung verschieben und korrumpierte Knoten loesen (Frucht des Lebens & Frostschutz II)."},
    {"crescent skybridge",
     "Align the orange spheres and connect the power cables while timing jumps and glides across the shifting floating platforms.",
     "Orangefarbene Kugeln ausrichten, Energiekabel verbinden und zeitlich abgestimmt ueber die beweglichen Plattformen springen und gleiten."},
    {"vault of vengeance",
     "Clear the enemy waves guarding the room, trigger the central platform switch, and dodge moving lasers and collapsing tiles to reach the exit gate.",
     "Gegnerwellen besiegen, zentralen Plattformschalter aktivieren und beweglichen Lasern sowie einstuerzenden Platten bis zum Ausgang ausweichen."},
    {"precipice of truth",
     "Reached via the side skybridge gate near Axiom Archive. Map landing spots across crumbling platforms and ride air currents with momentum-boosted glides.",
     "Ueber das seitliche Himmelsbruecken-Tor beim Axiom-Archiv erreichbar. Landepunkte auf broeckelnden Plattformen planen und Aufwinde zum Gleiten nutzen."},
    {"dimensional labyrinth",
     "Portal maze where wrong exits reset to the start: inspect subtle architectural clues in each room to pick the non-repeating portal.",
     "Portal-Labyrinth (falsche Portale setzen an den Anfang zurueck): auf feine architektonische Unterschiede achten, um das richtige Portal zu waehlen."},
    {"tomb of perdition",
     "Clear entrance guards, cross crumbling platforms past hazards, retrieve the hidden power core from the side alcove, and slot it into the central socket.",
     "Eingangswachen besiegen, broeckelnde Plattformen ueberqueren, versteckten Energiekern aus der Seitennische holen und in den zentralen Sockel einsetzen."},
    {"monolith crown",
     "Scale the floating crown and activate the tucked-away switches hidden behind the back structural rings to align the monolith pieces.",
     "Schwebende Krone erklimmen und die hinter den hinteren Strukturringen versteckten Schalter aktivieren, um die Monolithen auszurichten."},
    {"chaos forest",
     "Manage stamina while climbing and gliding across the canopy skyway leading directly into Roots of Truth.",
     "Ausdauer beim Klettern und Gleiten ueber den Baumkronen-Himmelsweg Richtung Roots of Truth einteilen."},
    {"altar of solitude",
     "Clear obstructions around the altar and activate the core glyphs and light-beam mechanisms in sequence matching the ambient glowing markers.",
     "Hindernisse am Altar beseitigen und Glyphen-/Lichtstrahl-Mechanismen in der Reihenfolge der leuchtenden Markierungen aktivieren."},
    {"throne of truth",
     "Manipulate platform heights and rotate energy sources to match the glowing wall markers while keeping activating switches powered.",
     "Plattformhoehen anpassen und Energiequellen auf die leuchtenden Wandmarkierungen ausrichten, waehrend die Schalter aktiv bleiben."},
    {"origin of thoughts",
     "Interact with the room's pillars in the sequential order carved into the surrounding architecture.",
     "Mit den Saeulen des Raums in der Reihenfolge interagieren, die in die umliegende Architektur gemeisselt ist."},
    {"forgotten altar",
     "Clear nearby enemies, gather displaced power fuses or energy seeds around the monolith, and slot them into the altar to raise the platform.",
     "Gegner besiegen, verstreute Sicherungen/Energiesamen rund um den Monolithen einsammeln und in den Altar einsetzen."},
    {"dimensional bonds",
     "Post-Main-Story endgame Abyss trial unlocked after completing all 8 Spires and the main campaign.",
     "Endgame-Abyss-Pruefung nach Abschluss aller 8 Tuerme und der Hauptstory."},
    {"sanctorum of insight",
     "Main-story Abyss hub leading directly into the Secret Garden skybridge.",
     "Hauptstory-Abyss-Knotenpunkt mit direktem Zugang zur Secret-Garden-Himmelsbruecke."},
    {"axiom archive",
     "Central Abyss hub; revisit its side skybridge gates after unlocking later Spires to reach Precipice of Truth.",
     "Zentraler Abyss-Knotenpunkt; spaeter ueber die seitlichen Himmelsbruecken-Tore fuer Precipice of Truth erneut besuchen."},
    // Ancient Ruins & Abyss Cresset World Puzzles (Hernand, Pailune, Demeniss, Delesyia)
    {"screaming vault",
     "Drop into the cellar ruins, pass spike traps, and align 3 wall discs: Left = '8' symbol upright; Middle = two spiral circles at top; Right = stick figure with bow facing right (unlocks Memory of Turbulence).",
     "In Kellerruinen absteigen, Stachelfallen passieren, 3 Wandscheiben ausrichten: Links = '8' aufrecht; Mitte = zwei Spiralen oben; Rechts = Strichmaennchen mit Bogen nach rechts (Erinnerung der Turbulenz)."},
    {"azure moon",
     "Navigate past flame traps in the underground labyrinth near Pororin Village and press the 5 correct P- and F-shaped rune slabs on the chamber walls (any order) to open the gate (unlocks Memory of Tide).",
     "An Flammenfallen im unterirdischen Labyrinth bei Pororin vorbei und die 5 richtigen P- und F-Runen an den Waenden in beliebiger Reihenfolge druecken (Erinnerung der Gezeiten)."},
    {"hidden chamber of wisdom",
     "3x3 elemental wall puzzle (use Force Current): Wind = Top-Middle, Lightning = Top-Right, Ice = Mid-Left, Fire = Lower-Left (rewards Memories of the Northern Winds).",
     "3x3-Elementarwand (Machtstrom nutzen): Wind = Oben-Mitte, Blitz = Oben-Rechts, Eis = Mitte-Links, Feuer = Unten-Links (Erinnerungen der Nordwinde)."},
    {"duskwood waterside",
     "Checker-grid puzzle: pick up the white stone near the Abyss Cresset and place it to complete a straight line of 5 stones (clear blocking bushes or crabs if needed).",
     "Brett-Raetsel: Weissen Stein nahe dem Abyss-Feuerkorb aufheben und so platzieren, dass eine gerade Reihe aus 5 Steinen entsteht (Buesche/Krabben beseitigen)."},
    {"dragon's stone chamber",
     "Use Visione at the shadowy soldier cliff wall, push the tree-painted center wall to enter, then rotate the 3 interior dials (Sun, Scorpion, Spiral) to match the Anvil Hill mural clues (Memories of Abundance).",
     "Visione an der Schatten-Soldaten-Felswand nutzen, mittlere Baum-Wand aufschieben und die 3 inneren Scheiben (Sonne, Skorpion, Spirale) nach den Wandbildern ausrichten."},
    {"halssius conflux",
     "Activate the spinning dial with Sword Stab and align statue light beams across 3 phases to match: Plate, Scales, Harp, Pitcher, Horse.",
     "Drehscheibe mit Schwertstich aktivieren und die Statuen-Lichtstrahlen ueber 3 Phasen auf Teller, Waage, Harfe, Krug und Pferd ausrichten."},
    {"hunter's cabin",
     "Equip your Lantern (glows blue near targets) and ignite all unlit stone torches around the graveyard perimeter to slide open the central crypt doors.",
     "Laterne ausruesten (leuchtet blau in Zielnaehe) und alle unbeleuchteten Steinfackeln rund um den Friedhof entzuenden, um die zentrale Gruft zu oeffnen."},
    {"precipice of echoes",
     "Strict floor-sigil path grid south of Fort Perwin: step across the glowing sigil tiles in sequence without stepping off or hitting a wrong tile (any mistake resets to start).",
     "Boden-Siegel-Pfad suedlich von Fort Perwin: Leuchtende Siegelplatten der Reihe nach betreten, ohne daneben zu treten (jeder Fehler setzt an den Anfang zurueck)."},
    {"silverwolf mountain",
     "Push the large stone blocks in front of the walls to uncover hidden statues, then shoot glowing pillar strips with your bow so Left = Axe, Middle = Sword, Right = Shield.",
     "Grosse Steinbloecke vor den Waenden verschieben, um Statuen freizulegen, dann leuchtende Saeulenstreifen mit Bogen treffen: Links = Axt, Mitte = Schwert, Rechts = Schild."},
    {"five-finger mountain",
     "Push stone blocks aside to reveal rotating statues, then shoot glowing pillar strips with your bow to match the central statue weapons: Left = Axe, Middle = Sword, Right = Shield.",
     "Steinbloecke wegschieben, dann leuchtende Saeulenstreifen mit dem Bogen auf die Waffen der Mittelstatue abstimmen: Links = Axt, Mitte = Schwert, Rechts = Schild."},
    {"black wall",
     "Lift and clear the heavy stone slab blocking the ruin entrance to descend into the hidden underground chamber and activate the Cresset.",
     "Schwere Steinplatte vor dem Ruineneingang anheben/beseitigen, um in die unterirdische Kammer zum Abyss-Feuerkorb zu gelangen."},
    {"trembling woods",
     "Clock-dial winch puzzle: use Sword Stab to rotate the dials and align the sun at 2 o'clock with the star symbols, draining the water to expose the Abyss Cresset.",
     "Uhren-Winden-Raetsel: Mit Schwertstich die Scheiben drehen, Sonne auf 2-Uhr-Position mit Sternsymbolen ausrichten und Wasser ablassen."},
    {"bamboo forest",
     "Pot-stacking physics puzzle (Seonangdang): pick up the scattered clay jars and stack them centered on the base jar (largest at bottom, up to 4 high) in front of the Cresset.",
     "Topf-Stapel-Raetsel (Seonangdang): Verstreute Tonkruege aufheben und mittig (groesster unten, bis zu 4 hoch) vor dem Feuerkorb uebereinanderstapeln."},
    {"seonangdang",
     "Pot-stacking physics puzzle: pick up the scattered clay jars and stack them centered on the base jar (largest at bottom, up to 4 high) in front of the Cresset.",
     "Topf-Stapel-Raetsel: Verstreute Tonkruege aufheben und mittig (groesster unten, bis zu 4 hoch) vor dem Feuerkorb uebereinanderstapeln."},
    {"beardtree hills",
     "Burn entrance vines with Blinding Flash, shoot platform ropes with your bow to cross, then use Force Palm to push both the Up and Down arrow blocks (rewards Forgotten Memory).",
     "Ranken am Eingang mit Blendblitz verbrennen, Plattformseile mit Bogen durchtrennen und per Machthand sowohl den Auf- als auch den Ab-Pfeilblock druecken."},
    {"memory-laden ruins",
     "Burn entrance vines with Blinding Flash, shoot platform ropes with your bow to cross, then use Force Palm to push both the Up and Down arrow blocks (rewards Forgotten Memory).",
     "Ranken am Eingang mit Blendblitz verbrennen, Plattformseile mit Bogen durchtrennen und per Machthand sowohl den Auf- als auch den Ab-Pfeilblock druecken."},
    {"timberdale cliff",
     "Burn pit thorns with Blinding Flash; use Axiom Force + Force Current on wall switches: Middle wall = 2nd from right; Right wall = mid-bottom, top-right, mid-right; Back/Left wall = top-left, bottom-left, top-mid, mid-bottom, bottom-right, top-right.",
     "Dornen mit Blendblitz verbrennen; Axiom-Kraft + Machtstrom an Wandschaltern: Mittelwand = 2. von rechts; Rechte Wand = Mitte-Unten, Oben-Rechts, Mitte-Rechts; Linke Wand = Oben-Links, Unten-Links, Oben-Mitte, Mitte-Unten, Unten-Rechts, Oben-Rechts."},
    {"timberdale gorge",
     "Use a charged heavy attack (LMB + RMB) to break the cracked wall and drain the water, then use Force Palm on the far-left and far-right 4-button sets to reroute power.",
     "Mit aufgeladenem schweren Angriff (LMB + RMB) die Wand durchbrechen und Wasser ablassen, dann per Machthand die ganz linken und rechten 4er-Schaltergruppen aktivieren."},
    {"fuming lands",
     "Rotate the water fountains toward the wall channels (and use Nature's Grasp on barriers in the Desert Mouth trench) to activate the Abyss Cresset.",
     "Wasserbrunnen zu den Wandkanaelen drehen (und im Wuestenmund-Graben Griff der Natur nutzen), um den Abyss-Feuerkorb zu aktivieren."},
    {"smoking lands",
     "Use Nature's Grasp to shift trench maze barriers, gather the hidden Engraved Stones, and slot them at the exit receptacle.",
     "Mit Griff der Natur Waende im Graben-Labyrinth verschieben, versteckte Gravierte Steine sammeln und am Ausgang einsetzen."},
    {"grey forest",
     "Drag the stone mechanism onto the illuminated floor symbol to activate the Abyss Cresset.",
     "Steinmechanismus auf das leuchtende Bodensymbol ziehen, um den Abyss-Feuerkorb zu aktivieren."},
    {"mount benus",
     "Red Light, Green Light statue trial: advance toward the statue only while it is not looking (clear nearby bandits first if needed).",
     "Rotes-Licht-Gruenes-Licht-Statuenpruefung: Nur vorruecken, waehrend die Statue wegschaut (nahe Banditen ggf. zuerst besiegen)."},
    {"blue thicket",
     "Use Nature's Grasp to lift the blocking ruin walls and open the path to the Abyss Cresset.",
     "Mit Griff der Natur die blockierenden Ruinenwaende anheben, um den Weg zum Abyss-Feuerkorb zu oeffnen."},
    {"steel mountains",
     "Acoustic bell puzzle: listen to and follow the musical notes to strike the hanging bells in order.",
     "Glocken-Raetsel: Den Toenen folgen und die haengenden Glocken in der richtigen Reihenfolge anschlagen."},
    {"haunted hill",
     "Dive or look below the surface and use Focus on the underwater mechanism to trigger the Abyss Cresset.",
     "Fokus auf den Unterwasser-Mechanismus anwenden, um den Abyss-Feuerkorb auszuloesen."},
    {"drakesfall gorge",
     "Complete the 'Red Light, Green Light' movement trial: freeze whenever the watcher turns toward you until you reach the goal.",
     "Rotes-Licht-Gruenes-Licht-Pruefung: Sofort stehen bleiben, sobald der Waechter herschaut, bis du das Ziel erreichst."},
    {"everfrost ruins",
     "Match all stone pillar heights to the leftmost reference pillar to unlock the Abyss Cresset.",
     "Alle Steinsaeulen exakt auf die Hoehe der ganz linken Referenzsaeule abstimmen."},
    {"dragon head ruins",
     "Use Sword Stab to slide the floor/wall tiles into place and complete the dragon image.",
     "Mit Schwertstich die Platten verschieben und das Drachenbild vervollstaendigen."},
    {"golden plains",
     "Rotate all stone statues to face inward toward the center pedestal to activate the Abyss Cresset.",
     "Alle Steinstatuen nach innen zum mittleren Podest drehen, um den Abyss-Feuerkorb zu aktivieren."},
    {"wiggling hill",
     "Light the surrounding lanterns and use Nature's Snare to align the ruin mechanisms.",
     "Die umliegenden Laternen entzuenden und mit Schlinge der Natur die Mechanismen ausrichten."},
    {"kingshield mountains",
     "Pick up and stack 3 clay jars neatly on top of the base jar right in front of the Abyss Cresset.",
     "3 Tonkruege sauber auf den Basiskrug direkt vor dem Abyss-Feuerkorb stapeln."},
    {"beardtree hills rock",
     "Walk across the elevated platforms stepping only toward matching symbols to complete the sequence.",
     "Ueber die Plattformen immer in Richtung passender Symbole laufen, um die Sequenz abzuschliessen."},
    {"beardtree hills sunflower",
     "Use Nature's Snare to spin the turbines and power the ruin mechanism.",
     "Mit Schlinge der Natur die Turbinen antreiben, um den Ruinenmechanismus mit Strom zu versorgen."},
    {"longbranch",
     "Spot the hidden glowing orbs around the area and carry/place them into the matching baskets.",
     "Versteckte leuchtende Kugeln in der Umgebung suchen und in die passenden Koerbe legen."},
    {"longroots",
     "Spot the hidden glowing orbs around the area and carry/place them into the matching baskets.",
     "Versteckte leuchtende Kugeln in der Umgebung suchen und in die passenden Koerbe legen."},
    {"longleaf",
     "Spot the hidden glowing orbs around the area and carry/place them into the matching baskets.",
     "Versteckte leuchtende Kugeln in der Umgebung suchen und in die passenden Koerbe legen."},
    {"power regulator",
     "Scholastone Institute (Unfamiliar Workshop): press the 5 buttons in order to repair the broken power regulator.",
     "Scholastone-Institut: Die 5 Knoepfe in der richtigen Reihenfolge druecken, um den Stromregler zu reparieren."},
    {"fractured door",
     "Scholastone Laboratory: light all required floor tiles within 15 moves to open the door to Vargas.",
     "Scholastone-Labor: Alle erforderlichen Bodenplatten innerhalb von 15 Zuegen beleuchten, um die Tuer zu Vargas zu oeffnen."},
    {"sealed ancient gate",
     "Insert the stone pillar into all three sockets to unseal the ancient gate.",
     "Die Steinsaeule in alle drei Fassungen einsetzen, um das antike Tor zu entsiegeln."},
    {"extract the relic",
     "Operate the crane controls above to grab and lift the box relic from below.",
     "Kransteuerung oben bedienen, um das Kisten-Relikt von unten hochzuziehen."},
    {"elixir factory",
     "Activate the cultivation room control unit inside Arboria Castle to restore power.",
     "Steuereinheit im Zuchtraum von Burg Arboria aktivieren."},
};

std::string lookup_specific_puzzle_solution(std::string_view title, std::string_view extra, UiLanguage lang) {
    std::string low(title);
    if (!extra.empty()) {
        low.push_back(' ');
        low.append(extra.data(), extra.size());
    }
    for (char& c : low) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    for (const auto& entry : kSpecificPuzzleSolutions) {
        if (low.find(entry.name_substr) != std::string::npos) {
            return (lang == UiLanguage::German) ? std::string(entry.de) : std::string(entry.en);
        }
    }
    return {};
}

std::string strip_markup_tags(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '<') {
            const size_t close = s.find('>', i + 1);
            if (close != std::string_view::npos) {
                const std::string_view tag = s.substr(i + 1, close - i - 1);
                if (tag.rfind("br", 0) == 0 || tag.rfind("BR", 0) == 0) {
                    if (!out.empty() && out.back() != ' ') {
                        out.push_back(' ');
                    }
                }
                i = close + 1;
                continue;
            }
        }
        out.push_back(s[i]);
        ++i;
    }
    return out;
}

} // namespace

std::string teleporter_unlock_hint(const TeleporterEntry& tp, UiLanguage lang) {
    return lookup_specific_puzzle_solution(tp.title, tp.near_landmark, lang);
}

std::string build_puzzle_solution_hint(
    PuzzleGuideCategory cat,
    std::string_view game_desc,
    bool is_sky_layer,
    UiLanguage lang) {
    std::string base;
    switch (cat) {
        case PuzzleGuideCategory::AbyssUnlock:
            base = is_sky_layer
                ? pick_lang_str(lang,
                    "Sky Island Nexus: Step onto the pad to sync fast travel and look for floating Power Cores or Axiom Force pillars nearby.",
                    "Himmelsinsel-Nexus: Plattform zum Aktivieren betreten und nahe Energiekerne oder Axiom-Saeulen pruefen.",
                    "天空岛枢纽：踏上平台激活传送点，留意附近的能量核心或原力石柱。")
                : pick_lang_str(lang,
                    "Abyss Spire / Nexus: Attune this Nexus pad and check adjacent blue Axiom Force pillars to open its Skybridge.",
                    "Abyss-Turm / Nexus: Nexus-Plattform aktivieren und blaue Axiom-Saeulen fuer die Himmelsbruecke pruefen.",
                    "深渊尖塔/枢纽：激活平台并检查附近的蓝色原力石柱以开启天桥。");
            break;
        case PuzzleGuideCategory::StatueRuin:
            base = pick_lang_str(lang,
                "Rotate all statues to face inward toward the center pedestal until they lock in.",
                "Alle Statuen nach innen zum mittleren Podest drehen, bis sie einrasten.",
                "将所有雕像旋转至朝向中央石台直至锁定。");
            break;
        case PuzzleGuideCategory::BrazierElemental:
            base = pick_lang_str(lang,
                "Ignite unlit braziers in the order shown by nearby wall murals or glowing floor runes.",
                "Unbeleuchtete Feuerschalen in der Reihenfolge der Wandbilder oder Bodenrunen entzuenden.",
                "按附近壁画或发光符文顺序点燃未点亮的火盆。");
            break;
        case PuzzleGuideCategory::ChestMechanism:
        default:
            base = pick_lang_str(lang,
                "Use Blinding Flash for hidden light trails/switches and Axiom Force (TAB/L3) on glowing blocks.",
                "Blendblitz fuer versteckte Lichtspuren/Schalter und Axiom-Kraft (TAB/L3) fuer leuchtende Bloecke nutzen.",
                "使用闪光显现隐藏开关，对发光方块使用原力（TAB/L3）。");
            break;
    }
    const std::string clean_desc = strip_markup_tags(game_desc);
    if (!clean_desc.empty() && clean_desc.size() <= 140u) {
        return clean_desc + "  |  " + base;
    }
    return base;
}

std::vector<PuzzleGuideEntry> build_puzzle_and_abyss_guide(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    PuzzleGuideCategory cat_filter,
    bool show_completed,
    UiLanguage lang) {
    std::vector<PuzzleGuideEntry> out;
    out.reserve(128);

    // 1. Add Abyss / Sky Island Nexus & Spires from snap.teleporters (exclude Housing pads — not puzzles).
    for (const auto& tp : snap.teleporters) {
        if (!show_completed && tp.is_unlocked) continue;
        if (tp.kind == TeleporterKind::Housing) continue;
        const bool is_abyss = (tp.region == WorldRegion::Abyss || tp.kind == TeleporterKind::SkyIsland || tp.y > 1200.0f);
        if (!is_abyss && region_filter != WorldRegion::Abyss) continue;
        if (region_filter != WorldRegion::All && tp.region != region_filter) continue;
        const auto cat = PuzzleGuideCategory::AbyssUnlock;
        if (cat_filter != PuzzleGuideCategory::All && cat_filter != cat) continue;
        PuzzleGuideEntry e{};
        e.category = cat;
        e.unique_id = tp.knowledge_key;
        e.region = tp.region;
        e.title = tp.title;
        e.badge = tp.is_unlocked
            ? pick_lang_str(lang, "DONE", "OK", "完成")
            : pick_lang_str(lang, "ABYSS", "ABYSS", "深渊");
        e.is_completed = tp.is_unlocked;
        e.is_sky_layer = is_abyss;
        e.has_coord = is_coord_nonzero(tp.x, tp.y, tp.z);
        e.x = tp.x;
        e.y = tp.y;
        e.z = tp.z;
        e.distance_m = tp.distance_m;
        e.compass_dir = tp.compass_dir;
        const std::string specific = lookup_specific_puzzle_solution(tp.title, tp.near_landmark, lang);
        e.solution_text = !specific.empty() ? specific : build_puzzle_solution_hint(cat, tp.near_landmark, is_abyss, lang);
        out.push_back(std::move(e));
    }

    // 2. Add World Puzzles, Chests, Ruins, and Abyss POIs from snap.completion_pois (only entries with valid coordinates).
    for (const auto& p : snap.completion_pois) {
        if (!show_completed && p.is_completed) continue;
        if (!p.has_coord) continue;
        if (p.title == "Abyss Nexus") continue;
        if (region_filter != WorldRegion::All && p.region != region_filter) continue;
        const bool is_sky = (p.region == WorldRegion::Abyss || (p.has_coord && p.y > 1200.0f));
        const bool is_puzzle = (p.kind == CompletionPoiKind::WorldPuzzleChest) || is_sky;
        if (!is_puzzle) continue;
        const auto cat = classify_puzzle_guide_category(p.internal_name, p.title, p.subtitle, is_sky);
        if (cat_filter != PuzzleGuideCategory::All && cat_filter != cat) continue;
        const bool is_brazier_sub_poi = (cat == PuzzleGuideCategory::BrazierElemental &&
            p.internal_name.find("Brazier") != std::string::npos);
        const std::string specific = !is_brazier_sub_poi
            ? lookup_specific_puzzle_solution(p.title, p.subtitle, lang)
            : std::string{};
        PuzzleGuideEntry e{};
        e.category = cat;
        e.unique_id = p.unique_id;
        e.region = p.region;
        e.title = p.title;
        if (p.is_completed) {
            e.badge = pick_lang_str(lang, "DONE", "OK", "完成");
        } else if (cat == PuzzleGuideCategory::AbyssUnlock) {
            e.badge = pick_lang_str(lang, "ABYSS", "ABYSS", "深渊");
        } else if (cat == PuzzleGuideCategory::StatueRuin) {
            e.badge = pick_lang_str(lang, "STATUE", "STATUE", "雕像");
        } else if (cat == PuzzleGuideCategory::BrazierElemental) {
            e.badge = pick_lang_str(lang, "BRAZIER", "FEUER", "火盆");
        } else {
            e.badge = pick_lang_str(lang, "PUZZLE", "RAETSEL", "谜题");
        }
        e.is_completed = p.is_completed;
        e.is_sky_layer = is_sky;
        e.has_coord = p.has_coord;
        e.x = p.x;
        e.y = p.y;
        e.z = p.z;
        e.distance_m = p.distance_m;
        e.compass_dir = p.compass_dir;
        e.solution_text = !specific.empty() ? specific : build_puzzle_solution_hint(cat, p.description, is_sky, lang);
        out.push_back(std::move(e));
    }

    std::sort(out.begin(), out.end(), [](const PuzzleGuideEntry& a, const PuzzleGuideEntry& b) {
        if (a.is_completed != b.is_completed) return !a.is_completed;
        const bool ha = a.has_coord && std::isfinite(a.distance_m) && a.distance_m >= 0.0f;
        const bool hb = b.has_coord && std::isfinite(b.distance_m) && b.distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb) {
            const int da = static_cast<int>(std::floor(a.distance_m));
            const int db = static_cast<int>(std::floor(b.distance_m));
            if (da != db) return da < db;
        }
        return a.title < b.title;
    });
    return out;
}

bool select_nearest_cleanup_target(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    uint32_t category_mask,
    const std::vector<uint64_t>& skipped_keys,
    CleanupRouteTarget& out_target,
    uint32_t& out_remaining_count) {
    out_target = CleanupRouteTarget{};
    out_remaining_count = 0;
    bool found = false;
    float best_dist = 1e30f;

    auto is_skipped = [&](CleanupTargetKind kind, uint32_t id) noexcept -> bool {
        const uint64_t key = (static_cast<uint64_t>(kind) << 32) | static_cast<uint64_t>(id);
        for (uint64_t s : skipped_keys) {
            if (s == key) return true;
        }
        return false;
    };

    auto consider = [&](CleanupTargetKind kind, uint32_t id, WorldRegion reg,
                        const std::string& title, const std::string& subtitle,
                        float x, float y, float z) {
        if (region_filter != WorldRegion::All && reg != region_filter) return;
        if (!is_coord_nonzero(x, y, z)) return;
        if (is_skipped(kind, id)) return;
        ++out_remaining_count;
        const float dist = is_coord_nonzero(snap.player_x, snap.player_y, snap.player_z)
            ? horizontal_distance(snap.player_x, snap.player_z, x, z)
            : 0.0f;
        if (!found || dist < best_dist) {
            found = true;
            best_dist = dist;
            out_target.kind = kind;
            out_target.unique_id = id;
            out_target.region = reg;
            out_target.title = title;
            out_target.subtitle = subtitle;
            out_target.x = x;
            out_target.y = y;
            out_target.z = z;
            out_target.distance_m = dist;
            out_target.bearing_deg = compute_bearing_deg(snap.player_x, snap.player_z, x, z);
            out_target.compass_dir = bearing_to_compass(out_target.bearing_deg);
        }
    };

    if ((category_mask & kCleanupMaskMemories) != 0u) {
        for (const auto& m : snap.memory_fragments) {
            if (m.is_learned) continue;
            consider(CleanupTargetKind::Memory, m.knowledge_key, m.region,
                     m.title, m.group_label, m.x, m.y, m.z);
        }
    }
    if ((category_mask & kCleanupMaskTeleporters) != 0u) {
        for (const auto& tp : snap.teleporters) {
            if (tp.is_unlocked) continue;
            consider(CleanupTargetKind::Teleporter, tp.knowledge_key != 0 ? tp.knowledge_key : tp.lg_idx,
                     tp.region, tp.title, tp.near_landmark, tp.x, tp.y, tp.z);
        }
    }
    if ((category_mask & kCleanupMaskBounties) != 0u) {
        for (const auto& b : snap.bounties) {
            if (b.status == BountyStatus::Completed) continue;
            const ObjectiveCoord& c = b.outlaw_coord.valid ? b.outlaw_coord : b.turnin_coord;
            if (!c.valid) continue;
            consider(CleanupTargetKind::Bounty, b.mission_key, b.region,
                     b.title, b.region_title, c.x, c.y, c.z);
        }
    }
    if ((category_mask & kCleanupMaskQuests) != 0u) {
        for (const auto& q : snap.quests) {
            if (q.lifecycle == QuestLifecycleStatus::Completed || q.category == QuestCategory::World) continue;
            if (!q.best_coord.valid || !is_exact_coord_source(q.best_coord.source)) continue;
            consider(CleanupTargetKind::Quest, q.mission_key, q.region,
                     q.title, q.parent_quest_title, q.best_coord.x, q.best_coord.y, q.best_coord.z);
        }
    }
    if ((category_mask & kCleanupMaskPois) != 0u) {
        for (const auto& p : snap.completion_pois) {
            if (p.is_completed || !p.has_coord) continue;
            consider(CleanupTargetKind::Poi, p.unique_id, p.region,
                     p.title, p.subtitle, p.x, p.y, p.z);
        }
    }
    return found;
}

namespace {

struct MountGuideSpec {
    uint32_t id;
    MountGuideCategory category;
    WorldRegion region;
    bool is_permanent;
    const char* badge_en;
    const char* badge_de;
    const char* badge_zh;
    const char* name_en;
    const char* name_de;
    const char* name_zh;
    const char* summary_en;
    const char* summary_de;
    const char* summary_zh;
    const char* loc_en;
    const char* loc_de;
    const char* loc_zh;
    const char* landmark_keys[3];
    const char* steps_en[5];
    const char* steps_de[5];
    const char* steps_zh[5];
};

constexpr MountGuideSpec kMountGuideSpecs[] = {
    {
        1u, MountGuideCategory::FlyingAndMech, WorldRegion::Delesyia, true,
        "[FLYING]", "[FLUG]", "[飞行]",
        "Wyvern (Early Flying Mount)", "Wyvern (Fruehes Flug-Reittier)", "双足飞龙（早期飞行坐骑）",
        "Permanent flying mount unlocked by hatching a hidden Wyvern Egg and feeding the baby pet for 3 in-game days (Patch 1.10+).",
        "Dauerhaftes Flug-Reittier: Verstecktes Wyvern-Ei ausbrueten und das Baby 3 Spieltage lang fuettern (Patch 1.10+).",
        "永久飞行坐骑：找到隐藏的双足飞龙蛋孵化，并连续3个游戏日喂食幼龙即可解锁（1.10+补丁）。",
        "Wyvern's Cradle (SW Delesyia, near Fort Windridge)",
        "Wyvern's Cradle (SW-Delesyia, nahe Fort Windridge)",
        "飞龙摇篮（德勒西亚西南部，温德里奇堡附近）",
        {"Wyvern's Cradle", "Wyvern", "Fort Windridge"},
        {
            "1. Go to Wyvern's Cradle in southwest Delesyia (near Fort Windridge).",
            "2. Enter the center crater and climb the stairs into the pillared cave.",
            "3. Hug the left wall until you see a bismuth mineral blockage with a golden Abyss orb, then break it with Focused Force Palm (screen flashes yellow).",
            "4. Pick up the Wyvern Egg on the right side of the hidden room and hatch it into your Baby Wyvern pet.",
            "5. Summon the Baby Wyvern in the open world and drop Meat near it once per in-game day until Growth Level 3 (~3 days), then interact with 'Grow' to unlock the rideable Wyvern."
        },
        {
            "1. Reise zu Wyvern's Cradle im Suedwesten von Delesyia (nahe Fort Windridge).",
            "2. Geh in den Krater in der Mitte und steig die Treppen in die Saeulenhoehle hinauf.",
            "3. Folge der linken Wand bis zu einer Bismut-Blockade mit goldener Abyss-Kugel und zerstoere sie mit Fokussierter Machthand (Bildschirm blinkt gelb).",
            "4. Heb rechts im geheimen Raum das Wyvern-Ei auf und bruete es als Baby-Wyvern-Begleiter aus.",
            "5. Beschwoere den Baby-Wyvern und lege einmal pro Spieltag Fleisch ab, bis Wachstumsstufe 3 (~3 Tage) erreicht ist. Waehle dann 'Wachsen' fuer das Flug-Reittier."
        },
        {
            "1. 前往德勒西亚西南部的飞龙摇篮（温德里奇堡附近）。",
            "2. 进入中央陨石坑，走上楼梯进入有石柱的洞穴。",
            "3. 紧贴左侧墙壁走，看到带金色深渊球的铋矿石障碍后，使用聚力掌击碎（屏幕会闪黄光）。",
            "4. 在隐藏房间右侧拾取双足飞龙蛋并孵化，获得幼年双足飞龙宠物。",
            "5. 在野外召唤幼龙并在其附近丢下肉类（每个游戏日仅计1次成长），升至成长3级（约3天）后交互选择“成长”，即可永久解锁可骑乘的双足飞龙。"
        }
    },
    {
        2u, MountGuideCategory::FlyingAndMech, WorldRegion::Abyss, true,
        "[FLYING]", "[FLUG]", "[飞行]",
        "Blackstar Dragon (Endgame Flying Mount)", "Blackstar-Drache (Endgame-Flugtier)", "黑星巨龙（终局飞行坐骑）",
        "Permanent endgame dragon mount unlocked automatically through the Chapter 11 Main Story in the Abyss.",
        "Dauerhafter Endgame-Drache, automatisch ueber Kapitel 11 der Hauptstory im Abyss freigeschaltet.",
        "永久终局巨龙坐骑，随主线第11章深渊剧情自动解锁。",
        "Nest of Valor (Main Story Chapter 11)",
        "Nest of Valor (Hauptstory Kapitel 11)",
        "勇者之巢（主线第11章）",
        {"Nest of Valor", "Abyss", ""},
        {
            "1. Progress the Main Story past Chapter 9 (where you ride a dragon temporarily at Nest of Valor).",
            "2. Reach Chapter 11 and enter the endgame Abyss quest sequence.",
            "3. Complete the 'Foreboding Shadow' quest chain and defeat its main boss encounter.",
            "4. Return to the Nest of Valor to permanently register the Blackstar Dragon; summon it anytime with your mount menu (H / D-Pad Up).",
            nullptr
        },
        {
            "1. Spiele die Hauptstory ueber Kapitel 9 hinaus (dort reitest du den Drachen nur kurzzeitig im Nest of Valor).",
            "2. Erreiche Kapitel 11 und starte die Endgame-Questreihe im Abyss.",
            "3. Schliesse die Questreihe 'Foreboding Shadow' inklusive Bosskampf ab.",
            "4. Kehre zum Nest of Valor zurueck, um den Blackstar-Drachen dauerhaft freizuschalten (Rufen ueber H / Steuerkreuz oben).",
            nullptr
        },
        {
            "1. 推进主线剧情超过第9章（第9章在勇者之巢仅为剧情临时骑乘）。",
            "2. 到达第11章并进入深渊终局主线任务。",
            "3. 完成“不祥之影（Foreboding Shadow）”任务线并击败对应主线Boss。",
            "4. 返回勇者之巢即可永久解锁黑星巨龙；随时通过坐骑菜单（H键/十字键上）召唤。",
            nullptr
        }
    },
    {
        3u, MountGuideCategory::FlyingAndMech, WorldRegion::Delesyia, true,
        "[MECH]", "[MECH]", "[机甲]",
        "A.T.A.G. (Armored Combat Mech)", "A.T.A.G. (Gepanzerter Kampf-Mech)", "A.T.A.G.（重装战斗机甲）",
        "Permanent combat exosuit with cannons, thrusters, and flamethrower, crafted in Chapter 11.",
        "Dauerhafter Kampf-Mech mit Kanonen, Schubduesen und Flammenwerfer, herstellbar ab Kapitel 11.",
        "永久战斗机甲坐骑，配备火炮、推进器与火焰喷射器，第11章可制造。",
        "Zargan Tankworks (Gorthak) & Mysterious Iron Pot Workshop",
        "Zargan Tankworks (Gorthak) & Mysterious Iron Pot Workshop",
        "扎尔干坦克工坊（戈尔塔克）与神秘铁锅工坊",
        {"Zargan Tankworks", "Gorthak", "Sanctum of Benediction"},
        {
            "1. Progress the Main Story through Chapter 10 ('Counterattack' / 'Secret Weapon') where you pilot A.T.A.G. temporarily.",
            "2. In Chapter 11, accept the 'New Designs' quest from artisan Marek at Zargan Tankworks (Gorthak) to earn the Small Kuku A.T.A.G. and full A.T.A.G. blueprints.",
            "3. Gather materials: Small Kuku A.T.A.G., 300x Small Batteries, 300x Cogwheels, 2x Power Core (Verse of Sowing), 1x Core of Benediction (Sanctum of Benediction), and 1x Abyss Cell.",
            "4. Craft the A.T.A.G. at Hernand's Mysterious Iron Pot Workshop (or Delesyia Workshop) to unlock it as a permanent summonable mount.",
            nullptr
        },
        {
            "1. Spiele Kapitel 10 ('Counterattack' / 'Secret Weapon'), in dem du den A.T.A.G. erstmals steuerst.",
            "2. Nimm in Kapitel 11 bei Marek in den Zargan Tankworks (Gorthak) die Quest 'New Designs' an fuer den Bauplan von Small Kuku A.T.A.G. und dem vollen A.T.A.G.",
            "3. Sammle: Small Kuku A.T.A.G., 300x Kleine Batterien, 300x Zahnraeder, 2x Power Core (Verse of Sowing), 1x Core of Benediction (Sanctum of Benediction) und 1x Abyss Cell.",
            "4. Stelle den A.T.A.G. in Hernands Mysterious Iron Pot Workshop (oder Delesyia Workshop) als dauerhaftes Reittier her.",
            nullptr
        },
        {
            "1. 推进主线至第10章（反击/秘密武器），体验临时驾驶机甲剧情。",
            "2. 第11章前往戈尔塔克的扎尔干坦克工坊找工匠马雷克接取“新设计（New Designs）”任务，依次获得小型库库机甲与完整A.T.A.G.蓝图。",
            "3. 收集材料：小型库库机甲、小型电池x300、齿轮x300、能量核心-播种诗节x2、祝福核心x1（祝福圣所）、深渊电池x1。",
            "4. 前往赫尔南德神秘铁锅工坊（或德勒西亚工坊）打造，即可永久解锁召唤。",
            nullptr
        }
    },
    {
        4u, MountGuideCategory::FlyingAndMech, WorldRegion::Delesyia, false,
        "[MECH]", "[MECH]", "[机械]",
        "Marni's Mechahorse (Infinite Stamina)", "Marnis Mechahorse (Unendlich Ausdauer)", "马尼的机械马（无限耐力）",
        "Fast infinite-stamina mechanical horse you can steal outside Delesyia (temporary open-world mount; cannot be stabled).",
        "Schnelles mechanisches Pferd mit unendlicher Ausdauer vor Delesyia (temporaer stehlbar, nicht dauerhaft im Stall speicherbar).",
        "高速无限耐力的机械马，可在德勒西亚城外偷取（野外临时坐骑，无法永久登记马厩）。",
        "Stables just south of City of Delesyia South Gate (Eastern Hills)",
        "Stall direkt suedlich des Suedtors von Delesyia (Eastern Hills)",
        "德勒西亚城南门正南方的马厩（东部丘陵）",
        {"Delesyia", "Eastern Hills", ""},
        {
            "1. Travel to the City of Delesyia and exit through the main South Gate.",
            "2. Follow the road straight south to the stables right outside the city walls.",
            "3. Equip any Mask in your inventory first (required to steal), interact to steal the Mechahorse, and ride away to shake off guards.",
            nullptr, nullptr
        },
        {
            "1. Reise nach Delesyia und verlasse die Stadt durch das grosse Suedtor.",
            "2. Folge der Strasse direkt nach Sueden zum Stall ausserhalb der Stadtmauer.",
            "3. Rueste zuerst eine beliebige Maske aus (Pflicht zum Stehlen), stiehl das Mechahorse und reite den Wachen davon.",
            nullptr, nullptr
        },
        {
            "1. 前往德勒西亚城并从主南门出城。",
            "2. 沿大路笔直向南走，到达城墙外的马厩。",
            "3. 先在背包中装备任意面具（偷窃必需），靠近机械马交互偷走并快速摆脱守卫。",
            nullptr, nullptr
        }
    },
    {
        5u, MountGuideCategory::LegendaryHorses, WorldRegion::Pailune, true,
        "[HORSE]", "[PFERD]", "[传奇马]",
        "Royler (Legendary White Horse - Speed)", "Royler (Legendaeres weisses Pferd - Tempo)", "罗伊勒（传奇白马·极速）",
        "Fastest permanent legendary horse in the game; tamed wild in snowy Pailune.",
        "Schnellstes dauerhaftes legendaeres Pferd; wird wild im verschneiten Pailune gezaehmt.",
        "游戏内速度最快的永久传奇马，需在帕伊鲁内雪山野外驯服。",
        "Silverwolf Mountains, Pailune (camp south of the 'P' on the map)",
        "Silverwolf Mountains, Pailune (Lager suedlich vom 'P' auf der Karte)",
        "帕伊鲁内·银狼山脉（地图上Pailune字母P南侧营地附近）",
        {"Silverwolf", "Pailune", ""},
        {
            "1. Prepare Level 6 Stamina (recommended) and light Ice Resistance gear; Royler is the hardest horse to tame.",
            "2. Head to the Silverwolf Mountains in Pailune and search near the camp just south of the letter 'P' on the world map.",
            "3. Crouch and approach Royler slowly, start the taming minigame (mouse/keyboard makes camera tracking easier on PC), and keep balance until tamed.",
            "4. Ride Royler directly to any Stable to register it permanently.",
            nullptr
        },
        {
            "1. Bringe Ausdauer Stufe 6 (empfohlen) und leichte Eisresistenz mit; Royler ist am schwersten zu zaehmen.",
            "2. Reise in die Silverwolf Mountains in Pailune und suche beim Lager suedlich vom 'P' auf der Weltkarte.",
            "3. Schleiche dich langsam an, starte das Zaehm-Minispiel (Maus/Tastatur hilft beim Nachfuehren) und halte die Balance.",
            "4. Reite Royler direkt zu einem Stall, um es dauerhaft zu registrieren.",
            nullptr
        },
        {
            "1. 建议准备6级耐力与轻度抗寒装备（罗伊勒是最难驯服的传奇马）。",
            "2. 前往帕伊鲁内的银狼山脉，在大地图字母P南侧营地附近寻找雪白野马。",
            "3. 蹲下缓慢靠近并开始驯服小游戏（PC端使用键鼠更容易跟准镜头），保持平衡直至驯服。",
            "4. 骑乘罗伊勒前往任意马厩登记，即可永久拥有。",
            nullptr
        }
    },
    {
        6u, MountGuideCategory::LegendaryHorses, WorldRegion::Hernand, true,
        "[HORSE]", "[PFERD]", "[传奇马]",
        "Rokade (Legendary Black Horse - Balanced)", "Rokade (Legendaeres schwarzes Pferd)", "罗卡德（传奇黑马·均衡）",
        "Permanent balanced legendary horse with high survivability; the easiest of the three legendary horses to catch.",
        "Ausgewogenes legendaeres Pferd mit hoher Ausdauer; am leichtesten von den drei legendaeren Pferden zu fangen.",
        "均衡生存型永久传奇黑马，是三匹传奇马中最容易捕捉的一匹。",
        "Steel Mountains lake south of Grace Estate (Hernand)",
        "See in den Steel Mountains suedlich von Grace Estate (Hernand)",
        "赫尔南德·钢铁山脉（格蕾丝庄园南侧湖泊附近）",
        {"Grace Estate", "Steel Mountains", "Hernand"},
        {
            "1. Bring Level 6 Stamina so you do not run out during the taming minigame.",
            "2. Travel to the Steel Mountains in Hernand and search around the lake south of Grace Estate.",
            "3. Approach Rokade quietly, win the taming minigame, and ride it to any Stable to register it permanently.",
            nullptr, nullptr
        },
        {
            "1. Bringe Ausdauer Stufe 6 mit, damit sie beim Zaehmen nicht ausgeht.",
            "2. Reise in die Steel Mountains in Hernand und suche am See suedlich von Grace Estate.",
            "3. Naehere dich leise, schliesse das Zaehm-Minispiel ab und registriere Rokade an einem Stall.",
            nullptr, nullptr
        },
        {
            "1. 建议准备6级耐力，避免驯服中途体力耗尽。",
            "2. 前往赫尔南德钢铁山脉，在格蕾丝庄园南侧湖泊周围寻找漆黑野马。",
            "3. 悄悄靠近完成驯服小游戏，骑回任意马厩登记即可永久保存。",
            nullptr, nullptr
        }
    },
    {
        7u, MountGuideCategory::LegendaryHorses, WorldRegion::Demeniss, true,
        "[HORSE]", "[PFERD]", "[传奇马]",
        "Camora (Legendary Red Horse - Combat)", "Camora (Legendaeres rotes Pferd - Kampf)", "卡莫拉（传奇红马·战斗）",
        "Permanent combat-focused legendary red horse with high attack and defense.",
        "Kampfstarkes legendaeres rotes Pferd mit hohem Angriff und hoher Verteidigung.",
        "高攻高防的战斗型永久传奇红马。",
        "Red River Oasis, west of Tashkalp (southern desert / Demeniss)",
        "Red-River-Oase westlich von Tashkalp (suedliche Wueste / Demeniss)",
        "红河绿洲（塔什卡尔普以西，南部沙漠区域）",
        {"Red River", "Tashkalp", ""},
        {
            "1. Equip Fire/Heat Resistance gear and bring Level 6 Stamina.",
            "2. Travel west of Tashkalp into the Red River oasis area in the southern desert.",
            "3. Spot the red horse Camora, complete the taming minigame, and register it at a Stable.",
            nullptr, nullptr
        },
        {
            "1. Rueste Feuer-/Hitzeresistenz aus und bringe Ausdauer Stufe 6 mit.",
            "2. Reise westlich von Tashkalp in die Red-River-Oase in der suedlichen Wueste.",
            "3. Zaehme das rote Pferd Camora und registriere es dauerhaft an einem Stall.",
            nullptr, nullptr
        },
        {
            "1. 装备抗热/防火装并准备6级耐力。",
            "2. 前往塔什卡尔普以西的红河绿洲区域搜寻红色传奇马。",
            "3. 完成驯服小游戏后骑往任意马厩永久登记。",
            nullptr, nullptr
        }
    },
    {
        8u, MountGuideCategory::LegendaryBeasts, WorldRegion::Pailune, true,
        "[BEAST]", "[BESTIE]", "[传奇兽]",
        "White Bear (Legendary Tank Beast)", "Weisser Baer (Legendaerer Tank)", "白熊（传奇重装巨兽）",
        "Permanent heavy mountain tank mount unlocked by defeating the White Bear and crafting its Sigil of Solidarity at a Witch.",
        "Dauerhafter schwerer Kampfbaer: Besiege den Weissen Baeren und schmiede sein Siegel bei einer Hexe.",
        "永久重装坦克坐骑，击败白熊剥取材料后在女巫处制作团结印记解锁。",
        "West of Five-Finger Mountain Valley Ancient Ruins (NW map edge)",
        "Westlich der Five-Finger Mountain Valley Ancient Ruins (NW-Kartenrand)",
        "五指山谷古代遗迹以西（地图西北边缘巨型骸骨附近）",
        {"Five-Finger", "Sanctum of Solace", ""},
        {
            "1. Equip Level 5 Ice Resistance (such as Frostcursed Armor) because the area is freezing.",
            "2. Travel to the far northwest edge of the map, just west of the Five-Finger Mountain Valley Ancient Ruins near the giant skeleton and Abyss Nexus.",
            "3. Defeat the White Bear and skin it to loot the Claws of the White Bear / White Bear Helm.",
            "4. Bring the drop to any Witch (except Sylvia) -> Abyss Gear -> craft the Sigil of Solidarity, then use it from your inventory to unlock the mount permanently.",
            nullptr
        },
        {
            "1. Rueste Eisresistenz Stufe 5 aus (z. B. Frostcursed-Ruestung), da das Gebiet extrem kalt ist.",
            "2. Reise an den aeussersten Nordwestrand der Karte, westlich der Five-Finger Mountain Valley Ancient Ruins beim Riesenskelett.",
            "3. Besiege den Weissen Baeren und haeute ihn fuer die Klauen / den Helm des Weissen Baeren.",
            "4. Bringe die Beute zu einer Hexe (ausser Sylvia) -> Abyss-Ausruestung -> Sigil of Solidarity herstellen und im Inventar benutzen.",
            nullptr
        },
        {
            "1. 务必穿戴5级抗寒装备（如霜咒护甲），该区域极寒。",
            "2. 前往地图最西北边缘，五指山谷古代遗迹以西的巨型骸骨与深渊节点附近。",
            "3. 击败白熊并剥皮获取白熊利爪/头盔材料。",
            "4. 前往任意女巫处（西尔维娅除外）打造“团结印记（Sigil of Solidarity）”，在背包中使用即可永久解锁。",
            nullptr
        }
    },
    {
        9u, MountGuideCategory::LegendaryBeasts, WorldRegion::Hernand, true,
        "[BEAST]", "[BESTIE]", "[传奇兽]",
        "Silver Fang (Legendary White Wolf)", "Silberzahn (Legendaerer weisser Wolf)", "银牙（传奇白狼）",
        "Permanent fast combat wolf mount unlocked via the House Celeste questline in Hernand and Witch sigil crafting.",
        "Schneller Kampfwolf, freigeschaltet ueber die House-Celeste-Questreihe in Hernand und das Hexen-Siegel.",
        "高速战斗白狼永久坐骑，需完成赫尔南德塞莱斯特家族任务线并制作印记。",
        "Howling Hollow (Hernand region)",
        "Howling Hollow (Region Hernand)",
        "嚎叫谷（赫尔南德地区）",
        {"Howling Hollow", "Sage's Peak", "Hernand"},
        {
            "1. Clear the Hernand faction chains: House Roberts, House Alfonso, House Serkis, Parish of Solumen, and Vellua Fishermen's Guild.",
            "2. Under House Celeste, accept and finish 'Silence from Afar' (follow the golden lantern trail north of Sage's Peak and defeat Black Fang).",
            "3. Complete the follow-up quest 'Howls from the North Gate' so Silver Fang spawns in Howling Hollow.",
            "4. Defeat Silver Fang and skin it for the Fang of Silver Fang.",
            "5. Craft the Sigil of Solidarity (Silver Fang) at any Witch (except Sylvia) and use it from your inventory."
        },
        {
            "1. Schliesse die Hernand-Fraktionsreihen ab: House Roberts, Alfonso, Serkis, Parish of Solumen und Vellua Fishermen's Guild.",
            "2. Nimm bei House Celeste 'Silence from Afar' an (folge der goldenen Laternenlinie noerdlich von Sage's Peak und besiege Black Fang).",
            "3. Schliesse 'Howls from the North Gate' ab, damit Silberzahn in Howling Hollow erscheint.",
            "4. Besiege und haeute Silberzahn fuer den Fangzahn von Silberzahn.",
            "5. Stelle das Sigil of Solidarity bei einer Hexe (ausser Sylvia) her und benutze es im Inventar."
        },
        {
            "1. 完成赫尔南德阵营任务线：罗伯茨家族、阿方索家族、瑟基斯家族、索鲁门教区、维鲁亚渔夫公会。",
            "2. 在塞莱斯特家族下接取并完成“远方的寂静（Silence from Afar）”，在贤者之峰北侧追踪金线击败黑牙。",
            "3. 完成后续任务“北门的嚎叫（Howls from the North Gate）”，银牙将在嚎叫谷刷新。",
            "4. 击败并剥皮获得银牙之牙。",
            "5. 在女巫处（西尔维娅除外）制作团结印记并在背包使用，永久解锁。"
        }
    },
    {
        10u, MountGuideCategory::LegendaryBeasts, WorldRegion::Pailune, true,
        "[BEAST]", "[BESTIE]", "[传奇兽]",
        "Snowwhite Deer (Legendary Swift Deer)", "Schneeweisser Hirsch (Legendaerer Hirsch)", "雪白巨鹿（传奇疾行坐骑）",
        "Permanent swift exploration deer mount unlocked by hunting the Snowwhite Deer in Pailune and crafting its Witch sigil.",
        "Schneller Erkundungs-Hirsch, freigeschaltet durch Jagd in Pailune und Hexen-Siegel.",
        "疾行探索型永久传奇巨鹿，在帕伊鲁内狩猎后找女巫制作印记解锁。",
        "Near Silverwolf Mountain Ruins / Sanctum of Solace ('A' in Pailune)",
        "Nahe Silverwolf Mountain Ruins / Sanctum of Solace ('A' in Pailune)",
        "帕伊鲁内银狼山遗迹 / 慰藉圣所附近（地图Pailune字母A旁）",
        {"Sanctum of Solace", "Silverwolf", "Pailune"},
        {
            "1. Go to Pailune near the Silverwolf Mountain Ancient Ruins and Sanctum of Solace (around the 'A' in Pailune on the map).",
            "2. Look for the grazing deer herd; sneak up using a deer disguise or snipe the Snowwhite Deer from range before it bolts.",
            "3. Skin the carcass to collect the Antlers of the Snow White Deer.",
            "4. Take the antlers to any Witch (except Sylvia) to craft the Sigil of Solidarity and consume it from your inventory.",
            nullptr
        },
        {
            "1. Reise in Pailune zu den Silverwolf Mountain Ancient Ruins / Sanctum of Solace (beim 'A' in Pailune).",
            "2. Suche die Hirschherde, schleiche dich mit Hirsch-Tarnung an oder erlege den weissen Hirsch aus der Ferne.",
            "3. Haeute ihn fuer das Geweih des Schneeweissen Hirsches.",
            "4. Stelle bei einer Hexe (ausser Sylvia) das Sigil of Solidarity her und benutze es im Inventar.",
            nullptr
        },
        {
            "1. 前往帕伊鲁内银狼山遗迹与慰藉圣所附近（大地图Pailune字母A一带）。",
            "2. 找到鹿群，使用鹿皮伪装潜行或远程狙击放倒雪白巨鹿以免其受惊逃跑。",
            "3. 剥皮获取雪白巨鹿鹿角。",
            "4. 前往女巫处制作团结印记并在背包使用即可永久解锁。",
            nullptr
        }
    },
    {
        11u, MountGuideCategory::LegendaryBeasts, WorldRegion::Pailune, true,
        "[BEAST]", "[BESTIE]", "[传奇兽]",
        "Icicle Edge Alpine Ibex (Boss Mount)", "Eiszapfen-Steinbock (Boss-Reittier)", "冰棱高山岩羊（Boss坐骑）",
        "Permanent frost mountain hunter mount unlocked after Chapter 8 Longleaf Tribe quests and defeating Moren.",
        "Dauerhafter Eis-Steinbock, freigeschaltet ab Kapitel 8 ueber die Longleaf-Tribe-Reihe und Boss Moren.",
        "冰霜山地永久坐骑，第8章完成长叶部落任务线并击败莫伦后制作印记解锁。",
        "Longleaf Forest / Ridgehunter Tannery (Pailune)",
        "Longleaf Forest / Ridgehunter Tannery (Pailune)",
        "长叶森林 / 岭猎制革厂（帕伊鲁内）",
        {"Longleaf", "Ridgehunter", "Pailune"},
        {
            "1. Complete Chapter 7 and begin Chapter 8 by reading Jian's Journal.",
            "2. Finish Pailune Militia faction quests to unlock the Skoghorn Tribe chain (including 'Soul Shepherd').",
            "3. Clear the Longleaf Tribe quests ('Longleaf Forest Lost to Darkness' and 'Longroots Lost to Darkness') using wind fans and Axiom Force.",
            "4. Complete 'The Sport Hunter', defeat Moren the Mistwood Huntmaster, and craft the Sigil of Solidarity at a Witch.",
            nullptr
        },
        {
            "1. Schliesse Kapitel 7 ab und starte Kapitel 8 ueber Jians Tagebuch.",
            "2. Erledige die Pailune-Miliz-Quests fuer die Skoghorn-Tribe-Reihe (inkl. 'Soul Shepherd').",
            "3. Schliesse die Longleaf-Tribe-Quests ab (Windraeder + Axiom-Kraft nutzen).",
            "4. Schliesse 'The Sport Hunter' ab, besiege Moren den Mistwood Huntmaster und schmiede das Siegel bei einer Hexe.",
            nullptr
        },
        {
            "1. 完成第7章并阅读简的日志开启第8章。",
            "2. 完成帕伊鲁内民兵阵营任务，解锁斯考格霍恩部落任务线（含灵魂牧羊人）。",
            "3. 使用风扇与公理之力完成长叶部落的黑暗净化任务。",
            "4. 完成“竞技猎手（The Sport Hunter）”，击败迷雾林猎手大师莫伦，在女巫处制作团结印记解锁。",
            nullptr
        }
    },
    {
        12u, MountGuideCategory::LegendaryBeasts, WorldRegion::CrimsonDesert, true,
        "[BEAST]", "[BESTIE]", "[传奇兽]",
        "Rock Tusk Warthog (Legendary Juggernaut)", "Felszahn-Warzenschwein (Boss-Reittier)", "岩牙疣猪（传奇重装野猪）",
        "Permanent heavy warthog mount unlocked by defeating boss Ravok of the Savage Fangs at Bordig Camp.",
        "Schweres Kampf-Warzenschwein, freigeschaltet durch Boss Ravok im Bordig Camp.",
        "重装冲锋型永久疣猪坐骑，在博尔迪格营地击败狂牙拉沃克后制作印记解锁。",
        "Bordig Camp (SE of Tashkalp, NW of Red River, Desert)",
        "Bordig Camp (SO von Tashkalp, NW von Red River, Wueste)",
        "博尔迪格营地（沙漠区，塔什卡尔普东南、红河西北）",
        {"Bordig", "Tashkalp", "Red River"},
        {
            "1. Travel to Bordig Camp in the Crimson Desert region (southeast of Tashkalp, northwest of Red River).",
            "2. Clear out the boar-riding bandits guarding the camp.",
            "3. Defeat the camp boss Ravok of the Savage Fangs and loot his rare beast material.",
            "4. Take the drop to any Witch (except Sylvia) to craft the Sigil of Solidarity and consume it from your inventory.",
            nullptr
        },
        {
            "1. Reise zum Bordig Camp in der Wueste (suedoestlich von Tashkalp, nordwestlich von Red River).",
            "2. Besiege die Warzenschwein-Banditen im Lager.",
            "3. Besiege den Boss Ravok of the Savage Fangs und sammle seine seltene Beute ein.",
            "4. Stelle das Sigil of Solidarity bei einer Hexe (ausser Sylvia) her und benutze es im Inventar.",
            nullptr
        },
        {
            "1. 前往红色沙漠区域的博尔迪格营地（塔什卡尔普东南、红河西北）。",
            "2. 清理营地内的野猪骑兵土匪。",
            "3. 击败Boss狂牙拉沃克并拾取稀有掉落材料。",
            "4. 前往女巫处（西尔维娅除外）制作团结印记并在背包使用，永久解锁。",
            nullptr
        }
    },
    {
        13u, MountGuideCategory::SpecialAndWild, WorldRegion::Demeniss, true,
        "[SPECIAL]", "[SPEZIAL]", "[特殊]",
        "Leaping Kuku Bird (Hatched Mount)", "Kuku-Vogel (Ausgebruetetes Reittier)", "跳跃库库鸟（孵化永久坐骑）",
        "Permanent agile jumping bird mount hatched from a secret egg hidden inside Bloodsteel Camp.",
        "Agiles Sprung-Reittier, ausgebrueht aus einem geheimen Ei im Bloodsteel Camp.",
        "灵活跳跃型永久坐骑，从血钢营地密室获取鸟蛋并孵化解锁。",
        "Bloodsteel Camp (Steel Mountains, southern Demeniss coast)",
        "Bloodsteel Camp (Steel Mountains, Suedkueste Demeniss)",
        "血钢营地（钢铁山脉，德梅尼斯南部海岸）",
        {"Bloodsteel", "Steel Mountains", ""},
        {
            "1. Infiltrate or clear Bloodsteel Camp in the Steel Mountains (south-southeast of Hernand).",
            "2. Find the north tower with a red arrow painted on its lower wall and flip the hidden wall panel.",
            "3. Pick up the Kuku Bird Egg inside and read the Kuku book on the nearby table.",
            "4. Carry the egg to a light-colored active nest on your map (avoid burnt nests), place it inside, wait ~5 minutes, and select 'Hatch'.",
            nullptr
        },
        {
            "1. Schleiche in das Bloodsteel Camp in den Steel Mountains (sued-suedoestlich von Hernand) oder raeume es.",
            "2. Suche den Nordturm mit rotem Pfeil an der unteren Wand und oeffne das geheime Wandpaneel.",
            "3. Nimm das Kuku-Vogel-Ei und lies das Kuku-Buch auf dem Tisch daneben.",
            "4. Bringe das Ei zu einem hellen, aktiven Nest auf der Karte (keine verbrannten Nester), warte ca. 5 Minuten und waehle 'Ausbrueten'.",
            nullptr
        },
        {
            "1. 潜入或清理钢铁山脉的血钢营地（赫尔南德南偏东南方向）。",
            "2. 找到北塔下墙画有红色箭头的位置，翻开隐藏墙板。",
            "3. 拾取库库鸟蛋并阅读旁边桌上的库库鸟书籍。",
            "4. 将蛋带到地图上浅色活跃鸟巢（勿选烧焦的废巢），放入等待约5分钟后选择“孵化”即可永久解锁。",
            nullptr
        }
    },
    {
        14u, MountGuideCategory::SpecialAndWild, WorldRegion::CrimsonDesert, true,
        "[SPECIAL]", "[SPEZIAL]", "[特殊]",
        "Red-Feathered Raptor (Tamed Combat Mount)", "Rotfeder-Raptor (Gezaehmtes Reittier)", "红羽迅猛龙（驯服坐骑）",
        "Fast combat raptor mount obtained by subduing enemy raptor riders in the desert and feeding the raptor Raw Meat.",
        "Schneller Kampf-Raptor: Gegnerische Raptor-Reiter in der Wueste besiegen und mit rohem Fleisch zaehmen.",
        "高速战斗迅猛龙坐骑，在沙漠击败敌方骑手后用生肉驯服。",
        "Arid desert enemy camps (bring Raw Meat from a butcher/pig-sign vendor)",
        "Wuesten-Gegnerlager (Rohes Fleisch beim Metzger/Schweineschild kaufen)",
        "干旱沙漠敌方营地（先在屠夫/猪头标志商人处备好生肉）",
        {"Tashkalp", "Red River", ""},
        {
            "1. Buy or loot Raw Meat first (look for pig-sign butcher stalls in desert towns).",
            "2. Find an arid desert enemy camp where riders are mounted on Red-Feathered Raptors.",
            "3. Knock the rider off, subdue the raptor in combat, then approach carefully and feed it Raw Meat to tame it permanently.",
            nullptr, nullptr
        },
        {
            "1. Besorge zuerst rohes Fleisch (Metzger mit Schweineschild in Wuestenstaedten).",
            "2. Suche ein Gegnerlager in der Wueste mit Rotfeder-Raptor-Reitern.",
            "3. Wirf den Reiter ab, schwaeche den Raptor im Kampf, naehere dich vorsichtig und fuettere ihn mit rohem Fleisch.",
            nullptr, nullptr
        },
        {
            "1. 先购买或打猎准备好生肉（沙漠城镇带猪头标志的肉铺可买）。",
            "2. 前往干旱沙漠中敌方骑乘红羽迅猛龙的营地。",
            "3. 击落骑手并在战斗中制服迅猛龙，随后小心靠近喂食生肉即可驯服。",
            nullptr, nullptr
        }
    },
};

} // namespace

std::vector<MountGuideEntry> build_mount_unlock_guide(
    const QuestWorldSnapshot& snap,
    MountGuideCategory cat_filter,
    std::string_view search_query,
    UiLanguage lang) {

    std::vector<MountGuideEntry> out;
    out.reserve(std::size(kMountGuideSpecs));
    const bool have_player = is_coord_nonzero(snap.player_x, snap.player_y, snap.player_z);

    for (const auto& spec : kMountGuideSpecs) {
        if (cat_filter != MountGuideCategory::All && spec.category != cat_filter) {
            continue;
        }
        MountGuideEntry e{};
        e.id = spec.id;
        e.category = spec.category;
        e.region = spec.region;
        e.is_permanent = spec.is_permanent;
        e.badge = pick_lang_str(lang, spec.badge_en, spec.badge_de, spec.badge_zh);
        e.name = pick_lang_str(lang, spec.name_en, spec.name_de, spec.name_zh);
        e.summary = pick_lang_str(lang, spec.summary_en, spec.summary_de, spec.summary_zh);
        e.location_hint = pick_lang_str(lang, spec.loc_en, spec.loc_de, spec.loc_zh);

        const char* const* raw_steps =
            (lang == UiLanguage::German) ? spec.steps_de :
            (lang == UiLanguage::Chinese) ? spec.steps_zh : spec.steps_en;
        for (size_t s = 0; s < 5u; ++s) {
            if (raw_steps[s] && raw_steps[s][0] != '\0') {
                e.steps.emplace_back(raw_steps[s]);
            }
        }

        if (!search_query.empty()) {
            bool matched = contains_icase(e.name, search_query) ||
                           contains_icase(e.summary, search_query) ||
                           contains_icase(e.location_hint, search_query) ||
                           contains_icase(e.badge, search_query) ||
                           contains_icase(spec.name_en, search_query) ||
                           contains_icase(spec.loc_en, search_query);
            if (!matched) {
                for (const auto& st : e.steps) {
                    if (contains_icase(st, search_query)) {
                        matched = true;
                        break;
                    }
                }
            }
            if (!matched) {
                continue;
            }
        }

        // Resolve live world coordinates from loaded POIs or Abyss Nexus teleporters using verified landmark keys.
        for (size_t k = 0; k < 3u && !e.has_coord; ++k) {
            const char* key = spec.landmark_keys[k];
            if (!key || key[0] == '\0') {
                continue;
            }
            for (const auto& p : snap.completion_pois) {
                if (!p.has_coord || !is_coord_nonzero(p.x, p.y, p.z)) {
                    continue;
                }
                if (contains_icase(p.title, key) || contains_icase(p.subtitle, key)) {
                    e.has_coord = true;
                    e.x = p.x;
                    e.y = p.y;
                    e.z = p.z;
                    e.matched_landmark = p.title;
                    break;
                }
            }
            if (!e.has_coord) {
                for (const auto& tp : snap.teleporters) {
                    if (!is_coord_nonzero(tp.x, tp.y, tp.z)) {
                        continue;
                    }
                    if (contains_icase(tp.title, key) || contains_icase(tp.near_landmark, key)) {
                        e.has_coord = true;
                        e.x = tp.x;
                        e.y = tp.y;
                        e.z = tp.z;
                        e.matched_landmark = !tp.near_landmark.empty() ? tp.near_landmark : tp.title;
                        break;
                    }
                }
            }
        }

        if (e.has_coord && have_player) {
            e.distance_m = horizontal_distance(snap.player_x, snap.player_z, e.x, e.z);
            e.compass_dir = bearing_to_compass(compute_bearing_deg(snap.player_x, snap.player_z, e.x, e.z));
        }

        out.push_back(std::move(e));
    }

    return out;
}

bool is_cleanup_target_completed(
    const QuestWorldSnapshot& snap,
    CleanupTargetKind kind,
    uint32_t unique_id) noexcept {
    switch (kind) {
        case CleanupTargetKind::Memory:
            for (const auto& m : snap.memory_fragments) {
                if (m.knowledge_key == unique_id) return m.is_learned;
            }
            return false;
        case CleanupTargetKind::Teleporter:
            for (const auto& tp : snap.teleporters) {
                const uint32_t tid = (tp.knowledge_key != 0) ? tp.knowledge_key : tp.lg_idx;
                if (tid == unique_id) return tp.is_unlocked;
            }
            return false;
        case CleanupTargetKind::Bounty:
            for (const auto& b : snap.bounties) {
                if (b.mission_key == unique_id) return b.status == BountyStatus::Completed;
            }
            return false;
        case CleanupTargetKind::Quest:
            for (const auto& q : snap.quests) {
                if (q.mission_key == unique_id) return q.lifecycle == QuestLifecycleStatus::Completed;
            }
            return false;
        case CleanupTargetKind::Poi:
            for (const auto& p : snap.completion_pois) {
                if (p.unique_id == unique_id) return p.is_completed;
            }
            return false;
    }
    return false;
}

} // namespace nax::qh

#include "qh_model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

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

std::string build_quest_map_tooltip_description(
    QuestLifecycleStatus status,
    QuestCategory category,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z) {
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

std::vector<size_t> filter_and_sort_vendor_offers(
    const std::vector<VendorItemOffer>& offers,
    WorldRegion region_filter,
    bool buyable_only,
    std::string_view search_query) {
    std::vector<size_t> out;
    out.reserve(offers.size());
    for (size_t i = 0; i < offers.size(); ++i) {
        const auto& v = offers[i];
        if (buyable_only && !v.is_buyable) continue;
        if (region_filter != WorldRegion::All && v.region != region_filter) continue;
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
        const bool ha = va.has_coord && va.distance_m >= 0.0f;
        const bool hb = vb.has_coord && vb.distance_m >= 0.0f;
        if (ha != hb) return ha;
        if (ha && hb && std::fabs(va.distance_m - vb.distance_m) > 1.0f) {
            return va.distance_m < vb.distance_m;
        }
        if (va.item_name != vb.item_name) return va.item_name < vb.item_name;
        return va.merchant_name < vb.merchant_name;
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

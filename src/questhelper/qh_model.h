#pragma once

#include "qh_config.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nax::qh {

enum class CoordSource : uint8_t {
    None = 0,
    DirectMission = 1,
    StageStatic = 2,
    LiveWorldActor = 3,
    NpcSchedule = 4,
    LandmarkFallback = 5,
};

enum class WorldRegion : uint8_t {
    All = 0,
    Hernand = 1,
    Pailune = 2,
    Demeniss = 3,
    Delesyia = 4,
    CrimsonDesert = 5,
    Abyss = 6,
    Archive = 7,
};

enum class BountyStatus : uint8_t {
    NotAccepted = 0,
    Active = 1,
    Completed = 2,
};

enum class QuestCategory : uint8_t {
    All = 0,
    Main = 1,
    Faction = 2,
    Side = 3,
    Challenge = 4,
    World = 5,
    Available = 6,
    Completed = 7,
};

enum class QuestLifecycleStatus : uint8_t {
    NotStarted = 0,
    InProgress = 1,
    Completed = 2,
};

enum class QuestSortMode : uint8_t {
    Distance = 0,
    Name = 1,
    Recent = 2,
};

enum class StepStatus : uint8_t {
    Upcoming = 0,
    Active = 1,
    Completed = 2,
};

enum class NearbyTargetKind : uint8_t {
    Gatherable = 0,
    Npc = 1,
    Enemy = 2,
    Loot = 3,
    Wildlife = 4,
};

struct ObjectiveCoord {
    bool valid = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float radius_m = 0.0f;
    CoordSource source = CoordSource::None;
    std::string stage_name;
};

struct RequiredItemInfo {
    uint16_t item_idx = 0xFFFFu;
    uint32_t item_key = 0;
    std::string internal_name;
    std::string display_name;
    std::string hint_text;
    uint32_t required_count = 0;
    uint64_t owned_count = 0;
};

struct QuestStepInfo {
    uint16_t mission_idx = 0xFFFFu;
    uint32_t mission_key = 0;
    std::string internal_name;
    std::string objective_text;
    StepStatus status = StepStatus::Upcoming;
    ObjectiveCoord coord{};
    std::vector<RequiredItemInfo> required_items;
};

struct QuestEntry {
    uint16_t mission_idx = 0xFFFFu;
    uint32_t mission_key = 0;
    uint16_t parent_quest_idx = 0xFFFFu;
    std::string internal_name;
    std::string title;
    std::string description;
    std::string parent_quest_title;
    QuestCategory category = QuestCategory::Side;
    QuestLifecycleStatus lifecycle = QuestLifecycleStatus::InProgress;
    WorldRegion region = WorldRegion::All;
    uint64_t accept_timestamp = 0;
    bool is_active_journal_quest = false;
    bool is_available_quest = false; // Unlocked 0x0101 / 0x0201 quest ready to accept from quest giver
    bool has_active_sub = false;
    int32_t active_step_index = -1;

    std::vector<QuestStepInfo> steps;

    // Derived best pin target (preferring current active step's coord, falling back to first upcoming step with coord).
    ObjectiveCoord best_coord{};
    int32_t best_coord_step_index = -1;
    bool best_coord_is_upcoming = false;
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

struct NearbyResourceMatch {
    uint32_t actor_key = 0;
    uint32_t static_key = 0;
    NearbyTargetKind kind = NearbyTargetKind::Gatherable;
    std::string display_name;
    std::string internal_name;
    std::string matched_for;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = 0.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

inline constexpr uint64_t kInvalidPinUid = UINT64_MAX;

struct ActivePinStatus {
    bool has_mod_pin = false;
    uint64_t pin_uid = kInvalidPinUid;
    bool is_trace_pin = true;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::string label;
    std::string detail;
};

struct MemoryFragmentEntry {
    uint16_t knowledge_idx = 0xFFFFu;
    uint32_t knowledge_key = 0;
    uint16_t vision_chip_id = 0xFFFFu;
    std::string internal_name;
    std::string title;
    std::string description;
    std::string group_label;
    WorldRegion region = WorldRegion::All;
    bool is_learned = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

struct BountyEntry {
    uint16_t mission_idx = 0xFFFFu;
    uint32_t mission_key = 0;
    uint16_t parent_quest_idx = 0xFFFFu;
    std::string internal_name;
    std::string title;
    std::string description;
    std::string region_title;
    WorldRegion region = WorldRegion::All;
    BountyStatus status = BountyStatus::NotAccepted;
    ObjectiveCoord outlaw_coord{};
    ObjectiveCoord turnin_coord{};
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

enum class TeleporterKind : uint8_t {
    Field = 0,
    SkyIsland = 1,
    Housing = 2,
    Quest = 3,
    BossRush = 4,
};

struct TeleporterEntry {
    uint16_t knowledge_idx = 0xFFFFu;
    uint32_t knowledge_key = 0;
    uint32_t req_level = 1;
    uint32_t lg_idx = 0;
    uint32_t scene_index = 0;
    TeleporterKind kind = TeleporterKind::Field;
    WorldRegion region = WorldRegion::All;
    std::string internal_name;
    std::string title;
    std::string near_landmark;
    bool is_unlocked = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

enum class CompletionPoiKind : uint8_t {
    All = 0,
    LandmarkPoi = 1,
    KnowledgeBook = 2,
    MountTaming = 3,
    Faction = 4,
    WorldPuzzleChest = 5,
};

struct CompletionPoiEntry {
    uint32_t unique_id = 0;
    uint16_t knowledge_idx = 0xFFFFu;
    uint16_t node_idx = 0xFFFFu;
    CompletionPoiKind kind = CompletionPoiKind::LandmarkPoi;
    WorldRegion region = WorldRegion::All;
    std::string internal_name;
    std::string title;
    std::string subtitle;
    std::string description;
    bool is_completed = false;
    bool has_coord = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

enum class MerchantCategory : uint8_t {
    Unknown = 0,
    Blacksmith,
    Weapon,
    Armor,
    Apothecary,
    Stable,
    Cook,
    Tailor,
    Barber,
    Storage,
    Trade,
    Jeweler,
    Material,
    Furniture,
    Fishing,
    GeneralGoods,
    Bookseller,
    Secret,
    Count
};

struct VendorItemOffer {
    uint32_t npc_sched_idx = 0xFFFFFFFFu;
    uint16_t shop_idx = 0xFFFFu;
    uint16_t item_idx = 0xFFFFu;
    MerchantCategory category = MerchantCategory::Unknown;
    WorldRegion region = WorldRegion::All;
    std::string item_name;
    std::string item_internal;
    std::string merchant_name;
    std::string merchant_role;
    std::string unlock_hint;
    int32_t max_stock = -1;
    bool is_buyable = true;
    bool is_sellable = false;
    bool has_coord = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;
};

enum class VendorItemCategory : uint8_t {
    All = 0,
    WeaponsGear = 1,
    ConsumablesFood = 2,
    MaterialsCrafting = 3,
    MountsTransport = 4,
    SpecialMisc = 5,
};

struct VendorDirectoryEntry {
    uint32_t npc_sched_idx = 0xFFFFFFFFu;
    MerchantCategory category = MerchantCategory::Unknown;
    WorldRegion region = WorldRegion::All;
    std::string merchant_name;
    std::string merchant_role;
    uint32_t buyable_count = 0;
    uint32_t total_count = 0;
    uint32_t category_mask = 0;
    bool has_coord = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    std::string compass_dir;
};

inline constexpr uint32_t kCleanupMaskQuests = 1u << 0;
inline constexpr uint32_t kCleanupMaskMemories = 1u << 1;
inline constexpr uint32_t kCleanupMaskBounties = 1u << 2;
inline constexpr uint32_t kCleanupMaskTeleporters = 1u << 3;
inline constexpr uint32_t kCleanupMaskPois = 1u << 4;
inline constexpr uint32_t kCleanupMaskAll = 0x1Fu;

enum class CleanupTargetKind : uint8_t {
    Quest = 0,
    Memory = 1,
    Bounty = 2,
    Teleporter = 3,
    Poi = 4,
};

enum class ProgressionTier : uint8_t {
    ActiveQuestline = 0,
    UnlockedNextStep = 1,
    LockedPrerequisite = 2,
};

enum class PuzzleGuideCategory : uint8_t {
    All = 0,
    AbyssUnlock = 1,
    StatueRuin = 2,
    BrazierElemental = 3,
    ChestMechanism = 4,
};

struct PuzzleGuideEntry {
    PuzzleGuideCategory category = PuzzleGuideCategory::AbyssUnlock;
    uint32_t unique_id = 0;
    WorldRegion region = WorldRegion::All;
    std::string title;
    std::string badge;
    std::string solution_text;
    bool is_completed = false;
    bool is_sky_layer = false;
    bool has_coord = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    std::string compass_dir;
};

struct ProgressionGuideItem {
    ProgressionTier tier = ProgressionTier::UnlockedNextStep;
    CleanupTargetKind kind = CleanupTargetKind::Quest;
    uint32_t unique_id = 0;
    WorldRegion region = WorldRegion::All;
    std::string title;
    std::string questline_name;
    std::string status_badge;
    std::string unlock_explanation;
    bool is_main_story = false;
    bool is_sky_layer = false;
    bool has_coord = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    std::string compass_dir;
};

struct CleanupRouteTarget {
    CleanupTargetKind kind = CleanupTargetKind::Memory;
    uint32_t unique_id = 0;
    WorldRegion region = WorldRegion::All;
    std::string title;
    std::string subtitle;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    float bearing_deg = 0.0f;
    std::string compass_dir;

    uint64_t route_key() const noexcept {
        return (static_cast<uint64_t>(kind) << 32) | static_cast<uint64_t>(unique_id);
    }
};

struct CleanupRouteStatus {
    bool active = false;
    WorldRegion region = WorldRegion::All;
    uint32_t category_mask = kCleanupMaskAll;
    uint32_t completed_in_session = 0;
    uint32_t remaining_count = 0;
    bool has_target = false;
    CleanupRouteTarget current_target{};
};

struct CompletionCounter {
    uint32_t done = 0;
    uint32_t total = 0;
    uint32_t missing() const noexcept { return (total > done) ? (total - done) : 0u; }
    float percent() const noexcept {
        return (total > 0u) ? (100.0f * static_cast<float>(done) / static_cast<float>(total)) : 100.0f;
    }
};

struct RegionCompletionSummary {
    WorldRegion region = WorldRegion::All;
    CompletionCounter quests{};
    CompletionCounter memories{};
    CompletionCounter bounties{};
    CompletionCounter teleporters{};
    CompletionCounter pois{};
    CompletionCounter mounts{};
    CompletionCounter factions{};
    CompletionCounter puzzles{};

    CompletionCounter overall() const noexcept {
        CompletionCounter c{};
        c.done = quests.done + memories.done + bounties.done + teleporters.done +
                 pois.done + mounts.done + factions.done + puzzles.done;
        c.total = quests.total + memories.total + bounties.total + teleporters.total +
                  pois.total + mounts.total + factions.total + puzzles.total;
        return c;
    }
};

struct QuestWorldSnapshot {
    bool world_ready = false;
    bool pin_api_ready = false;
    bool memory_fragments_ready = false;
    bool bounties_ready = false;
    bool teleporters_ready = false;
    bool completion_pois_ready = false;
    bool vendor_catalog_ready = false;
    uint64_t snapshot_tick_ms = 0;
    float player_x = 0.0f;
    float player_y = 0.0f;
    float player_z = 0.0f;
    uint32_t total_loaded_actors = 0;
    uint32_t memory_learned_count = 0;
    uint32_t bounty_completed_count = 0;
    uint32_t teleporter_unlocked_count = 0;
    uint32_t poi_completed_count = 0;
    ActivePinStatus active_pin{};
    CleanupRouteStatus cleanup_route{};
    std::string nearby_filter_label;
    std::vector<QuestEntry> quests;
    std::vector<NearbyResourceMatch> nearby_matches;
    std::vector<MemoryFragmentEntry> memory_fragments;
    std::vector<BountyEntry> bounties;
    std::vector<TeleporterEntry> teleporters;
    std::vector<CompletionPoiEntry> completion_pois;
    std::vector<VendorItemOffer> vendor_offers;
};

// Pure geometry & compass utilities
float horizontal_distance(float x1, float z1, float x2, float z2) noexcept;
float compute_bearing_deg(float px, float pz, float tx, float tz) noexcept;
const char* bearing_to_compass(float bearing_deg) noexcept;
std::string format_distance(float meters);
std::string format_elevation_delta(float player_y, float target_y);
std::string format_coords(float x, float y, float z);

// Pure quest logic
QuestCategory classify_quest_category(
    std::string_view mission_internal,
    std::string_view parent_quest_internal,
    uint8_t mission_group_flag = 0xFFu) noexcept;
bool is_coord_nonzero(float x, float y, float z) noexcept;
bool is_exact_coord_source(CoordSource src) noexcept;
void resolve_best_objective(QuestEntry& entry, float player_x, float player_z);

// Verified native UIMapTextureInfoManager IDs for World Map quest status markers.
inline constexpr uint16_t kTexQuestNotStarted = 0x014Cu; // MapSignExclamation (!)
inline constexpr uint16_t kTexQuestInProgress = 0x01E2u; // Area_MissionTarget (target icon)
inline constexpr uint16_t kTexQuestCompleted = 0x000Bu;  // Actor_StageTargetChecked (checkmark)
inline constexpr uint32_t kQuestMapIconSceneSentinel = 0x5148514Du;    // 'QHQM' non-colliding scene_idx for mod-placed quest icons
inline constexpr uint32_t kModPinMapIconSceneSentinel = 0x5148504Eu;   // 'QHPN' non-colliding scene_idx for active mod pin icon

MerchantCategory classify_merchant_category(std::string_view hint) noexcept;
const char* merchant_category_display_name(MerchantCategory category, UiLanguage lang) noexcept;
std::string format_merchant_category_label(std::string_view tex_name_or_tpl, UiLanguage lang);
std::string build_undiscovered_merchant_tooltip_description(
    std::string_view tex_name_or_tpl,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z);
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
    std::string& out_desc);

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
    std::string& out_desc);

struct QuestMapIconDecision {
    bool should_show = false;
    uint16_t texture_id = 0xFFFFu;
    const char* fallback_template = nullptr;
};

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
    float nearby_radius_m) noexcept;

const char* quest_lifecycle_display_name(QuestLifecycleStatus status, UiLanguage lang) noexcept;
const char* quest_category_display_name(QuestCategory category, UiLanguage lang) noexcept;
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
    std::string_view explanation = {});

std::string build_mod_pin_tooltip_description(
    std::string_view label,
    std::string_view detail,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z);

std::string build_teleporter_map_tooltip_description(
    const TeleporterEntry& tp,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z);

// Filter and sort quests for UI display (returns indices into `quests`).
// By default (`show_world_encounters == false`), only accepted in-journal quests (`is_active_journal_quest`)
// are listed on Active/Main/Faction/Side; selecting `QuestCategory::World` shows unaccepted world triggers.
std::vector<size_t> filter_and_sort_quests(
    const std::vector<QuestEntry>& quests,
    QuestCategory category_filter,
    bool show_world_encounters,
    bool show_challenges,
    std::string_view search_query,
    QuestSortMode sort_mode = QuestSortMode::Recent);

// Case-insensitive UTF-8/ASCII substring match
bool contains_icase(std::string_view haystack, std::string_view needle) noexcept;
bool contains_word_icase(std::string_view haystack, std::string_view needle) noexcept;

// Extract meaningful search tokens from an internal item/mission/gimmick name (e.g. "Fine_Wood" -> ["fine", "wood"]).
std::vector<std::string> tokenize_identifier(std::string_view name);

// Pure Memory Fragment and Bounty classification, filtering, and sorting
bool is_hideable_learned_memory_level_gimmick(std::string_view level_gimmick_name) noexcept;
WorldRegion classify_region_from_identifier(std::string_view identifier) noexcept;
const char* region_display_name(WorldRegion region, UiLanguage lang) noexcept;

std::vector<size_t> filter_and_sort_memory_fragments(
    const std::vector<MemoryFragmentEntry>& fragments,
    WorldRegion region_filter,
    bool show_learned,
    std::string_view search_query);

std::vector<size_t> filter_and_sort_bounties(
    const std::vector<BountyEntry>& bounties,
    WorldRegion region_filter,
    bool show_completed,
    std::string_view search_query);

const char* teleporter_kind_display_name(TeleporterKind kind, UiLanguage lang) noexcept;

std::vector<size_t> filter_and_sort_teleporters(
    const std::vector<TeleporterEntry>& teleporters,
    WorldRegion region_filter,
    bool show_unlocked,
    std::string_view search_query);

// Verified native UIMapTextureInfoManager IDs for Abyss Nexus fast-travel pads.
// Both 0x0103 (Field) and 0x0104 (Sky Island) bind Pearl Abyss's native "MapIcon_Abyss_Ruins_Disabled"
// template (same Abyss Nexus emblem in disabled/grey styling, GroupFilter_Abyss, full WorldMap+MiniMap zoom).
inline constexpr uint16_t kTexAbyssRuinsEnabled = 0x0100u;     // Abyss_Ruins (Blue, fast-travel ready)
inline constexpr uint16_t kTexAbyssRuinsSkyEnabled = 0x0101u;  // Abyss_Ruins_Abyss (Blue Sky Island, fast-travel ready)
inline constexpr uint16_t kTexAbyssRuinsDisabled = 0x0103u;    // Abyss_Ruins_Disabled (Grey/Disabled Field, fast-travel locked)
inline constexpr uint16_t kTexAbyssRuinsSkyDisabled = 0x0104u; // Abyss_Ruins_Abyss_Disabled (Grey/Disabled Sky Island, fast-travel locked)

// Exact UIMapTextureInfo+0x3A UI template names passed in UIMapManager::addIcon arg8 (const char*).
inline constexpr const char* kMapIconTemplateMissingField = "MapIcon_Abyss_Ruins_Disabled";
inline constexpr const char* kMapIconTemplateMissingSky = "MapIcon_Abyss_Ruins_Disabled";

struct TeleporterMapIconDecision {
    bool should_show = true;
    bool allow_fast_travel = true;
    uint16_t target_texture_id = 0xFFFFu;
    uint16_t remove_opposite_texture_id = 0xFFFFu;
    const char* target_template_name = nullptr; // nullptr keeps caller's original arg8 template name
};

// Pure mapping used by the UIMapManager::addIcon hook to differentiate enabled (Blue) vs missing (Grey/Disabled) pads.
TeleporterMapIconDecision decide_teleporter_map_icon(
    uint16_t vanilla_texture_id,
    bool is_unlocked,
    bool reveal_missing_on_map) noexcept;

// Verified native UIMapTextureInfoManager IDs for useful Minimap-only icons (+0x38=0, +0x39=1, +0x3E=0xFFFF)
// that can be mirrored onto the World Map with dynamic localized hover tooltips.
inline constexpr uint16_t kTexDeadBodyLootable = 0x0022u;       // Actor_DeadBody_Lootable
inline constexpr uint16_t kTexDeadBodyLootableSub = 0x0023u;    // Actor_DeadBody_Lootable_Sub
inline constexpr uint16_t kTexTreasureBox = 0x0024u;            // TreasureBox
inline constexpr uint16_t kTexDropItem = 0x0025u;               // DropItem (dropped loot, notes, books)
inline constexpr uint16_t kTexOceanDropBox = 0x0026u;           // OceanDropBox
inline constexpr uint16_t kTexSomethingItem00 = 0x0027u;        // SomethingItem00
inline constexpr uint16_t kTexAbyssTreasureBox = 0x0029u;       // AbyssTreasureBox
inline constexpr uint16_t kTexAbyssTreasureBoxOpened = 0x002Au; // AbyssTreasureBoxOpened
inline constexpr uint16_t kTexPositionFishingSpot = 0x00C5u;    // PositionFishingSpot
inline constexpr uint16_t kTexDialogIcon = 0x00C6u;             // Dialog_Icon
inline constexpr uint16_t kTexDialogInteraction = 0x00C7u;      // Dialog_Icon_Interaction
inline constexpr uint16_t kTexGimmickItemBackPack = 0x014Au;    // GimmickItemBackPack
inline constexpr uint16_t kTexMapSignUnknown = 0x014Bu;         // MapSignUnknown
inline constexpr uint16_t kTexMapSignExclamation = 0x014Cu;     // MapSignExclamation
inline constexpr uint16_t kTexGimmickMapEgg = 0x015Bu;          // Gimmick_Map_Egg
inline constexpr uint16_t kTexKnowledgeBoardpaper = 0x015Eu;    // Gimmick_Knowledge_Boardpaper (readable books/lore; +0x3E=0xFFFF)
inline constexpr uint16_t kTexRequestBoard = 0x019Fu;           // RequestBoard
inline constexpr uint16_t kTexNpcPatrigio = 0x01A7u;            // Actor_Npc_Patrigio
inline constexpr uint16_t kTexNpcWanderingMerchant = 0x01A8u;   // Actor_Npc_WanderingMerchant
inline constexpr uint16_t kTexNpcSmuggler = 0x01B6u;            // Actor_Npc_Smuggler
inline constexpr uint16_t kTexNpcLegendary = 0x01D1u;           // Actor_Npc_Legendary
inline constexpr uint16_t kTexNpcSecret = 0x01D2u;              // Actor_Npc_Secret
inline constexpr uint16_t kTexNpcRare = 0x01D9u;                // Actor_Npc_Rare
// Puzzle / quest-object Minimap-only icons (+0x38=0, +0x39=1, +0x3E=0xFFFF).
inline constexpr uint16_t kTexGimmickBattery00 = 0x00E7u;       // Gimmick_Battery_00
inline constexpr uint16_t kTexGimmickBattery01 = 0x00EAu;       // Gimmick_Battery_01
inline constexpr uint16_t kTexGimmickAbyssBattery00 = 0x013Eu;  // GimmickAbyssBattery00
inline constexpr uint16_t kTexGimmickKuKuBattery = 0x0149u;     // GimmickKuKuBattery (Kilnden Workshop power sources)
inline constexpr uint16_t kTexGimmickTokamakBattery = 0x0154u;  // Gimmick_Antumbra_Tokamak_Battery

bool is_puzzle_gimmick_minimap_texture(uint16_t texture_id) noexcept;
bool is_mirrorable_minimap_texture(uint16_t texture_id) noexcept;
const char* world_map_fallback_template_for_minimap_texture(uint16_t texture_id) noexcept;
const char* minimap_icon_category_label(uint16_t texture_id, UiLanguage lang) noexcept;
const char* minimap_icon_explanation_hint(uint16_t texture_id, UiLanguage lang) noexcept;
std::string build_minimap_tooltip_description(
    uint16_t texture_id,
    UiLanguage lang,
    float player_x,
    float player_y,
    float player_z,
    float target_x,
    float target_y,
    float target_z);

// Pure Nearby clutter filter, resource/wildlife/merchant classification, search synonyms, and display-name formatter.
bool is_decorative_clutter_prop(std::string_view internal_name) noexcept;
bool is_wildlife_actor(std::string_view internal_name, std::string_view display_name) noexcept;
bool is_crop_or_gather_resource(std::string_view internal_name, std::string_view display_name) noexcept;
bool is_puzzle_or_quest_gimmick(std::string_view internal_name, std::string_view display_name) noexcept;
bool is_merchant_npc(std::string_view internal_name, std::string_view display_name) noexcept;
void expand_search_synonyms(std::string_view text, std::vector<std::string>& out_tokens);
std::string format_drop_summary(const std::vector<std::string>& drop_names, UiLanguage lang);

struct NearbyAllResourcesDecision {
    bool matched = false;
    NearbyTargetKind kind = NearbyTargetKind::Gatherable;
    std::string matched_for;
};

NearbyAllResourcesDecision classify_nearby_all_resources(
    bool is_gimmick,
    bool has_direct_item,
    bool is_housing_gimmick,
    bool is_catchable_critter,
    std::string_view internal_name,
    std::string_view display_name,
    const std::vector<std::string>& drop_display_names,
    UiLanguage lang);

struct NamedLandmarkEntry {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::string name;
    std::string internal_id;
    WorldRegion region = WorldRegion::All;
};

// Matches a dynamic quest step (with no static MissionInfo/StageInfo/NpcSchedule waypoint) against
// known NodeInfoManager landmarks using whole-word matching on step title, quest title, descriptions,
// and tokenized stage identifiers. Prefers higher-priority text fields and longest landmark names.
bool match_dynamic_quest_landmark(
    const std::vector<NamedLandmarkEntry>& landmarks,
    std::string_view step_title,
    std::string_view quest_title,
    std::string_view step_desc,
    std::string_view quest_desc,
    std::string_view stage_name,
    ObjectiveCoord& out_coord);

std::string format_friendly_gimmick_name(std::string_view internal_name);

// v1.5.0: Region Completion Dashboard, Auto-Advancing Cleanup Route, Expanded 100% Categories, and Vendor Search
CompletionPoiKind classify_completion_poi_kind(
    std::string_view internal_name,
    std::string_view group_name) noexcept;
const char* completion_poi_kind_display_name(CompletionPoiKind kind, UiLanguage lang) noexcept;
const char* cleanup_target_kind_display_name(CleanupTargetKind kind, UiLanguage lang) noexcept;

std::vector<RegionCompletionSummary> compute_region_completion_summaries(const QuestWorldSnapshot& snap);

std::vector<size_t> filter_and_sort_completion_pois(
    const std::vector<CompletionPoiEntry>& pois,
    WorldRegion region_filter,
    CompletionPoiKind kind_filter,
    bool show_completed,
    std::string_view search_query);

VendorItemCategory classify_vendor_item_category(
    std::string_view item_internal,
    std::string_view item_name,
    std::string_view merchant_role) noexcept;
const char* vendor_item_category_label(VendorItemCategory cat, UiLanguage lang) noexcept;

std::vector<VendorDirectoryEntry> build_vendor_directory(
    const std::vector<VendorItemOffer>& offers,
    WorldRegion region_filter,
    bool buyable_only);

std::vector<size_t> filter_and_sort_vendor_offers(
    const std::vector<VendorItemOffer>& offers,
    WorldRegion region_filter,
    bool buyable_only,
    std::string_view search_query,
    VendorItemCategory category_filter = VendorItemCategory::All,
    uint32_t filter_npc_sched_idx = 0xFFFFFFFFu);

std::vector<ProgressionGuideItem> build_progression_guide(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    UiLanguage lang,
    uint32_t category_mask = kCleanupMaskAll);

std::string build_region_progression_hint(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    UiLanguage lang);

PuzzleGuideCategory classify_puzzle_guide_category(
    std::string_view internal_name,
    std::string_view title,
    std::string_view subtitle,
    bool is_sky_or_abyss) noexcept;

std::string build_puzzle_solution_hint(
    PuzzleGuideCategory cat,
    std::string_view game_desc,
    bool is_sky_layer,
    UiLanguage lang);

std::vector<PuzzleGuideEntry> build_puzzle_and_abyss_guide(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    PuzzleGuideCategory cat_filter,
    bool show_completed,
    UiLanguage lang);

std::string teleporter_unlock_hint(const TeleporterEntry& tp, UiLanguage lang);

enum class MountGuideCategory : uint8_t {
    All = 0,
    FlyingAndMech = 1,
    LegendaryHorses = 2,
    LegendaryBeasts = 3,
    SpecialAndWild = 4,
};

struct MountGuideEntry {
    uint32_t id = 0;
    MountGuideCategory category = MountGuideCategory::FlyingAndMech;
    WorldRegion region = WorldRegion::All;
    std::string name;
    std::string badge;
    std::string summary;
    std::string location_hint;
    std::vector<std::string> steps;
    bool is_permanent = true;
    bool has_coord = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float distance_m = -1.0f;
    std::string compass_dir;
    std::string matched_landmark;
};

std::vector<MountGuideEntry> build_mount_unlock_guide(
    const QuestWorldSnapshot& snap,
    MountGuideCategory cat_filter,
    std::string_view search_query,
    UiLanguage lang);

bool select_nearest_cleanup_target(
    const QuestWorldSnapshot& snap,
    WorldRegion region_filter,
    uint32_t category_mask,
    const std::vector<uint64_t>& skipped_keys,
    CleanupRouteTarget& out_target,
    uint32_t& out_remaining_count);

bool is_cleanup_target_completed(
    const QuestWorldSnapshot& snap,
    CleanupTargetKind kind,
    uint32_t unique_id) noexcept;

} // namespace nax::qh

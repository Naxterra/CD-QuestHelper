#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace nax::qh {

inline constexpr const char* kQuestHelperVersionA = "v1.6.0";
inline constexpr const wchar_t* kQuestHelperVersionW = L"v1.6.0";

enum class UiLanguage : uint8_t {
    English = 0,
    German = 1,
    Chinese = 2,
};

enum class ConfigLoadStatus {
    Loaded,
    Created,
    IoError,
};

// Safe default hotkeys that never conflict with Nax-AutoLoot (Insert, F7..F11).
constexpr uint32_t kDefaultHotkeyMenu = 0x75;      // F6
constexpr uint32_t kDefaultHotkeyRefresh = 0x74;   // F5
constexpr uint32_t kDefaultHotkeyPinBest = 0x00;   // Unbound by default
constexpr uint32_t kDefaultHotkeyClearPin = 0x00;  // Unbound by default

constexpr uint8_t kMaxNormalPinIcon = 13;
constexpr uint8_t kMaxPinColorIndex = 14;
constexpr float kMinScanRadiusMeters = 25.0f;
constexpr float kMaxScanRadiusMeters = 1000.0f;
constexpr uint8_t kMinOverlayOpacity = 160;
constexpr uint8_t kMaxOverlayOpacity = 255;
constexpr uint16_t kMinUiScalePercent = 80;
constexpr uint16_t kMaxUiScalePercent = 200;
constexpr uint16_t kDefaultUiScalePercent = 100;

struct QuestHelperConfig {
    UiLanguage language = UiLanguage::English;
    bool show_world_encounters = false;
    bool show_challenges = false;
    bool show_completed_steps = true;
    bool hide_learned_memories_on_map = true;  // Hide learned Visione Memory Fragment icons on vanilla World Map & Minimap
    bool reveal_teleporters_on_map = true;     // Show all 294 Abyss Nexus pads on World Map & Minimap: Enabled = Blue, Missing = Grey/Disabled
    bool reveal_unknown_merchants_on_map = true; // Replace '?' icons on undiscovered World Map merchants with grayscale category icons
    bool show_minimap_icons_on_world_map = true; // Mirror Minimap-only icons (drops, lootable bodies, NPC interactions, Abyss chests) onto World Map with hover tooltips
    bool keep_carried_actor_on_teleport = true;  // Bring carried outlaw/NPC along when using Abyss Nexus or World Map fast travel
    bool show_quests_on_map = true;            // Show exact quest locations on World Map with status-specific icons and hover tooltips
    bool map_show_not_started_quests = true;   // Show available / not-started quests (!) on World Map
    bool map_show_in_progress_quests = true;   // Show in-progress quests on World Map
    bool map_show_completed_quests = false;    // Show completed quests (checkmark) on World Map
    bool map_quests_nearby_only = false;       // Restrict World Map quest icons to within ResourceScanRadiusMeters of the player
    bool map_show_challenge_quests = false;    // Include Challenges / Mini-Games on World Map quest layer
    bool pin_use_trace_waypoint = true;  // true = native trace/compass pin, false = standard map pin
    uint8_t pin_icon_type = 0;           // 0..13 for standard map pin (forced to 0 for trace waypoint)
    uint8_t pin_color_index = 0;         // 0..14 native color index
    bool replace_previous_mod_pin = true;
    float resource_scan_radius_meters = 300.0f;
    bool audio_feedback = true;
    uint8_t overlay_opacity = 242;
    uint16_t ui_scale_percent = kDefaultUiScalePercent;
    bool use_acrylic_backdrop = true;
    bool world_map_auto_dock = false;
    bool world_map_center_on_pin = true;

    uint32_t hotkey_menu = kDefaultHotkeyMenu;
    uint32_t hotkey_refresh = kDefaultHotkeyRefresh;
    uint32_t hotkey_pin_best = kDefaultHotkeyPinBest;
    uint32_t hotkey_clear_pin = kDefaultHotkeyClearPin;
};

QuestHelperConfig default_config() noexcept;
void clamp_config(QuestHelperConfig& cfg) noexcept;

bool is_safe_hotkey_vk(uint32_t vk) noexcept;
std::string hotkey_name(uint32_t vk);
std::wstring hotkey_name_w(uint32_t vk);
bool parse_hotkey_value(std::string_view raw, uint32_t& out_vk) noexcept;

const char* language_code(UiLanguage lang) noexcept;
bool parse_language_value(std::string_view raw, UiLanguage& out_lang) noexcept;

void parse_config_string(std::string_view content, QuestHelperConfig& cfg);
std::string serialize_config(const QuestHelperConfig& cfg);

ConfigLoadStatus load_or_create_config_file(const std::wstring& path, QuestHelperConfig& out_cfg);
bool reload_config_file(const std::wstring& path, QuestHelperConfig& out_cfg);
bool save_config_file_atomic(const std::wstring& path, const QuestHelperConfig& cfg);

} // namespace nax::qh

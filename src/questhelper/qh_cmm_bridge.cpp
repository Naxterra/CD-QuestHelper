#include "qh_cmm_bridge.h"

#include "../common/logger.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nax::qh {

namespace {

// Minimal runtime-interop C ABI v1 declarations for Crimson Mod Menu (CrimsonModMenu.asi).
// Matches the public v1 contract (api_version = 1, abi_version = 1, 24-operation base table).
constexpr uint32_t kCmmApiVersion1 = 1u;
constexpr uint32_t kCmmSettingsAbiVersion1 = 1u;

enum CmmControlType : int32_t {
    kCmmCtrlToggle = 0,
    kCmmCtrlSlider = 1,
    kCmmCtrlDropdown = 2,
    kCmmCtrlButton = 4,
};

enum CmmValueType : int32_t {
    kCmmValNone = 0,
    kCmmValBool = 1,
    kCmmValInt = 2,
    kCmmValFloat = 3,
    kCmmValString = 4,
    kCmmValColor = 5,
};

struct CmmColorRgba {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
};

struct CmmSettingValue {
    CmmValueType type;
    union {
        uint8_t bool_val;
        int32_t int_val;
        float float_val;
        const char* str_val;
        CmmColorRgba color_val;
    };
};

struct CmmSettingConstraints {
    float min_value;
    float max_value;
    float step;
    uint8_t is_integer;
    const char* value_format;
    const char* const* options;
    uint32_t option_count;
    uint32_t max_length;
    const char* placeholder;
    const char* button_text;
    float custom_height;
    int32_t order_index;
    int32_t order_total;
    const char* confirm_title;
    const char* confirm_message;
    const char* confirm_yes_text;
    const char* confirm_no_text;
    int32_t status_tone;
    const char* overlay_text;
    const char* const* table_headers;
    uint32_t table_column_count;
    const char* const* table_cells;
    uint32_t table_row_count;
    uint8_t file_dialog_mode;
    uint8_t confirm_overwrite;
    uint8_t file_reserved[2];
    const char* file_filter;
    const char* initial_directory;
};

struct CmmSettingItem {
    const char* key;
    const char* title;
    const char* description;
    CmmControlType control_type;
    CmmSettingValue default_value;
    CmmSettingValue current_value;
    CmmSettingConstraints constraints;
    uint8_t read_only;
    uint8_t hidden;
    uint8_t reserved[2];
};

struct CmmSection {
    const char* key;
    const char* title;
    const CmmSettingItem* items;
    uint32_t item_count;
    uint8_t collapsible;
    uint8_t default_collapsed;
    uint8_t sec_reserved[2];
};

struct CmmTabDescriptor {
    const char* key;
    const char* title;
};

struct CmmTabList {
    const CmmTabDescriptor* tabs;
    uint32_t tab_count;
};

struct CmmTabContent {
    const CmmSection* sections;
    uint32_t section_count;
};

struct CmmModInfo {
    const char* mod_name;
    const char* mod_description;
};

struct CmmConfigEntry {
    const char* tab_key;
    const char* item_key;
    CmmSettingValue value;
};

struct CmmModRegistration {
    uint32_t abi_version;
    uint32_t struct_size;
    const char* mod_id;
    const char* fallback_name;
    const char* mod_version;
    const char* mod_author;
    uint8_t has_homepage;
    uint8_t reserved[3];
    void* user_data;
    int (*get_mod_info)(const char* lang_code, CmmModInfo* out_info, void* user_data);
    int (*get_tabs)(const char* lang_code, CmmTabList* out_tabs, void* user_data);
    int (*get_tab_content)(const char* tab_key, const char* lang_code, CmmTabContent* out_content, void* user_data);
    void* get_homepage;
    void (*on_setting_changed)(const char* tab_key, const char* item_key, const CmmSettingValue* new_value, void* user_data);
    void* on_item_activated;
    void (*on_button_clicked)(const char* tab_key, const char* item_key, void* user_data);
    void (*reset_defaults)(const char* tab_key, void* user_data);
    void (*on_save_config)(const CmmConfigEntry* entries, uint32_t entry_count, void* user_data);
    void* on_custom_row_enter;
    void* on_custom_row_exit;
    void* on_custom_row_render;
    void* on_custom_row_input;
};

struct CmmApiV1 {
    uint32_t api_version;
    uint32_t struct_size;
    int (*register_mod)(const CmmModRegistration* reg);
    int (*unregister_mod)(const char* mod_id);
    void* reserved_2_to_18[17];
    int (*refresh)(const char* mod_id, const char* tab_key, int scope);
    void* reserved_20_to_23[4];
};
static_assert(sizeof(CmmApiV1) == 200u, "CmmApiV1 must match the 24-operation v1 base table size.");

using FnCmmGetApi = int (*)(uint32_t api_version, void* out_api, uint32_t out_size);
using FnCmmUnregister = int (*)(const char* mod_id);

constexpr const char* kCmmModId = "nax_questhelper";
constexpr const char* kLangOptions[3] = {"English", "Deutsch", "\xE4\xB8\xAD\xE6\x96\x87"};

CmmSettingValue make_bool_val(bool v) noexcept {
    CmmSettingValue sv{};
    sv.type = kCmmValBool;
    sv.bool_val = v ? 1u : 0u;
    return sv;
}

CmmSettingValue make_int_val(int32_t v) noexcept {
    CmmSettingValue sv{};
    sv.type = kCmmValInt;
    sv.int_val = v;
    return sv;
}

CmmSettingItem make_toggle(const char* key, const char* title, const char* desc, bool def_v, bool cur_v) noexcept {
    CmmSettingItem it{};
    it.key = key;
    it.title = title;
    it.description = desc;
    it.control_type = kCmmCtrlToggle;
    it.default_value = make_bool_val(def_v);
    it.current_value = make_bool_val(cur_v);
    return it;
}

CmmSettingItem make_int_slider(const char* key, const char* title, const char* desc,
                               int32_t def_v, int32_t cur_v, float min_v, float max_v, float step,
                               const char* fmt) noexcept {
    CmmSettingItem it{};
    it.key = key;
    it.title = title;
    it.description = desc;
    it.control_type = kCmmCtrlSlider;
    it.default_value = make_int_val(def_v);
    it.current_value = make_int_val(cur_v);
    it.constraints.min_value = min_v;
    it.constraints.max_value = max_v;
    it.constraints.step = step;
    it.constraints.is_integer = 1u;
    it.constraints.value_format = fmt;
    return it;
}

CmmSettingItem make_button(const char* key, const char* title, const char* desc, const char* btn_txt) noexcept {
    CmmSettingItem it{};
    it.key = key;
    it.title = title;
    it.description = desc;
    it.control_type = kCmmCtrlButton;
    it.default_value.type = kCmmValNone;
    it.current_value.type = kCmmValNone;
    it.constraints.button_text = btn_txt;
    return it;
}

struct CmmTabStorage {
    CmmTabDescriptor tabs[2]{};
    CmmSection general_sections[2]{};
    CmmSection map_sections[1]{};
    CmmSettingItem general_items[10]{};
    CmmSettingItem map_items[11]{};
};

CmmTabStorage g_cmm_storage{};
std::mutex g_cmm_storage_mutex;

bool apply_key_value_to_cfg(const char* item_key, const CmmSettingValue& val, QuestHelperConfig& cfg) noexcept {
    if (!item_key) return false;
    auto as_bool = [&](bool& out) -> bool {
        if (val.type == kCmmValBool) { out = (val.bool_val != 0u); return true; }
        if (val.type == kCmmValInt) { out = (val.int_val != 0); return true; }
        return false;
    };
    auto as_int = [&](int32_t& out) -> bool {
        if (val.type == kCmmValInt) { out = val.int_val; return true; }
        if (val.type == kCmmValFloat && std::isfinite(val.float_val)) {
            out = static_cast<int32_t>(std::lround(val.float_val));
            return true;
        }
        return false;
    };

    if (std::strcmp(item_key, "language") == 0) {
        int32_t idx = 0;
        if (!as_int(idx)) return false;
        if (idx == 1) cfg.language = UiLanguage::German;
        else if (idx == 2) cfg.language = UiLanguage::Chinese;
        else cfg.language = UiLanguage::English;
        return true;
    }
    if (std::strcmp(item_key, "use_acrylic") == 0) return as_bool(cfg.use_acrylic_backdrop);
    if (std::strcmp(item_key, "world_map_auto_dock") == 0) return as_bool(cfg.world_map_auto_dock);
    if (std::strcmp(item_key, "world_map_center_on_pin") == 0) return as_bool(cfg.world_map_center_on_pin);
    if (std::strcmp(item_key, "audio_feedback") == 0) return as_bool(cfg.audio_feedback);
    if (std::strcmp(item_key, "ui_scale_percent") == 0) {
        int32_t v = 100;
        if (!as_int(v)) return false;
        cfg.ui_scale_percent = static_cast<uint16_t>(std::clamp<int32_t>(v, kMinUiScalePercent, kMaxUiScalePercent));
        return true;
    }
    if (std::strcmp(item_key, "overlay_opacity") == 0) {
        int32_t v = 242;
        if (!as_int(v)) return false;
        cfg.overlay_opacity = static_cast<uint8_t>(std::clamp<int32_t>(v, kMinOverlayOpacity, kMaxOverlayOpacity));
        return true;
    }
    if (std::strcmp(item_key, "show_quests_on_map") == 0) return as_bool(cfg.show_quests_on_map);
    if (std::strcmp(item_key, "map_show_not_started") == 0) return as_bool(cfg.map_show_not_started_quests);
    if (std::strcmp(item_key, "map_show_in_progress") == 0) return as_bool(cfg.map_show_in_progress_quests);
    if (std::strcmp(item_key, "map_show_completed") == 0) return as_bool(cfg.map_show_completed_quests);
    if (std::strcmp(item_key, "show_minimap_icons") == 0) return as_bool(cfg.show_minimap_icons_on_world_map);
    if (std::strcmp(item_key, "reveal_unknown_icons") == 0) return as_bool(cfg.reveal_unknown_merchants_on_map);
    if (std::strcmp(item_key, "reveal_teleporters") == 0) return as_bool(cfg.reveal_teleporters_on_map);
    if (std::strcmp(item_key, "hide_learned_memories") == 0) return as_bool(cfg.hide_learned_memories_on_map);
    if (std::strcmp(item_key, "keep_carried_actor") == 0) return as_bool(cfg.keep_carried_actor_on_teleport);
    if (std::strcmp(item_key, "pin_trace_waypoint") == 0) return as_bool(cfg.pin_use_trace_waypoint);
    if (std::strcmp(item_key, "scan_radius_m") == 0) {
        int32_t v = 300;
        if (!as_int(v)) return false;
        cfg.resource_scan_radius_meters = std::clamp<float>(static_cast<float>(v), kMinScanRadiusMeters, kMaxScanRadiusMeters);
        return true;
    }
    return false;
}

int cmm_cb_get_mod_info(const char* /*lang_code*/, CmmModInfo* out_info, void* /*user_data*/) {
    if (!out_info) return 0;
    out_info->mod_name = "Nax-QuestHelper";
    out_info->mod_description =
        "Quest chain tracker, 100% completion assistant, exact World Map quest/minimap markers, "
        "undiscovered '?' icons, Abyss Nexus teleporters, Visione memories, bounties, and vendor directory.";
    return 1;
}

int cmm_cb_get_tabs(const char* /*lang_code*/, CmmTabList* out_tabs, void* /*user_data*/) {
    if (!out_tabs) return 0;
    std::lock_guard<std::mutex> lock(g_cmm_storage_mutex);
    g_cmm_storage.tabs[0] = CmmTabDescriptor{"general", "Overlay & Actions"};
    g_cmm_storage.tabs[1] = CmmTabDescriptor{"map_features", "World Map & Tracking"};
    out_tabs->tabs = g_cmm_storage.tabs;
    out_tabs->tab_count = 2u;
    return 1;
}

int cmm_cb_get_tab_content(const char* tab_key, const char* /*lang_code*/, CmmTabContent* out_content, void* user_data) {
    auto* overlay = reinterpret_cast<QuestOverlay*>(user_data);
    if (!tab_key || !out_content || !overlay) return 0;
    std::lock_guard<std::mutex> lock(g_cmm_storage_mutex);

    const QuestHelperConfig cfg = overlay->copy_config();
    const QuestHelperConfig def = default_config();

    if (std::strcmp(tab_key, "general") == 0) {
        auto& items = g_cmm_storage.general_items;
        items[0] = make_button("toggle_overlay", "Open / Toggle Nax-QuestHelper Overlay",
                               "Opens or hides the full Nax-QuestHelper overlay window (default F6).", "Toggle");
        items[1] = make_button("refresh_now", "Refresh Quests & Nearby Scan",
                               "Triggers an immediate refresh of quest chains and nearby world targets.", "Refresh");
        items[2] = make_button("clear_pin", "Clear Active Mod Pin",
                               "Removes the current Nax-QuestHelper pin without touching player pins.", "Clear Pin");

        CmmSettingItem lang_item{};
        lang_item.key = "language";
        lang_item.title = "Overlay Language";
        lang_item.description = "Switch Nax-QuestHelper UI language live.";
        lang_item.control_type = kCmmCtrlDropdown;
        lang_item.default_value = make_int_val(0);
        lang_item.current_value = make_int_val(static_cast<int32_t>(cfg.language));
        lang_item.constraints.options = kLangOptions;
        lang_item.constraints.option_count = 3u;
        items[3] = lang_item;

        items[4] = make_toggle("use_acrylic", "Windows 11 Acrylic Backdrop",
                               "Use native Windows 11 DWM Acrylic glass behind the Direct2D overlay.",
                               def.use_acrylic_backdrop, cfg.use_acrylic_backdrop);
        items[5] = make_toggle("world_map_auto_dock", "Auto-Dock Sidebar on World Map",
                               "Automatically dock Nax-QuestHelper along the right edge when opening the World Map.",
                               def.world_map_auto_dock, cfg.world_map_auto_dock);
        items[6] = make_toggle("world_map_center_on_pin", "Center World Map Camera on Target",
                               "Pan the World Map camera to the selected or pinned target automatically.",
                               def.world_map_center_on_pin, cfg.world_map_center_on_pin);
        items[7] = make_int_slider("ui_scale_percent", "UI & Font Scale",
                                   "Scale the Direct2D overlay cleanly from 80% to 200%.",
                                   static_cast<int32_t>(def.ui_scale_percent),
                                   static_cast<int32_t>(cfg.ui_scale_percent),
                                   static_cast<float>(kMinUiScalePercent),
                                   static_cast<float>(kMaxUiScalePercent), 5.0f, "%d%%");
        items[8] = make_int_slider("overlay_opacity", "Overlay Opacity",
                                   "Adjust overlay tint opacity (160 to 255).",
                                   static_cast<int32_t>(def.overlay_opacity),
                                   static_cast<int32_t>(cfg.overlay_opacity),
                                   static_cast<float>(kMinOverlayOpacity),
                                   static_cast<float>(kMaxOverlayOpacity), 5.0f, "%d");
        items[9] = make_toggle("audio_feedback", "Audio Feedback Chimes",
                               "Play subtle chimes when toggling the menu or pinning targets.",
                               def.audio_feedback, cfg.audio_feedback);

        g_cmm_storage.general_sections[0] = CmmSection{"actions_sec", "Quick Actions", &items[0], 3u, 0u, 0u, {0, 0}};
        g_cmm_storage.general_sections[1] = CmmSection{"ui_sec", "Fluent UI & World Map Dock", &items[3], 7u, 0u, 0u, {0, 0}};
        out_content->sections = g_cmm_storage.general_sections;
        out_content->section_count = 2u;
        return 1;
    }

    if (std::strcmp(tab_key, "map_features") == 0) {
        auto& items = g_cmm_storage.map_items;
        items[0] = make_toggle("show_quests_on_map", "Show Exact Quest Locations on World Map",
                               "Place native icons with hover tooltips for quests with exact coordinates.",
                               def.show_quests_on_map, cfg.show_quests_on_map);
        items[1] = make_toggle("map_show_not_started", "World Map: Not Started Quests (!)",
                               "Show unlocked unaccepted side quests on the World Map.",
                               def.map_show_not_started_quests, cfg.map_show_not_started_quests);
        items[2] = make_toggle("map_show_in_progress", "World Map: In-Progress Quests",
                               "Show active in-progress quests on the World Map.",
                               def.map_show_in_progress_quests, cfg.map_show_in_progress_quests);
        items[3] = make_toggle("map_show_completed", "World Map: Completed Quests",
                               "Show completed quests with checkmark icons on the World Map.",
                               def.map_show_completed_quests, cfg.map_show_completed_quests);
        items[4] = make_toggle("show_minimap_icons", "Mirror Minimap Icons on World Map",
                               "Display curated Minimap-only loot, NPC, chest, and puzzle icons on the World Map.",
                               def.show_minimap_icons_on_world_map, cfg.show_minimap_icons_on_world_map);
        items[5] = make_toggle("reveal_unknown_icons", "Reveal Undiscovered '?' Category Icons",
                               "Replace vanilla '?' markers with grayscale category icons and real hover titles.",
                               def.reveal_unknown_merchants_on_map, cfg.reveal_unknown_merchants_on_map);
        items[6] = make_toggle("reveal_teleporters", "Reveal Missing Abyss Nexus Pads (Blue vs Grey)",
                               "Show unactivated Abyss Nexus teleporters in grey with fast travel locked.",
                               def.reveal_teleporters_on_map, cfg.reveal_teleporters_on_map);
        items[7] = make_toggle("hide_learned_memories", "Hide Learned Memory Fragments on Map",
                               "Automatically hide already-learned Visione Memory Fragments on World Map and Minimap.",
                               def.hide_learned_memories_on_map, cfg.hide_learned_memories_on_map);
        items[8] = make_toggle("keep_carried_actor", "Keep Carried Outlaws Across Fast Travel",
                               "Preserve carried bounty outlaws or NPCs when teleporting across Abyss Nexus pads.",
                               def.keep_carried_actor_on_teleport, cfg.keep_carried_actor_on_teleport);
        items[9] = make_toggle("pin_trace_waypoint", "Use Compass Trace Waypoint",
                               "Place native compass trace waypoints instead of standard map pins.",
                               def.pin_use_trace_waypoint, cfg.pin_use_trace_waypoint);
        items[10] = make_int_slider("scan_radius_m", "Nearby Resource Scan Radius",
                                    "Search radius in meters for nearby loot, crops, wildlife, and NPCs.",
                                    static_cast<int32_t>(def.resource_scan_radius_meters),
                                    static_cast<int32_t>(std::lround(cfg.resource_scan_radius_meters)),
                                    kMinScanRadiusMeters, kMaxScanRadiusMeters, 25.0f, "%d m");

        g_cmm_storage.map_sections[0] = CmmSection{"map_sec", "World Map Layers & Gameplay", &items[0], 11u, 0u, 0u, {0, 0}};
        out_content->sections = g_cmm_storage.map_sections;
        out_content->section_count = 1u;
        return 1;
    }

    return 0;
}

void cmm_cb_on_setting_changed(const char* /*tab_key*/, const char* item_key, const CmmSettingValue* new_value, void* user_data) {
    auto* overlay = reinterpret_cast<QuestOverlay*>(user_data);
    if (!overlay || !item_key || !new_value) return;
    QuestHelperConfig cfg = overlay->copy_config();
    if (apply_key_value_to_cfg(item_key, *new_value, cfg)) {
        overlay->apply_external_config_change(cfg, true);
    }
}

void cmm_cb_on_button_clicked(const char* /*tab_key*/, const char* item_key, void* user_data) {
    auto* overlay = reinterpret_cast<QuestOverlay*>(user_data);
    if (!overlay || !item_key) return;
    if (std::strcmp(item_key, "toggle_overlay") == 0) {
        overlay->toggle_visibility();
    } else if (std::strcmp(item_key, "refresh_now") == 0) {
        overlay->request_refresh_from_external();
    } else if (std::strcmp(item_key, "clear_pin") == 0) {
        overlay->try_trigger_clear_pin_from_hotkey();
    }
}

void cmm_cb_reset_defaults(const char* tab_key, void* user_data) {
    auto* overlay = reinterpret_cast<QuestOverlay*>(user_data);
    if (!overlay) return;
    QuestHelperConfig cfg = overlay->copy_config();
    const QuestHelperConfig def = default_config();
    const bool reset_all = (!tab_key || tab_key[0] == '\0');
    if (reset_all || std::strcmp(tab_key, "general") == 0) {
        cfg.language = def.language;
        cfg.use_acrylic_backdrop = def.use_acrylic_backdrop;
        cfg.world_map_auto_dock = def.world_map_auto_dock;
        cfg.world_map_center_on_pin = def.world_map_center_on_pin;
        cfg.ui_scale_percent = def.ui_scale_percent;
        cfg.overlay_opacity = def.overlay_opacity;
        cfg.audio_feedback = def.audio_feedback;
    }
    if (reset_all || std::strcmp(tab_key, "map_features") == 0) {
        cfg.show_quests_on_map = def.show_quests_on_map;
        cfg.map_show_not_started_quests = def.map_show_not_started_quests;
        cfg.map_show_in_progress_quests = def.map_show_in_progress_quests;
        cfg.map_show_completed_quests = def.map_show_completed_quests;
        cfg.show_minimap_icons_on_world_map = def.show_minimap_icons_on_world_map;
        cfg.reveal_unknown_merchants_on_map = def.reveal_unknown_merchants_on_map;
        cfg.reveal_teleporters_on_map = def.reveal_teleporters_on_map;
        cfg.hide_learned_memories_on_map = def.hide_learned_memories_on_map;
        cfg.keep_carried_actor_on_teleport = def.keep_carried_actor_on_teleport;
        cfg.pin_use_trace_waypoint = def.pin_use_trace_waypoint;
        cfg.resource_scan_radius_meters = def.resource_scan_radius_meters;
    }
    overlay->apply_external_config_change(cfg, true);
}

void cmm_cb_on_save_config(const CmmConfigEntry* entries, uint32_t entry_count, void* user_data) {
    auto* overlay = reinterpret_cast<QuestOverlay*>(user_data);
    if (!overlay) return;
    QuestHelperConfig cfg = overlay->copy_config();
    if (entries && entry_count > 0u) {
        for (uint32_t i = 0; i < entry_count; ++i) {
            apply_key_value_to_cfg(entries[i].item_key, entries[i].value, cfg);
        }
    }
    overlay->apply_external_config_change(cfg, true);
}

} // namespace

CmmBridge::~CmmBridge() {
    unregister();
}

bool CmmBridge::try_register(QuestOverlay* overlay) noexcept {
    if (registered_.load(std::memory_order_acquire)) {
        return true;
    }
    if (!overlay) {
        return false;
    }
    HMODULE cmm_mod = GetModuleHandleW(L"CrimsonModMenu.asi");
    if (!cmm_mod) {
        return false;
    }
    auto get_api = reinterpret_cast<FnCmmGetApi>(GetProcAddress(cmm_mod, "CrimsonModMenu_GetApi"));
    if (!get_api) {
        return false;
    }

    CmmApiV1 api{};
    if (get_api(kCmmApiVersion1, &api, static_cast<uint32_t>(sizeof(api))) == 0) {
        return false;
    }
    if (api.api_version != kCmmApiVersion1 ||
        api.struct_size < sizeof(CmmApiV1) ||
        api.register_mod == nullptr ||
        api.unregister_mod == nullptr) {
        return false;
    }

    CmmModRegistration reg{};
    reg.abi_version = kCmmSettingsAbiVersion1;
    reg.struct_size = static_cast<uint32_t>(sizeof(reg));
    reg.mod_id = kCmmModId;
    reg.fallback_name = "Nax-QuestHelper";
    reg.mod_version = kQuestHelperVersionA;
    reg.mod_author = "Naxterra";
    reg.has_homepage = 0u;
    reg.user_data = overlay;
    reg.get_mod_info = &cmm_cb_get_mod_info;
    reg.get_tabs = &cmm_cb_get_tabs;
    reg.get_tab_content = &cmm_cb_get_tab_content;
    reg.on_setting_changed = &cmm_cb_on_setting_changed;
    reg.on_button_clicked = &cmm_cb_on_button_clicked;
    reg.reset_defaults = &cmm_cb_reset_defaults;
    reg.on_save_config = &cmm_cb_on_save_config;

    if (api.register_mod(&reg) == 0) {
        return false;
    }

    overlay_ = overlay;
    unregister_fn_ = reinterpret_cast<void*>(api.unregister_mod);
    refresh_fn_ = reinterpret_cast<void*>(api.refresh);
    registered_.store(true, std::memory_order_release);
    nax::Logger::instance().info("Detected CrimsonModMenu.asi; registered Nax-QuestHelper %s via CMM C ABI v1.",
        kQuestHelperVersionA);
    return true;
}

void CmmBridge::unregister() noexcept {
    if (!registered_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (GetModuleHandleW(L"CrimsonModMenu.asi") != nullptr && unregister_fn_ != nullptr) {
        auto fn_unreg = reinterpret_cast<FnCmmUnregister>(unregister_fn_);
        fn_unreg(kCmmModId);
    }
    unregister_fn_ = nullptr;
    refresh_fn_ = nullptr;
    overlay_ = nullptr;
}

} // namespace nax::qh

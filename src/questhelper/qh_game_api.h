#pragma once

#include "qh_config.h"
#include "qh_model.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nax::qh {

struct ResolvedQuestSymbols {
    uintptr_t module_base = 0;
    uint32_t image_size = 0;
    uintptr_t code_base = 0;
    size_t code_size = 0;

    // Core client & server globals
    void** g_game_client = nullptr;
    void** g_client_net = nullptr;
    void** g_server_net = nullptr;
    void*** g_server_actor_manager = nullptr;
    uintptr_t g_actor_ref_dtor_vtable = 0;
    uint32_t* g_troc_handler_table_ver = nullptr;

    // Static info & localization managers
    void** g_l10n_mgr = nullptr;
    void** g_mission_info_mgr = nullptr;
    void** g_quest_info_mgr = nullptr;
    void** g_stage_info_mgr = nullptr;
    void** g_item_info_mgr = nullptr;
    void** g_gimmick_info_mgr = nullptr;
    void** g_dropset_info_mgr = nullptr;
    void** g_character_info_mgr = nullptr;
    void** g_npc_info_mgr = nullptr;
    void** g_shop_info_mgr = nullptr;
    void** g_npc_schedule_info_mgr = nullptr;
    void** g_knowledge_info_mgr = nullptr;
    void** g_knowledge_group_info_mgr = nullptr;
    void** g_level_gimmick_info_mgr = nullptr;
    void** g_sys_gimmick_info_mgr = nullptr;
    void** g_node_info_mgr = nullptr;
    void** g_world_mgr = nullptr;
    uint8_t* g_ui_map_managers = nullptr;
    void** g_ui_map_tex_info_mgr = nullptr;
    void** g_ui_string_table = nullptr;
    const uint32_t* g_ui_hide_class_hash = nullptr;
    const uint32_t* g_cpp_grayscale_flag_hash = nullptr;
    void* g_empty_pa_str_buf = nullptr;

    // Server task dispatch, pin marker, and map icon functions
    uintptr_t fn_get_troc_handler_mgr = 0;
    uintptr_t fn_find_troc_handler = 0;
    uintptr_t fn_alloc_server_timer_task = 0;
    uintptr_t fn_post_server_timer_packet = 0;
    uintptr_t fn_server_find_actor_by_key = 0;
    uintptr_t fn_release_actor_ref = 0;
    uintptr_t fn_server_create_or_change_pin = 0;
    uintptr_t fn_server_remove_pin = 0;
    uintptr_t fn_update_lg_map_icon = 0;
    uintptr_t fn_ui_control_show = 0;
    uintptr_t fn_wm_position_show_tooltip = 0;
    uintptr_t fn_wm_set_tooltip_mode = 0;
    uintptr_t fn_wm_hide_all_tooltips = 0;
    uintptr_t fn_wm_focus_world_pos = 0;
    uintptr_t fn_ui_set_rich_text = 0;
    uintptr_t fn_ui_remove_class = 0;
    uintptr_t fn_ui_class_add = 0;
    uintptr_t fn_ui_class_commit = 0;
    uintptr_t fn_ui_style_mark_dirty = 0;
    uintptr_t fn_ui_style_get_property = 0;
    uintptr_t fn_ui_style_resolve_value = 0;
    uintptr_t fn_ui_style_set_property_str = 0;
    uintptr_t fn_ui_style_clear_property = 0;
    uintptr_t fn_pa_str_assign = 0;
    uintptr_t fn_pa_str_norm1 = 0;
    uintptr_t fn_pa_str_norm2 = 0;
    uintptr_t fn_pa_str_dtor = 0;
    uintptr_t fn_transform_get_sector_pos = 0;
    uintptr_t fn_server_transform_slot42 = 0;
    uintptr_t fn_server_transform_tp_sector_pos = 0;
    uint32_t world_sys_ui_frame_obj_offset = 0;
    uint32_t ui_frame_vtable_slot = 0;

    bool can_read_quests() const noexcept {
        return g_game_client != nullptr &&
               g_client_net != nullptr &&
               g_l10n_mgr != nullptr &&
               g_mission_info_mgr != nullptr &&
               g_quest_info_mgr != nullptr &&
               g_stage_info_mgr != nullptr &&
               g_item_info_mgr != nullptr;
    }

    bool can_scan_nearby_world() const noexcept {
        return can_read_quests() &&
               g_gimmick_info_mgr != nullptr &&
               g_character_info_mgr != nullptr;
    }

    bool can_read_memory_fragments() const noexcept {
        return g_game_client != nullptr &&
               g_client_net != nullptr &&
               g_l10n_mgr != nullptr &&
               g_knowledge_info_mgr != nullptr &&
               g_knowledge_group_info_mgr != nullptr &&
               g_level_gimmick_info_mgr != nullptr;
    }

    bool can_read_bounties() const noexcept {
        return can_read_quests() &&
               g_world_mgr != nullptr;
    }

    bool can_read_teleporters() const noexcept {
        return g_game_client != nullptr &&
               g_client_net != nullptr &&
               g_l10n_mgr != nullptr &&
               g_knowledge_info_mgr != nullptr &&
               g_level_gimmick_info_mgr != nullptr &&
               g_gimmick_info_mgr != nullptr &&
               g_sys_gimmick_info_mgr != nullptr;
    }

    bool can_show_world_map_tooltips() const noexcept {
        return fn_wm_position_show_tooltip != 0 &&
               fn_wm_set_tooltip_mode != 0 &&
               fn_ui_set_rich_text != 0 &&
               fn_ui_remove_class != 0 &&
               g_ui_hide_class_hash != nullptr;
    }

    bool can_center_world_map() const noexcept {
        return fn_wm_focus_world_pos != 0;
    }

    bool can_copy_ui_style_image() const noexcept {
        return fn_ui_style_get_property != 0 &&
               fn_ui_style_resolve_value != 0 &&
               fn_ui_style_set_property_str != 0;
    }

    bool can_reveal_unknown_merchants() const noexcept {
        return g_ui_map_tex_info_mgr != nullptr &&
               g_ui_string_table != nullptr &&
               g_cpp_grayscale_flag_hash != nullptr &&
               g_empty_pa_str_buf != nullptr &&
               fn_ui_class_add != 0 &&
               fn_ui_class_commit != 0 &&
               fn_ui_style_mark_dirty != 0 &&
               fn_ui_style_set_property_str != 0 &&
               fn_ui_style_clear_property != 0 &&
               fn_pa_str_assign != 0 &&
               fn_pa_str_norm1 != 0 &&
               fn_pa_str_norm2 != 0 &&
               fn_pa_str_dtor != 0;
    }

    bool can_manage_pins() const noexcept {
        return g_game_client != nullptr &&
               g_client_net != nullptr &&
               g_server_net != nullptr &&
               g_server_actor_manager != nullptr &&
               g_actor_ref_dtor_vtable != 0 &&
               g_troc_handler_table_ver != nullptr &&
               fn_get_troc_handler_mgr != 0 &&
               fn_find_troc_handler != 0 &&
               fn_alloc_server_timer_task != 0 &&
               fn_post_server_timer_packet != 0 &&
               fn_server_find_actor_by_key != 0 &&
               fn_release_actor_ref != 0 &&
               fn_server_create_or_change_pin != 0 &&
               fn_server_remove_pin != 0;
    }

    bool can_preserve_carried_on_teleport() const noexcept {
        return can_manage_pins() &&
               fn_transform_get_sector_pos != 0 &&
               fn_server_transform_slot42 != 0 &&
               fn_server_transform_tp_sector_pos != 0;
    }
};

using SimulationTickFn = void(__fastcall*)(void* self, uint8_t active);

struct PinCommand {
    enum class Type : uint8_t {
        None = 0,
        SetPin = 1,
        ClearPin = 2,
    };

    Type type = Type::None;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint8_t icon_type = 0;
    uint8_t color_index = 0;
    bool is_trace_pin = true;
    bool replace_previous = true;
    std::string label;
    std::string detail;
};

class QuestGameBridge {
public:
    bool initialize(uintptr_t module_base);
    void notify_shutdown() noexcept;
    const ResolvedQuestSymbols& symbols() const noexcept { return syms_; }

    // Install or refresh a zero-code-patch heap vtable hook on actor_mgr+0x118 slot +0x188.
    // Chains symmetrically with NaxAutoLoot.asi using CAS + zero-sentinel vtables.
    bool ensure_tick_vtable_hook(SimulationTickFn hook_fn, std::atomic<SimulationTickFn>& out_orig_fn);

    // Install a zero-code-patch heap vtable hook on the post-UI main-thread frame singleton
    // ([(*g_game_client)+0x20] + world_sys_ui_frame_obj_offset, vtable slot ui_frame_vtable_slot),
    // with fallback to a non-map UIControlRootManager control, so WorldMap and MiniMap vtable
    // pointers stay permanently intact for sibling map mods (DesertLink Live Map, Simple Cinematic Travel).
    bool ensure_ui_map_vtable_hooks();
    void restore_ui_map_vtable_hooks() noexcept;

    // Must be called on the BlackSpace simulation thread.
    bool update_world_readiness(uint64_t now_ms, bool& out_world_ready) noexcept;

    // Lightweight background map filter/icon sync when the overlay is closed (no quest/actor scan).
    void sync_background_map_state(const QuestHelperConfig& cfg);

    // Capture full active quest list + optional nearby world resource/target matches for focus quest or query.
    bool capture_quest_snapshot(
        const QuestHelperConfig& cfg,
        uint64_t now_ms,
        uint32_t focus_mission_key,
        const std::string& nearby_search_query,
        QuestWorldSnapshot& out_snapshot,
        bool include_vendor_offers = true);

    // Execute a pending native map pin set/clear request on the embedded server worker shard.
    // Returns false if a previous pin command is still in flight or world is not ready.
    bool dispatch_pin_command(const PinCommand& cmd, uint64_t now_ms);

    bool is_pin_in_flight(uint64_t now_ms) const noexcept;

    // Drain confirmed pin UID / status updates from the lock-free server SPSC ring buffer.
    void drain_pin_feedback();

    // Maintain zero-code-patch ServerTransformActorComponent hook and teleport any carried outlaw/NPC
    // to the player's destination whenever the player uses fast travel / teleport.
    void tick_carried_actor_teleport(bool enabled, uint64_t now_ms, bool world_ready);

    // Populate LevelGimmickSceneObjectInfo backups as early as possible (before save load) and
    // apply vanilla World Map / Minimap filters (hide learned memories, reveal missing teleporters).
    // Returns true once the static LevelGimmick rows have been discovered.
    bool prepare_vanilla_map_filters(bool hide_memories, bool reveal_teleporters);

    // Toggle vanilla World Map / Minimap filters in writable LevelGimmickSceneObjectInfo heap memory (zero code patches).
    void apply_vanilla_map_filters(bool hide_memories, bool reveal_teleporters);

    // Synchronize already-spawned World Map & Minimap teleporter icons live when a pad is enabled or the toggle changes.
    // Must be called on the BlackSpace simulation thread while world_ready is true.
    void sync_live_teleporter_map_icons(bool reveal_teleporters);

    // Update live mirroring + tooltip language flags and synchronize mirrored Minimap-only icons on World Map.
    void set_minimap_mirror_options(bool enable_mirror, UiLanguage lang) noexcept;
    void sync_mirrored_minimap_icons(bool enable_mirror);
    void sync_unknown_merchant_map_icons(bool reveal_unknown_merchants) noexcept;

    // Synchronize exact-coordinate Quest World Map icons (Not Started / In Progress / Completed / Nearby).
    void sync_quest_map_markers(const QuestHelperConfig& cfg, uint64_t now_ms, bool force = false);

    // Live World Map visibility and UI-thread camera centering onto a world coordinate (x, y, z).
    bool is_world_map_open() const noexcept;
    void request_world_map_center(float x, float y, float z) noexcept;

    ActivePinStatus active_pin_status() const;

private:
    bool build_static_caches_once();
    void build_memory_fragment_cache_once();
    void build_bounty_cache_once();
    void build_landmark_cache_once();
    void build_teleporter_cache_once();
    void build_completion_poi_cache_once();
    void build_vendor_catalog_once();
    void build_quest_map_catalog_once();
    bool ensure_vanilla_map_icon_backups_locked();
    void ensure_early_teleporter_kn_table_locked();
    void apply_vanilla_map_filters_locked(bool hide_memories, bool reveal_teleporters);
    void reset_active_pin_on_reload() noexcept;

    ResolvedQuestSymbols syms_{};
    uint64_t world_ready_since_ms_ = 0;
    void* hooked_tick_obj_ = nullptr;
    uintptr_t* hooked_vtable_ptr_ = nullptr;
    std::vector<std::unique_ptr<uintptr_t[]>> retired_vtables_;

    bool caches_built_ = false;
    bool memory_cache_built_ = false;
    bool bounty_cache_built_ = false;
    bool landmark_cache_built_ = false;
    bool teleporter_cache_built_ = false;
    bool completion_poi_cache_built_ = false;
    bool vendor_catalog_built_ = false;
    bool quest_map_catalog_built_ = false;
    struct CachedQuestMapCatalogEntry {
        uint16_t mission_idx = 0xFFFFu;
        uint32_t mission_key = 0;
        QuestCategory category = QuestCategory::Side;
        bool is_world_start_stub = false;
        std::string title;
        std::string summary;
        ObjectiveCoord start_coord{};
        std::vector<uint32_t> sub_mission_keys;
        std::vector<ObjectiveCoord> sub_coords;
        std::vector<std::string> sub_titles;
    };
    std::vector<CachedQuestMapCatalogEntry> cached_quest_map_catalog_;
    uint64_t last_quest_map_sync_ms_ = 0;
    uint32_t last_quest_map_cfg_sig_ = 0;
    std::vector<NamedLandmarkEntry> landmark_cache_;
    std::unordered_map<uint32_t, uint16_t> mission_key_to_idx_;
    std::vector<MemoryFragmentEntry> cached_memory_fragments_;
    std::vector<TeleporterEntry> cached_teleporters_;
    std::vector<CompletionPoiEntry> cached_completion_pois_;
    std::vector<VendorItemOffer> cached_vendor_offers_;
    struct VanillaMapIconBackup {
        uint8_t* info_ptr = nullptr;
        uint16_t orig_tex18 = 0xFFFFu;
        uint16_t orig_tex1e = 0xFFFFu;
        bool hidden = false;
    };
    struct VanillaMapTeleporterBackup {
        uint32_t lg_idx = 0;
        uint8_t* info_ptr = nullptr;
        uint8_t orig_vis0b = 1;
        uint16_t orig_tex16 = 0xFFFFu;
        uint16_t orig_tex18 = 0xFFFFu;
        uint16_t orig_tex1e = 0xFFFFu;
        uint16_t orig_tex20 = 0xFFFFu;
        bool is_sky_island = false;
        bool is_open_world = false;
        bool revealed = false;
    };
    mutable std::mutex vanilla_map_mutex_;
    mutable std::mutex ui_map_hook_mutex_;
    std::vector<std::unique_ptr<uintptr_t[]>> retired_ui_map_vtables_;
    std::vector<VanillaMapIconBackup> vanilla_map_icon_backups_;
    std::vector<VanillaMapTeleporterBackup> vanilla_map_teleporter_backups_;
    bool early_tp_kn_table_built_ = false;
    struct CachedBountyMeta {
        BountyEntry base{};
        std::vector<uint32_t> sub_mission_keys;
    };
    std::vector<CachedBountyMeta> cached_bounties_;

    struct CachedActorDrops {
        bool is_housing = false;
        bool is_catchable = false;
        std::vector<uint16_t> item_idxs;
    };
    struct CachedItemName {
        std::string internal_name;
        std::string display_name;
    };
    std::unordered_map<uint16_t, CachedActorDrops> gimmick_drop_cache_;
    std::unordered_map<uint16_t, CachedActorDrops> char_drop_cache_;
    std::unordered_map<uint16_t, CachedItemName> item_name_cache_;

    mutable std::mutex pin_mutex_;
    ActivePinStatus active_pin_{};
    std::string pending_pin_label_;
    std::string pending_pin_detail_;
    bool pin_in_flight_ = false;
    uint64_t pin_in_flight_since_ms_ = 0;

    uint32_t cached_self_actor_key_ = 0;
    uint32_t cached_self_session_id_ = 0;
    uint32_t last_srv_tf_hook_req_actor_key_ = 0;
    uint64_t last_srv_tf_hook_req_ms_ = 0;
    uint64_t last_carried_follow_dispatch_ms_ = 0;
    uint32_t last_client_catchee_key_ = 0;
    uint32_t last_client_catchee_owner_key_ = 0;
    uint64_t last_client_catchee_seen_ms_ = 0;
    float last_client_catchee_px_ = 0.0f;
    float last_client_catchee_py_ = 0.0f;
    float last_client_catchee_pz_ = 0.0f;
    bool prev_world_ready_for_carry_ = false;
};

} // namespace nax::qh

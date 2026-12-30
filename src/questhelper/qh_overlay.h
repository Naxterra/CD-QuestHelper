#pragma once

#include "qh_config.h"
#include "qh_fluent_renderer.h"
#include "qh_game_api.h"
#include "qh_model.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace nax::qh {

struct CleanupRouteCommand {
    enum class Type : uint8_t {
        None = 0,
        Start = 1,
        Stop = 2,
        SkipCurrent = 3,
        UpdateFilter = 4,
    };
    Type type = Type::None;
    WorldRegion region = WorldRegion::All;
    uint32_t category_mask = kCleanupMaskAll;
};

class QuestOverlay {
public:
    QuestOverlay() = default;
    ~QuestOverlay();

    QuestOverlay(const QuestOverlay&) = delete;
    QuestOverlay& operator=(const QuestOverlay&) = delete;

    void start(const std::wstring& ini_path, const QuestHelperConfig& initial_cfg);
    void shutdown();

    void toggle_visibility();
    bool is_visible() const noexcept { return visible_.load(std::memory_order_acquire); }
    bool is_search_focused() const noexcept { return search_focused_atomic_.load(std::memory_order_acquire); }
    bool is_hotkey_capture_active(uint64_t now_ms) const noexcept;

    // Non-blocking sync from simulation thread
    void try_sync_external_config(const QuestHelperConfig& cfg) noexcept;
    void try_publish_snapshot(QuestWorldSnapshot&& snapshot) noexcept;
    void try_clear_for_unload() noexcept;
    void notify_world_map_open(bool is_open) noexcept;

    // External (e.g., Crimson Mod Menu) thread-safe config/action accessors
    QuestHelperConfig copy_config() const;
    bool apply_external_config_change(const QuestHelperConfig& new_cfg, bool persist_to_disk);
    void request_refresh_from_external() noexcept;

    // Non-blocking polling from simulation thread
    bool try_consume_config_update(QuestHelperConfig& out_cfg, FILETIME& out_saved_mtime) noexcept;
    bool has_pending_config_activity() const noexcept;
    bool consume_refresh_request() noexcept;
    bool try_consume_pin_command(PinCommand& out_cmd) noexcept;
    bool try_consume_cleanup_command(CleanupRouteCommand& out_cmd) noexcept;
    bool try_consume_center_map_request(float& out_x, float& out_y, float& out_z) noexcept;
    bool try_get_scan_focus(uint32_t& out_focus_mission_key, std::string& out_nearby_query) const noexcept;

    // Non-blocking triggers from global hotkeys on the simulation thread
    bool try_trigger_pin_selected_from_hotkey() noexcept;
    bool try_trigger_clear_pin_from_hotkey() noexcept;

private:
    struct HitRect {
        RECT rc{};
        int kind = 0;
        int arg1 = 0;
        uint32_t key1 = 0;
        uint32_t key2 = 0;
    };

    struct ScrollbarState {
        RECT track_rc{};
        int max_scroll = 0;
        int id = -1;
    };

    static DWORD WINAPI ui_thread_proc(LPVOID param);
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void run_ui_loop();
    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void paint(HWND hwnd);
    void handle_click(HWND hwnd, int x, int y);
    void handle_keydown(HWND hwnd, WPARAM vk, LPARAM lp);
    void handle_char(HWND hwnd, wchar_t ch);
    void handle_mouse_wheel(HWND hwnd, int x, int y, int delta);
    void apply_scrollbar_y(HWND hwnd, int scroll_id, int logical_y);
    void set_search_focused(bool focused) noexcept;
    void cancel_hotkey_capture(HWND hwnd);
    void finish_hotkey_capture(HWND hwnd, uint32_t new_vk);
    void commit_config_change(const QuestHelperConfig& new_cfg, bool persist_to_disk);
    void queue_pin_command_from_ui(const PinCommand& cmd);
    void queue_cleanup_command_from_ui(const CleanupRouteCommand& cmd);
    void queue_world_map_center_from_ui(float x, float y, float z);
    void set_visible_on_ui_thread(bool show, bool no_activate = false);
    void handle_world_map_state_on_ui_thread(HWND hwnd, bool is_open);
    void position_docked_sidebar(HWND hwnd);
    void compute_scaled_window_size(HWND hwnd, uint16_t scale_percent, int& out_w, int& out_h) const noexcept;
    void apply_visual_config_on_ui_thread(HWND hwnd, const QuestHelperConfig& cfg) noexcept;
    POINT client_to_logical(int px, int py) const noexcept;
    void position_near_game_window();
    bool is_current_position_on_screen() const noexcept;
    void refresh_filtered_indices(const QuestHelperConfig& cfg_copy, const QuestWorldSnapshot& snap_copy);

    std::wstring ini_path_;
    HANDLE thread_handle_ = nullptr;
    std::atomic<HWND> hwnd_{nullptr};
    HWND return_hwnd_ = nullptr;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> visible_{false};
    std::atomic<bool> search_focused_atomic_{false};
    std::atomic<bool> save_in_flight_{false};
    std::atomic<bool> refresh_requested_{false};
    std::atomic<uint64_t> menu_config_version_{0};
    std::atomic<uint64_t> last_consumed_version_{0};
    std::atomic<bool> capturing_hotkey_{false};
    std::atomic<uint64_t> capture_cooldown_until_ms_{0};

    mutable std::mutex mutex_;
    QuestHelperConfig cfg_{};
    std::shared_ptr<const QuestWorldSnapshot> snapshot_ = std::make_shared<QuestWorldSnapshot>();
    FILETIME last_saved_mtime_{};
    PinCommand pending_pin_cmd_{};
    CleanupRouteCommand pending_cleanup_cmd_{};
    bool pending_center_map_ = false;
    float pending_center_x_ = 0.0f;
    float pending_center_y_ = 0.0f;
    float pending_center_z_ = 0.0f;
    uint32_t focus_mission_key_ = 0;
    std::string nearby_query_utf8_;

    // UI-thread-only state
    int active_tab_ = 0; // 0 = Quests, 1 = Memories, 2 = Bounties, 3 = Teleporters, 4 = Nearby, 5 = Completion, 6 = Puzzles & Abyss, 7 = Vendors, 8 = Settings, 9 = Mounts
    QuestCategory category_filter_ = QuestCategory::All;
    QuestSortMode quest_sort_mode_ = QuestSortMode::Distance;
    const QuestWorldSnapshot* cached_filter_snap_ptr_ = nullptr;
    QuestCategory cached_filter_cat_ = QuestCategory::All;
    QuestSortMode cached_filter_sort_ = QuestSortMode::Distance;
    bool cached_filter_world_ = false;
    bool cached_filter_chall_ = false;
    std::string cached_filter_search_;
    std::string quest_search_utf8_;
    std::string nearby_search_utf8_;
    WorldRegion memory_region_filter_ = WorldRegion::All;
    bool memory_show_learned_ = false;
    std::string memory_search_utf8_;
    uint32_t selected_memory_key_ = 0;
    int memory_scroll_ = 0;
    std::vector<size_t> filtered_memory_indices_;
    WorldRegion bounty_region_filter_ = WorldRegion::All;
    bool bounty_show_completed_ = false;
    std::string bounty_search_utf8_;
    uint32_t selected_bounty_key_ = 0;
    int bounty_scroll_ = 0;
    std::vector<size_t> filtered_bounty_indices_;
    WorldRegion teleporter_region_filter_ = WorldRegion::All;
    bool teleporter_show_unlocked_ = true; // Show both ACQUIRED and MISSING clearly by default; toggleable to Missing Only
    std::string teleporter_search_utf8_;
    uint32_t selected_teleporter_key_ = 0;
    int teleporter_scroll_ = 0;
    std::vector<size_t> filtered_teleporter_indices_;
    WorldRegion dash_region_filter_ = WorldRegion::All;
    int dash_sub_mode_ = 0; // 0 = Next Steps & Unlocks, 1 = All Categories
    CompletionPoiKind dash_poi_kind_filter_ = CompletionPoiKind::All;
    bool dash_show_completed_ = false;
    uint32_t dash_cleanup_mask_ = kCleanupMaskAll;
    std::string dash_search_utf8_;
    int dash_poi_scroll_ = 0;
    std::vector<size_t> filtered_poi_indices_;
    std::vector<ProgressionGuideItem> cached_guide_items_;
    WorldRegion puzzle_region_filter_ = WorldRegion::All;
    PuzzleGuideCategory dash_puzzle_cat_ = PuzzleGuideCategory::All;
    bool puzzle_show_completed_ = false;
    std::string puzzle_search_utf8_;
    int puzzle_scroll_ = 0;
    std::vector<PuzzleGuideEntry> cached_puzzle_items_;
    WorldRegion vendor_region_filter_ = WorldRegion::All;
    VendorItemCategory vendor_category_filter_ = VendorItemCategory::All;
    bool vendor_buyable_only_ = true;
    std::string vendor_search_utf8_;
    uint32_t selected_vendor_npc_ = 0xFFFFFFFFu;
    int vendor_dir_scroll_ = 0;
    int vendor_scroll_ = 0;
    std::vector<size_t> filtered_vendor_indices_;
    MountGuideCategory mount_cat_filter_ = MountGuideCategory::All;
    std::string mount_search_utf8_;
    uint32_t selected_mount_id_ = 1u;
    int mount_scroll_ = 0;
    int mount_detail_scroll_ = 0;
    int last_max_mount_detail_scroll_ = 0;
    std::vector<MountGuideEntry> cached_mount_items_;
    bool search_focused_ = false;
    uint32_t selected_mission_key_ = 0;
    int list_scroll_ = 0;
    int detail_scroll_ = 0;
    int last_max_detail_scroll_ = 0;
    int nearby_scroll_ = 0;
    int capturing_hotkey_idx_ = -1;
    bool dragging_window_ = false;
    int dragging_scrollbar_id_ = -1;
    bool has_custom_position_ = false;
    bool has_custom_size_ = false;
    uint64_t last_hover_paint_ms_ = 0;
    POINT drag_offset_{};
    std::vector<size_t> filtered_indices_;
    std::vector<HitRect> hit_rects_;
    std::vector<ScrollbarState> scrollbars_;
    FluentRenderer renderer_;
    static constexpr FluentFont font_title_ = FluentFont::Title;
    static constexpr FluentFont font_section_ = FluentFont::Section;
    static constexpr FluentFont font_body_ = FluentFont::Body;
    static constexpr FluentFont font_bold_ = FluentFont::Bold;
    static constexpr FluentFont font_small_ = FluentFont::Small;
    int current_win_w_ = 1104;
    int current_win_h_ = 640;
    uint16_t applied_scale_percent_ = kDefaultUiScalePercent;
    uint8_t applied_opacity_ = 242;
    bool applied_acrylic_ = true;
    UiLanguage applied_font_lang_ = UiLanguage::English;
    bool world_map_open_ = false;
    bool docked_for_world_map_ = false;
    bool auto_opened_for_world_map_ = false;
    RECT saved_floating_rc_{};
    bool has_saved_floating_rc_ = false;
    POINT hover_logical_{-1, -1};
    bool tracking_mouse_leave_ = false;
    float nav_indicator_y_ = 70.0f;
    bool nav_indicator_init_ = false;
    bool anim_timer_active_ = false;
};

} // namespace nax::qh

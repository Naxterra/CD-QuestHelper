#include "qh_cmm_bridge.h"
#include "qh_config.h"
#include "qh_game_api.h"
#include "qh_overlay.h"

#include "../common/hotkey_chord.h"
#include "../common/logger.h"
#include "../common/ui_sound.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cwctype>
#include <string>
#include <vector>

namespace {

HMODULE g_self_module = nullptr;
std::atomic<bool> g_stop_requested{false};
std::atomic<nax::qh::SimulationTickFn> g_orig_tick_fn{nullptr};
std::atomic<bool> g_desired_hide_memories{true};
std::atomic<bool> g_desired_reveal_teleporters{true};

std::wstring g_ini_path;
FILETIME g_ini_mtime{};
nax::qh::QuestHelperConfig g_cfg{};
nax::qh::QuestGameBridge g_bridge{};
nax::qh::QuestOverlay g_overlay{};
nax::qh::CmmBridge g_cmm_bridge{};

uint64_t g_last_snapshot_ms = 0;
uint64_t g_last_bg_map_sync_ms = 0;
uint64_t g_last_reload_check_ms = 0;
uint64_t g_last_cleanup_check_ms = 0;
bool g_in_tick = false;
bool g_was_world_ready = false;
bool g_was_overlay_open = false;
bool g_was_world_map_open = false;

uint32_t g_last_focus_key = 0;
std::string g_last_nearby_query;

// Simulation-thread-only Auto-Advancing Cleanup Route state (Milestone 2).
bool g_cleanup_active = false;
nax::qh::WorldRegion g_cleanup_region = nax::qh::WorldRegion::All;
uint32_t g_cleanup_mask = nax::qh::kCleanupMaskAll;
bool g_cleanup_has_target = false;
nax::qh::CleanupRouteTarget g_cleanup_current_target{};
uint32_t g_cleanup_completed_session = 0;
uint32_t g_cleanup_remaining = 0;
std::vector<uint64_t> g_cleanup_skipped_keys;

bool g_prev_menu_down = false;
bool g_prev_refresh_down = false;
bool g_prev_pin_down = false;
bool g_prev_clear_down = false;

std::wstring to_lower_w(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring get_module_path(HMODULE mod) {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD len = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() - 1) return std::wstring(buf.data(), len);
        if (buf.size() >= 32768) return {};
        buf.resize(buf.size() * 2);
    }
}

std::wstring get_module_dir(HMODULE mod) {
    const std::wstring path = get_module_path(mod);
    if (path.empty()) return L".";
    const size_t slash = path.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? path.substr(0, slash) : L".";
}

bool is_game_host_process() {
    const std::wstring exe = to_lower_w(get_module_path(nullptr));
    const size_t slash = exe.find_last_of(L"\\/");
    const std::wstring base = (slash != std::wstring::npos) ? exe.substr(slash + 1) : exe;
    return base == L"crimsondesert.exe";
}

bool get_file_mtime(const std::wstring& path, FILETIME& out_ft) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    out_ft = fad.ftLastWriteTime;
    return true;
}

bool is_current_process_foreground() noexcept {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

void sync_hotkey_states_to_hardware() noexcept {
    g_prev_menu_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_menu);
    g_prev_refresh_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_refresh);
    g_prev_pin_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_pin_best);
    g_prev_clear_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_clear_pin);
}

bool consume_rising_edge(uint32_t chord, bool& prev_down) noexcept {
    return nax::hk::consume_chord_rising_edge_async(chord, prev_down);
}

void maybe_hot_reload_config(uint64_t now_ms) {
    if (g_overlay.has_pending_config_activity()) {
        return;
    }
    if (now_ms >= g_last_reload_check_ms && (now_ms - g_last_reload_check_ms) < 2000) {
        return;
    }
    g_last_reload_check_ms = now_ms;

    FILETIME ft{};
    if (!get_file_mtime(g_ini_path, ft)) {
        return;
    }
    if (ft.dwLowDateTime == g_ini_mtime.dwLowDateTime && ft.dwHighDateTime == g_ini_mtime.dwHighDateTime) {
        return;
    }

    nax::qh::QuestHelperConfig reloaded = g_cfg;
    if (!nax::qh::reload_config_file(g_ini_path, reloaded)) {
        return;
    }
    g_ini_mtime = ft;
    g_cfg = reloaded;
    sync_hotkey_states_to_hardware();
    g_overlay.try_sync_external_config(g_cfg);
    nax::Logger::instance().info(
        "Hot-reloaded NaxQuestHelper.ini: lang=%s tracePin=%d scanRadius=%.0fm menuKey=%s",
        nax::qh::language_code(g_cfg.language),
        g_cfg.pin_use_trace_waypoint ? 1 : 0,
        g_cfg.resource_scan_radius_meters,
        nax::qh::hotkey_name(g_cfg.hotkey_menu).c_str());
}

struct ReentrancyGuard {
    bool& flag;
    explicit ReentrancyGuard(bool& f) : flag(f) { flag = true; }
    ~ReentrancyGuard() { flag = false; }
};

void __fastcall nax_qh_simulation_tick_hook(void* self, uint8_t active) {
    if (auto orig = g_orig_tick_fn.load(std::memory_order_acquire)) {
        orig(self, active);
    }

    if (g_stop_requested.load(std::memory_order_acquire) || g_in_tick) {
        return;
    }
    ReentrancyGuard guard(g_in_tick);

    const uint64_t now_ms = GetTickCount64();

    // 1. Apply any menu-initiated config updates without blocking.
    const bool prev_hide_map_memories = g_cfg.hide_learned_memories_on_map;
    const bool prev_reveal_map_teleporters = g_cfg.reveal_teleporters_on_map;
    const bool prev_mirror_minimap_icons = g_cfg.show_minimap_icons_on_world_map;
    const auto prev_language = g_cfg.language;
    nax::qh::QuestHelperConfig updated_cfg{};
    FILETIME saved_mtime{};
    if (g_overlay.try_consume_config_update(updated_cfg, saved_mtime)) {
        g_cfg = updated_cfg;
        g_desired_hide_memories.store(g_cfg.hide_learned_memories_on_map, std::memory_order_release);
        g_desired_reveal_teleporters.store(g_cfg.reveal_teleporters_on_map, std::memory_order_release);
        g_bridge.set_minimap_mirror_options(
            g_cfg.show_minimap_icons_on_world_map, g_cfg.language);
        if (saved_mtime.dwLowDateTime != 0 || saved_mtime.dwHighDateTime != 0) {
            g_ini_mtime = saved_mtime;
        }
        sync_hotkey_states_to_hardware();
    } else {
        maybe_hot_reload_config(now_ms);
        g_desired_hide_memories.store(g_cfg.hide_learned_memories_on_map, std::memory_order_release);
        g_desired_reveal_teleporters.store(g_cfg.reveal_teleporters_on_map, std::memory_order_release);
        g_bridge.set_minimap_mirror_options(
            g_cfg.show_minimap_icons_on_world_map, g_cfg.language);
    }

    // 2. Drain confirmed native map pin updates from the lock-free server SPSC ring buffer.
    g_bridge.drain_pin_feedback();

    // 3. Process global hotkeys while game/overlay is foreground, no search input is focused,
    //    and hotkey capture/cooldown is inactive (exact modifier match per bound chord).
    bool force_refresh = g_overlay.consume_refresh_request() ||
                         (g_cfg.hide_learned_memories_on_map != prev_hide_map_memories) ||
                         (g_cfg.reveal_teleporters_on_map != prev_reveal_map_teleporters) ||
                         (g_cfg.show_minimap_icons_on_world_map != prev_mirror_minimap_icons) ||
                         (g_cfg.language != prev_language);
    bool opening_overlay = false;
    const bool hotkeys_allowed = is_current_process_foreground() &&
                                 !g_overlay.is_hotkey_capture_active(now_ms) &&
                                 !g_overlay.is_search_focused();
    if (hotkeys_allowed) {
        if (consume_rising_edge(g_cfg.hotkey_menu, g_prev_menu_down)) {
            const bool opening = !g_overlay.is_visible();
            g_overlay.toggle_visibility();
            if (g_cfg.audio_feedback) {
                nax::play_ui_sound_async(opening ? nax::UiSoundKind::MenuOpen : nax::UiSoundKind::MenuClose);
            }
            if (opening) {
                opening_overlay = true;
                force_refresh = true;
            }
        }
        if (consume_rising_edge(g_cfg.hotkey_refresh, g_prev_refresh_down)) {
            force_refresh = true;
            if (g_cfg.audio_feedback) {
                nax::play_ui_sound_async(nax::UiSoundKind::ActionSweep);
            }
        }
        if (consume_rising_edge(g_cfg.hotkey_pin_best, g_prev_pin_down)) {
            if (g_overlay.try_trigger_pin_selected_from_hotkey() && g_cfg.audio_feedback) {
                nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
            }
        }
        if (consume_rising_edge(g_cfg.hotkey_clear_pin, g_prev_clear_down)) {
            if (g_overlay.try_trigger_clear_pin_from_hotkey() && g_cfg.audio_feedback) {
                nax::play_ui_sound_async(nax::UiSoundKind::ToggleOff);
            }
        }
    } else {
        // Synchronize edge-detector states to live hardware keys so held keys never phantom-trigger when allowed again.
        sync_hotkey_states_to_hardware();
    }

    // 4. Keep world readiness timer advancing smoothly; clear stale UI snapshot & queued pin on unload/reload.
    bool world_ready = false;
    g_bridge.update_world_readiness(now_ms, world_ready);
    // Run carried-actor teleport tracker even while world_ready is false so cross-region fast travel
    // teleports a carried outlaw/NPC on the server before the old sector unloads.
    g_bridge.tick_carried_actor_teleport(g_cfg.keep_carried_actor_on_teleport, now_ms, world_ready);
    if (!world_ready) {
        if (g_was_world_ready) {
            g_was_world_ready = false;
            g_last_snapshot_ms = 0;
            g_last_bg_map_sync_ms = 0;
            g_last_cleanup_check_ms = 0;
            g_cleanup_has_target = false;
            if (g_was_world_map_open) {
                g_was_world_map_open = false;
                g_overlay.notify_world_map_open(false);
            }
            g_overlay.try_clear_for_unload();
        }
        return;
    }
    g_was_world_ready = true;
    if (active == 0) {
        return;
    }

    // 4b. Track World Map open/closed transitions for Auto-Dock sidebar and dispatch World Map camera centering.
    const bool wm_open_now = g_bridge.is_world_map_open();
    if (wm_open_now != g_was_world_map_open) {
        g_was_world_map_open = wm_open_now;
        g_overlay.notify_world_map_open(wm_open_now);
    }
    {
        float cx = 0.0f, cy = 0.0f, cz = 0.0f;
        if (g_overlay.try_consume_center_map_request(cx, cy, cz)) {
            g_bridge.request_world_map_center(cx, cy, cz);
        }
    }

    // 5. Execute any pending native map pin command once no prior pin task is in flight.
    if (!g_bridge.is_pin_in_flight(now_ms)) {
        nax::qh::PinCommand pin_cmd{};
        if (g_overlay.try_consume_pin_command(pin_cmd)) {
            if (g_bridge.dispatch_pin_command(pin_cmd, now_ms)) {
                force_refresh = true;
            }
        }
    }

    // 5b. Consume Auto-Advancing Cleanup Route commands from the overlay.
    bool cleanup_force_tick = false;
    {
        nax::qh::CleanupRouteCommand ccmd{};
        if (g_overlay.try_consume_cleanup_command(ccmd)) {
            switch (ccmd.type) {
                case nax::qh::CleanupRouteCommand::Type::Start:
                    g_cleanup_active = true;
                    g_cleanup_region = ccmd.region;
                    g_cleanup_mask = (ccmd.category_mask != 0u) ? ccmd.category_mask : nax::qh::kCleanupMaskAll;
                    g_cleanup_skipped_keys.clear();
                    g_cleanup_has_target = false;
                    cleanup_force_tick = true;
                    force_refresh = true;
                    break;
                case nax::qh::CleanupRouteCommand::Type::Stop:
                    g_cleanup_active = false;
                    g_cleanup_has_target = false;
                    g_cleanup_skipped_keys.clear();
                    force_refresh = true;
                    break;
                case nax::qh::CleanupRouteCommand::Type::SkipCurrent:
                    if (g_cleanup_active && g_cleanup_has_target) {
                        g_cleanup_skipped_keys.push_back(g_cleanup_current_target.route_key());
                        g_cleanup_has_target = false;
                        cleanup_force_tick = true;
                        force_refresh = true;
                    }
                    break;
                case nax::qh::CleanupRouteCommand::Type::UpdateFilter:
                    g_cleanup_region = ccmd.region;
                    g_cleanup_mask = (ccmd.category_mask != 0u) ? ccmd.category_mask : nax::qh::kCleanupMaskAll;
                    if (g_cleanup_active) {
                        g_cleanup_has_target = false;
                        cleanup_force_tick = true;
                        force_refresh = true;
                    }
                    break;
                default:
                    break;
            }
        }
    }

    auto process_cleanup_route = [&](nax::qh::QuestWorldSnapshot& snap) {
        if (g_cleanup_active) {
            if (g_cleanup_has_target &&
                nax::qh::is_cleanup_target_completed(snap, g_cleanup_current_target.kind, g_cleanup_current_target.unique_id)) {
                ++g_cleanup_completed_session;
                g_cleanup_has_target = false;
                if (g_cfg.audio_feedback) {
                    nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                }
                nax::Logger::instance().info(
                    "Auto-Cleanup Route target completed ('%s'); advancing to next nearest missing target.",
                    g_cleanup_current_target.title.c_str());
            }

            nax::qh::CleanupRouteTarget next_t{};
            uint32_t rem = 0;
            const bool have_next = nax::qh::select_nearest_cleanup_target(
                snap, g_cleanup_region, g_cleanup_mask, g_cleanup_skipped_keys, next_t, rem);
            g_cleanup_remaining = rem;

            if (!g_cleanup_has_target) {
                if (have_next && !g_bridge.is_pin_in_flight(now_ms)) {
                    nax::qh::PinCommand pcmd{};
                    pcmd.type = nax::qh::PinCommand::Type::SetPin;
                    pcmd.x = next_t.x;
                    pcmd.y = next_t.y;
                    pcmd.z = next_t.z;
                    pcmd.icon_type = 0;
                    pcmd.color_index = g_cfg.pin_color_index;
                    pcmd.is_trace_pin = true;
                    pcmd.replace_previous = true;
                    pcmd.label = "[AUTO] " + next_t.title;
                    if (g_bridge.dispatch_pin_command(pcmd, now_ms)) {
                        g_cleanup_current_target = next_t;
                        g_cleanup_has_target = true;
                    }
                } else if (!have_next) {
                    g_cleanup_active = false;
                    g_cleanup_has_target = false;
                    nax::Logger::instance().info("Auto-Cleanup Route finished: 0 missing targets remain in selection.");
                }
            } else if (nax::qh::is_coord_nonzero(snap.player_x, snap.player_y, snap.player_z)) {
                g_cleanup_current_target.distance_m = nax::qh::horizontal_distance(
                    snap.player_x, snap.player_z, g_cleanup_current_target.x, g_cleanup_current_target.z);
                g_cleanup_current_target.bearing_deg = nax::qh::compute_bearing_deg(
                    snap.player_x, snap.player_z, g_cleanup_current_target.x, g_cleanup_current_target.z);
                g_cleanup_current_target.compass_dir = nax::qh::bearing_to_compass(g_cleanup_current_target.bearing_deg);
            }
        } else {
            g_cleanup_remaining = 0;
        }
        snap.cleanup_route.active = g_cleanup_active;
        snap.cleanup_route.region = g_cleanup_region;
        snap.cleanup_route.category_mask = g_cleanup_mask;
        snap.cleanup_route.completed_in_session = g_cleanup_completed_session;
        snap.cleanup_route.remaining_count = g_cleanup_remaining;
        snap.cleanup_route.has_target = g_cleanup_has_target;
        snap.cleanup_route.current_target = g_cleanup_current_target;
    };

    // 6. Refresh full quest + nearby resource snapshot only while the overlay is open (every 2500ms or on request),
    //    or at a 2000ms cadence when Auto-Advancing Cleanup Route is active while the overlay is closed.
    const bool overlay_open = g_overlay.is_visible() || opening_overlay;
    const bool just_opened = overlay_open && !g_was_overlay_open;
    g_was_overlay_open = overlay_open;
    if (overlay_open) {
        if (force_refresh || just_opened || cleanup_force_tick || g_last_snapshot_ms == 0 || (now_ms - g_last_snapshot_ms) >= 2500u) {
            g_last_snapshot_ms = now_ms;
            g_last_bg_map_sync_ms = now_ms;
            g_last_cleanup_check_ms = now_ms;
            g_overlay.try_get_scan_focus(g_last_focus_key, g_last_nearby_query);

            nax::qh::QuestWorldSnapshot snap{};
            if (g_bridge.capture_quest_snapshot(g_cfg, now_ms, g_last_focus_key, g_last_nearby_query, snap)) {
                process_cleanup_route(snap);
                g_overlay.try_publish_snapshot(std::move(snap));
            }
        }
    } else if (g_cleanup_active && (cleanup_force_tick || g_last_cleanup_check_ms == 0 || (now_ms - g_last_cleanup_check_ms) >= 2000u)) {
        g_last_cleanup_check_ms = now_ms;
        nax::qh::QuestWorldSnapshot snap{};
        if (g_bridge.capture_quest_snapshot(g_cfg, now_ms, 0u, std::string{}, snap, false)) {
            process_cleanup_route(snap);
            g_overlay.try_publish_snapshot(std::move(snap));
        }
    } else if (force_refresh || g_last_bg_map_sync_ms == 0 || (now_ms - g_last_bg_map_sync_ms) >= 5000u) {
        g_last_bg_map_sync_ms = now_ms;
        g_bridge.sync_background_map_state(g_cfg);
    }
}

DWORD WINAPI bootstrap_thread(LPVOID param) {
    HMODULE thread_ref = reinterpret_cast<HMODULE>(param);

    if (!is_game_host_process()) {
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    const std::wstring dir = get_module_dir(g_self_module);
    g_ini_path = dir + L"\\NaxQuestHelper.ini";
    const std::wstring log_path = dir + L"\\NaxQuestHelper.log";

    nax::Logger::instance().init(log_path, "Nax-QuestHelper");
    nax::Logger::instance().info("Nax-QuestHelper %s initializing inside CrimsonDesert.exe (PID=%lu)...",
        nax::qh::kQuestHelperVersionA,
        GetCurrentProcessId());

    const auto cfg_status = nax::qh::load_or_create_config_file(g_ini_path, g_cfg);
    if (cfg_status == nax::qh::ConfigLoadStatus::Loaded || cfg_status == nax::qh::ConfigLoadStatus::Created) {
        get_file_mtime(g_ini_path, g_ini_mtime);
    }
    const std::string init_menu_key = nax::qh::hotkey_name(g_cfg.hotkey_menu);
    const std::string init_refresh_key = nax::qh::hotkey_name(g_cfg.hotkey_refresh);
    nax::Logger::instance().info(
        "Config ready: lang=%s tracePin=%d scanRadius=%.0fm menuKey=%s refreshKey=%s",
        nax::qh::language_code(g_cfg.language),
        g_cfg.pin_use_trace_waypoint ? 1 : 0,
        g_cfg.resource_scan_radius_meters,
        init_menu_key.c_str(),
        init_refresh_key.c_str());

    // Grace delay so DRM startup and sibling ASI plugins (such as NaxAutoLoot.asi) settle cleanly.
    for (int i = 0; i < 25 && !g_stop_requested.load(std::memory_order_acquire); ++i) {
        Sleep(100);
    }
    if (g_stop_requested.load(std::memory_order_acquire)) {
        nax::Logger::instance().shutdown();
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    const uintptr_t exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!g_bridge.initialize(exe_base)) {
        nax::Logger::instance().error("Symbol resolution failed; Nax-QuestHelper remains idle.");
        nax::Logger::instance().shutdown();
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    // Pin module before hooking the simulation vtable or starting the overlay thread.
    HMODULE pinned_mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&nax_qh_simulation_tick_hook),
            &pinned_mod)) {
        nax::Logger::instance().error("Failed to pin NaxQuestHelper.asi before hooking (err=%lu).", GetLastError());
        nax::Logger::instance().shutdown();
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    sync_hotkey_states_to_hardware();
    g_overlay.start(g_ini_path, g_cfg);

    // Publish initial vanilla-map filter booleans atomically BEFORE installing the simulation tick hook
    // so bootstrap_thread always honors live simulation-thread config toggles instead of stale startup values.
    g_desired_hide_memories.store(g_cfg.hide_learned_memories_on_map, std::memory_order_release);
    g_desired_reveal_teleporters.store(g_cfg.reveal_teleporters_on_map, std::memory_order_release);
    g_bridge.set_minimap_mirror_options(
        g_cfg.show_minimap_icons_on_world_map, g_cfg.language);

    bool logged_ready = false;
    bool ui_map_hooks_ready = g_bridge.ensure_ui_map_vtable_hooks();
    bool vanilla_map_filter_prepared = g_bridge.prepare_vanilla_map_filters(
        g_desired_hide_memories.load(std::memory_order_acquire),
        g_desired_reveal_teleporters.load(std::memory_order_acquire));
    g_cmm_bridge.try_register(&g_overlay);
    while (!g_stop_requested.load(std::memory_order_acquire)) {
        if (!g_cmm_bridge.is_registered()) {
            g_cmm_bridge.try_register(&g_overlay);
        }
        if (!ui_map_hooks_ready) {
            ui_map_hooks_ready = g_bridge.ensure_ui_map_vtable_hooks();
        }
        if (!vanilla_map_filter_prepared) {
            vanilla_map_filter_prepared = g_bridge.prepare_vanilla_map_filters(
                g_desired_hide_memories.load(std::memory_order_acquire),
                g_desired_reveal_teleporters.load(std::memory_order_acquire));
        }
        if (g_bridge.ensure_tick_vtable_hook(&nax_qh_simulation_tick_hook, g_orig_tick_fn)) {
            if (!logged_ready) {
                logged_ready = true;
                nax::Logger::instance().info(
                    "Nax-QuestHelper active (zero code patches). Hotkeys: %s=Menu %s=Refresh.",
                    init_menu_key.c_str(),
                    init_refresh_key.c_str());
                nax::Logger::instance().flush();
            }
            nax::Logger::instance().flush_if_dirty();
            Sleep(1000);
        } else {
            nax::Logger::instance().flush_if_dirty();
            Sleep(250);
        }
    }

    g_cmm_bridge.unregister();
    g_bridge.restore_ui_map_vtable_hooks();
    g_bridge.apply_vanilla_map_filters(false, false);
    g_overlay.shutdown();
    nax::Logger::instance().shutdown();
    if (thread_ref) {
        FreeLibraryAndExitThread(thread_ref, 0);
    }
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID lpv_reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = mod;
        DisableThreadLibraryCalls(mod);

        HMODULE thread_ref = nullptr;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&DllMain),
                &thread_ref)) {
            HANDLE h = CreateThread(nullptr, 0, bootstrap_thread, thread_ref, 0, nullptr);
            if (h) {
                CloseHandle(h);
            }
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop_requested.store(true, std::memory_order_release);
        g_bridge.notify_shutdown();
        if (lpv_reserved != nullptr) {
            return TRUE;
        }
    }
    return TRUE;
}

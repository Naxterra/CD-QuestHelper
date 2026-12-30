#include "qh_overlay.h"

#include "../common/hotkey_chord.h"
#include "../common/logger.h"
#include "../common/ui_sound.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace nax::qh {

namespace {

constexpr int kNavRailWidth = 164;
constexpr int kWinWidth = 940; // Content pane logical width (0..940 inside content offset)
constexpr int kFullWinWidth = kNavRailWidth + kWinWidth; // 1104 total logical width
constexpr int kWinHeight = 640;
constexpr int kHeaderHeight = 48;
constexpr int kTabHeight = 34;
constexpr int kLeftPaneWidth = 345;
constexpr int kPad = 14;
constexpr UINT kMsgToggle = WM_APP + 201;
constexpr UINT kMsgRepaint = WM_APP + 202;
constexpr UINT kMsgWorldMapState = WM_APP + 203;
constexpr UINT_PTR kTimerRefreshId = 77;
constexpr UINT_PTR kTimerAnimId = 78;
constexpr uint64_t kPostCaptureCooldownMs = 250;

// Unified semantic dark-mode palette:
// Blue = selected/active UI & Pin actions, Green = ON/Active/Done, Gold = highlights/distances, Red = destructive (Clear Pin / Stop Route) only.
constexpr COLORREF kColBg = RGB(18, 20, 26);
constexpr COLORREF kColPanel = RGB(24, 27, 35);
constexpr COLORREF kColCard = RGB(31, 35, 45);
constexpr COLORREF kColCardSel = RGB(34, 44, 60);
constexpr COLORREF kColBorder = RGB(52, 58, 74);
constexpr COLORREF kColBorderAcc = RGB(92, 162, 232);
constexpr COLORREF kColAccent = RGB(204, 58, 58);
constexpr COLORREF kColGold = RGB(230, 184, 92);
constexpr COLORREF kColGreen = RGB(84, 198, 128);
constexpr COLORREF kColBlue = RGB(92, 168, 238);
constexpr COLORREF kColText = RGB(235, 238, 245);
constexpr COLORREF kColMuted = RGB(152, 160, 178);
constexpr COLORREF kColDim = RGB(112, 120, 138);
constexpr COLORREF kColBtn = RGB(42, 47, 60);
constexpr COLORREF kColBtnAccent = RGB(44, 98, 164);
constexpr COLORREF kColBtnDanger = RGB(164, 48, 48);
constexpr COLORREF kColToggleOnBg = RGB(28, 54, 42);
constexpr COLORREF kColToggleOnBd = RGB(74, 178, 118);
constexpr COLORREF kColInputBg = RGB(15, 17, 22);

enum HitKind : int {
    kHitClose = 1,
    kHitLang = 2,
    kHitRefresh = 3,
    kHitClearPin = 4,
    kHitTab = 5,
    kHitCategory = 6,
    kHitSearchBox = 7,
    kHitSearchClear = 8,
    kHitSelectQuest = 9,
    kHitPinStep = 10,
    kHitPinBest = 11,
    kHitFindNearby = 12,
    kHitPinNearby = 13,
    kHitNearbyAll = 14,
    kHitToggleSetting = 15,
    kHitRadiusPreset = 16,
    kHitColorPreset = 17,
    kHitHotkeyRow = 18,
    kHitMemoryRegion = 19,
    kHitMemoryToggleLearned = 20,
    kHitSelectMemory = 21,
    kHitPinMemory = 22,
    kHitBountyRegion = 23,
    kHitBountyToggleCompleted = 24,
    kHitSelectBounty = 25,
    kHitPinBountyOutlaw = 26,
    kHitPinBountyTurnin = 27,
    kHitTeleporterRegion = 28,
    kHitTeleporterToggleUnlocked = 29,
    kHitSelectTeleporter = 30,
    kHitPinTeleporter = 31,
    kHitUiScalePreset = 32,
    kHitSortMode = 33,
    kHitDashRegion = 34,
    kHitDashPoiKind = 35,
    kHitDashToggleCompleted = 36,
    kHitDashPinPoi = 37,
    kHitCleanupToggleMask = 38,
    kHitCleanupStartStop = 39,
    kHitCleanupSkip = 40,
    kHitVendorRegion = 41,
    kHitVendorToggleBuyable = 42,
    kHitVendorPin = 43,
    kHitDashMode = 44,
    kHitDashPinGuide = 45,
    kHitVendorSelectNpc = 46,
    kHitVendorCategory = 47,
    kHitVendorPinNpc = 48,
    kHitDashPuzzleCat = 49,
    kHitDashPinPuzzle = 50,
    kHitPuzzleRegion = 51,
    kHitPuzzleToggleCompleted = 52,
    kHitScrollbar = 53,
    kHitDockToggle = 54,
    kHitMountCategory = 55,
    kHitSelectMount = 56,
    kHitPinMount = 57,
};

std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

void fill_solid_rect(FluentRenderer& r, const RECT& rc, COLORREF col) {
    r.fill_rect(rc, col);
}

void draw_round_box(FluentRenderer& r, const RECT& rc, COLORREF fill, COLORREF border, int radius = 6, bool hovered = false) {
    r.draw_round_box(rc, fill, border, static_cast<float>(radius), hovered);
}

void draw_text_line(FluentRenderer& r, FluentFont font, const RECT& rc, const std::wstring& text, COLORREF color, UINT align = DT_LEFT) {
    r.draw_text_line(font, rc, text, color, align);
}

int draw_text_wrapped(FluentRenderer& r, FluentFont font, const RECT& rc, const std::wstring& text, COLORREF color) {
    return r.draw_text_wrapped(font, rc, text, color);
}

HWND find_game_window() {
    struct Finder {
        DWORD pid;
        HWND best;
    } f{GetCurrentProcessId(), nullptr};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* st = reinterpret_cast<Finder*>(lp);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != st->pid || !IsWindowVisible(hwnd)) {
            return TRUE;
        }
        wchar_t cls[64]{};
        GetClassNameW(hwnd, cls, 64);
        if (std::wcsstr(cls, L"NaxQuestHelper") || std::wcsstr(cls, L"NaxAutoLoot")) {
            return TRUE;
        }
        RECT rc{};
        if (GetWindowRect(hwnd, &rc) && (rc.right - rc.left) >= 640 && (rc.bottom - rc.top) >= 360) {
            st->best = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&f));
    return f.best;
}

bool get_file_mtime(const std::wstring& path, FILETIME& out_ft) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    out_ft = fad.ftLastWriteTime;
    return true;
}

const QuestEntry* find_quest_by_key(const QuestWorldSnapshot& snap, uint32_t mission_key) noexcept {
    for (const auto& q : snap.quests) {
        if (q.mission_key == mission_key) {
            return &q;
        }
    }
    return nullptr;
}

const MemoryFragmentEntry* find_memory_by_key(const QuestWorldSnapshot& snap, uint32_t knowledge_key) noexcept {
    for (const auto& m : snap.memory_fragments) {
        if (m.knowledge_key == knowledge_key) {
            return &m;
        }
    }
    return nullptr;
}

const BountyEntry* find_bounty_by_key(const QuestWorldSnapshot& snap, uint32_t mission_key) noexcept {
    for (const auto& b : snap.bounties) {
        if (b.mission_key == mission_key) {
            return &b;
        }
    }
    return nullptr;
}

const TeleporterEntry* find_teleporter_by_key(const QuestWorldSnapshot& snap, uint32_t knowledge_key) noexcept {
    for (const auto& tp : snap.teleporters) {
        if (tp.knowledge_key == knowledge_key) {
            return &tp;
        }
    }
    return nullptr;
}

} // namespace

QuestOverlay::~QuestOverlay() {
    shutdown();
}

void QuestOverlay::start(const std::wstring& ini_path, const QuestHelperConfig& initial_cfg) {
    if (thread_handle_) {
        return;
    }
    ini_path_ = ini_path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfg_ = initial_cfg;
    }
    stop_requested_.store(false, std::memory_order_release);
    thread_handle_ = CreateThread(nullptr, 0, ui_thread_proc, this, 0, nullptr);
}

void QuestOverlay::shutdown() {
    stop_requested_.store(true, std::memory_order_release);
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h) {
        PostMessageW(h, WM_CLOSE, 0, 0);
    }
    if (thread_handle_) {
        WaitForSingleObject(thread_handle_, 2000);
        CloseHandle(thread_handle_);
        thread_handle_ = nullptr;
    }
}

void QuestOverlay::toggle_visibility() {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h) {
        PostMessageW(h, kMsgToggle, 0, 0);
    }
}

bool QuestOverlay::is_hotkey_capture_active(uint64_t now_ms) const noexcept {
    if (capturing_hotkey_.load(std::memory_order_acquire)) {
        return true;
    }
    return now_ms < capture_cooldown_until_ms_.load(std::memory_order_acquire);
}

void QuestOverlay::try_sync_external_config(const QuestHelperConfig& cfg) noexcept {
    try {
        if (has_pending_config_activity()) {
            return;
        }
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return;
        }
        cfg_ = cfg;
        HWND h = hwnd_.load(std::memory_order_acquire);
        if (h && visible_.load(std::memory_order_acquire)) {
            PostMessageW(h, kMsgRepaint, 0, 0);
        }
    } catch (...) {
    }
}

void QuestOverlay::try_publish_snapshot(QuestWorldSnapshot&& snapshot) noexcept {
    try {
        auto next_snap = std::make_shared<const QuestWorldSnapshot>(std::move(snapshot));
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return;
        }
        snapshot_ = std::move(next_snap);
        HWND h = hwnd_.load(std::memory_order_acquire);
        if (h && visible_.load(std::memory_order_acquire)) {
            PostMessageW(h, kMsgRepaint, 0, 0);
        }
    } catch (...) {
    }
}

void QuestOverlay::try_clear_for_unload() noexcept {
    try {
        auto empty_snap = std::make_shared<const QuestWorldSnapshot>();
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return;
        }
        snapshot_ = std::move(empty_snap);
        pending_pin_cmd_ = PinCommand{};
        pending_cleanup_cmd_ = CleanupRouteCommand{};
        pending_center_map_ = false;
        HWND h = hwnd_.load(std::memory_order_acquire);
        if (h && visible_.load(std::memory_order_acquire)) {
            PostMessageW(h, kMsgRepaint, 0, 0);
        }
    } catch (...) {
    }
}

void QuestOverlay::notify_world_map_open(bool is_open) noexcept {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h) {
        PostMessageW(h, kMsgWorldMapState, is_open ? 1u : 0u, 0);
    }
}

QuestHelperConfig QuestOverlay::copy_config() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_;
}

bool QuestOverlay::apply_external_config_change(const QuestHelperConfig& new_cfg, bool persist_to_disk) {
    try {
        QuestHelperConfig clamped = new_cfg;
        clamp_config(clamped);
        save_in_flight_.store(true, std::memory_order_release);
        FILETIME mtime{};
        if (persist_to_disk && !ini_path_.empty()) {
            if (save_config_file_atomic(ini_path_, clamped)) {
                get_file_mtime(ini_path_, mtime);
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cfg_ = clamped;
            if (mtime.dwLowDateTime != 0 || mtime.dwHighDateTime != 0) {
                last_saved_mtime_ = mtime;
            }
        }
        menu_config_version_.fetch_add(1, std::memory_order_acq_rel);
        save_in_flight_.store(false, std::memory_order_release);
        HWND h = hwnd_.load(std::memory_order_acquire);
        if (h) {
            PostMessageW(h, kMsgRepaint, 0, 0);
        }
        return true;
    } catch (...) {
        save_in_flight_.store(false, std::memory_order_release);
        return false;
    }
}

void QuestOverlay::request_refresh_from_external() noexcept {
    refresh_requested_.store(true, std::memory_order_release);
}

bool QuestOverlay::try_consume_center_map_request(float& out_x, float& out_y, float& out_z) noexcept {
    try {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock() || !pending_center_map_) {
            return false;
        }
        out_x = pending_center_x_;
        out_y = pending_center_y_;
        out_z = pending_center_z_;
        pending_center_map_ = false;
        return true;
    } catch (...) {
        return false;
    }
}

bool QuestOverlay::try_consume_config_update(QuestHelperConfig& out_cfg, FILETIME& out_saved_mtime) noexcept {
    try {
        const uint64_t ver = menu_config_version_.load(std::memory_order_acquire);
        if (ver == last_consumed_version_.load(std::memory_order_acquire)) {
            return false;
        }
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return false;
        }
        out_cfg = cfg_;
        out_saved_mtime = last_saved_mtime_;
        last_consumed_version_.store(ver, std::memory_order_release);
        return true;
    } catch (...) {
        return false;
    }
}

bool QuestOverlay::has_pending_config_activity() const noexcept {
    if (save_in_flight_.load(std::memory_order_acquire)) {
        return true;
    }
    return menu_config_version_.load(std::memory_order_acquire) !=
           last_consumed_version_.load(std::memory_order_acquire);
}

bool QuestOverlay::consume_refresh_request() noexcept {
    return refresh_requested_.exchange(false, std::memory_order_acq_rel);
}

bool QuestOverlay::try_consume_pin_command(PinCommand& out_cmd) noexcept {
    try {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock() || pending_pin_cmd_.type == PinCommand::Type::None) {
            return false;
        }
        out_cmd = std::move(pending_pin_cmd_);
        pending_pin_cmd_ = PinCommand{};
        return true;
    } catch (...) {
        return false;
    }
}

bool QuestOverlay::try_get_scan_focus(uint32_t& out_focus_mission_key, std::string& out_nearby_query) const noexcept {
    try {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return false;
        }
        out_focus_mission_key = focus_mission_key_;
        out_nearby_query = nearby_query_utf8_;
        return true;
    } catch (...) {
        return false;
    }
}

bool QuestOverlay::try_trigger_pin_selected_from_hotkey() noexcept {
    try {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return false;
        }
        const auto snap_ptr = snapshot_;
        if (!snap_ptr) {
            return false;
        }
        const QuestEntry* target = find_quest_by_key(*snap_ptr, focus_mission_key_);
        if (!target) {
            const auto ranked = filter_and_sort_quests(
                snap_ptr->quests, QuestCategory::All, cfg_.show_world_encounters, cfg_.show_challenges, "");
            for (size_t idx : ranked) {
                if (idx < snap_ptr->quests.size() && snap_ptr->quests[idx].best_coord.valid) {
                    target = &snap_ptr->quests[idx];
                    break;
                }
            }
        }
        if (!target || !target->best_coord.valid) {
            return false;
        }
        PinCommand cmd{};
        cmd.type = PinCommand::Type::SetPin;
        cmd.x = target->best_coord.x;
        cmd.y = target->best_coord.y;
        cmd.z = target->best_coord.z;
        cmd.icon_type = cfg_.pin_icon_type;
        cmd.color_index = cfg_.pin_color_index;
        cmd.is_trace_pin = cfg_.pin_use_trace_waypoint;
        cmd.replace_previous = cfg_.replace_previous_mod_pin;
        cmd.label = target->title;
        cmd.detail = target->description;
        pending_pin_cmd_ = std::move(cmd);
        return true;
    } catch (...) {
        return false;
    }
}

bool QuestOverlay::try_trigger_clear_pin_from_hotkey() noexcept {
    try {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            return false;
        }
        PinCommand cmd{};
        cmd.type = PinCommand::Type::ClearPin;
        pending_pin_cmd_ = std::move(cmd);
        return true;
    } catch (...) {
        return false;
    }
}

void QuestOverlay::queue_pin_command_from_ui(const PinCommand& cmd) {
    bool should_center = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_pin_cmd_ = cmd;
        should_center = (cmd.type == PinCommand::Type::SetPin) && world_map_open_ && cfg_.world_map_center_on_pin;
    }
    if (should_center) {
        queue_world_map_center_from_ui(cmd.x, cmd.y, cmd.z);
    }
}

void QuestOverlay::queue_world_map_center_from_ui(float x, float y, float z) {
    if (!is_coord_nonzero(x, y, z)) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_center_x_ = x;
    pending_center_y_ = y;
    pending_center_z_ = z;
    pending_center_map_ = true;
}

bool QuestOverlay::try_consume_cleanup_command(CleanupRouteCommand& out_cmd) noexcept {
    try {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock() || pending_cleanup_cmd_.type == CleanupRouteCommand::Type::None) {
            return false;
        }
        out_cmd = pending_cleanup_cmd_;
        pending_cleanup_cmd_ = CleanupRouteCommand{};
        return true;
    } catch (...) {
        return false;
    }
}

void QuestOverlay::queue_cleanup_command_from_ui(const CleanupRouteCommand& cmd) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_cleanup_cmd_ = cmd;
}

void QuestOverlay::set_search_focused(bool focused) noexcept {
    search_focused_ = focused;
    search_focused_atomic_.store(focused, std::memory_order_release);
}

DWORD WINAPI QuestOverlay::ui_thread_proc(LPVOID param) {
    auto* self = reinterpret_cast<QuestOverlay*>(param);
    if (self) {
        self->run_ui_loop();
    }
    return 0;
}

void QuestOverlay::run_ui_loop() {
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    static constexpr wchar_t kClassName[] = L"NaxQuestHelperOverlayClass";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    const bool class_registered = (RegisterClassExW(&wc) != 0);

    auto cleanup_resources = [&]() {
        renderer_.shutdown();
        if (class_registered) {
            UnregisterClassW(kClassName, hinst);
        }
    };

    uint8_t opacity = 242;
    uint16_t scale_pct = kDefaultUiScalePercent;
    UiLanguage init_lang = UiLanguage::English;
    bool init_acrylic = true;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        opacity = cfg_.overlay_opacity;
        scale_pct = cfg_.ui_scale_percent;
        init_lang = cfg_.language;
        init_acrylic = cfg_.use_acrylic_backdrop;
    }
    if (!renderer_.initialize()) {
        cleanup_resources();
        return;
    }
    renderer_.set_language(init_lang);
    applied_font_lang_ = init_lang;
    compute_scaled_window_size(nullptr, scale_pct, current_win_w_, current_win_h_);
    applied_scale_percent_ = scale_pct;
    applied_opacity_ = opacity;
    applied_acrylic_ = init_acrylic;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kClassName,
        L"Nax-QuestHelper",
        WS_POPUP | WS_THICKFRAME | WS_CAPTION,
        80, 80, current_win_w_, current_win_h_,
        nullptr, nullptr, hinst, this);

    if (!hwnd) {
        cleanup_resources();
        return;
    }

    renderer_.apply_dwm_backdrop(hwnd, init_acrylic, opacity);
    hwnd_.store(hwnd, std::memory_order_release);

    MSG msg{};
    while (!stop_requested_.load(std::memory_order_acquire) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(hwnd, kTimerRefreshId);
    KillTimer(hwnd, kTimerAnimId);
    anim_timer_active_ = false;
    visible_.store(false, std::memory_order_release);
    set_search_focused(false);
    capturing_hotkey_.store(false, std::memory_order_release);
    hwnd_.store(nullptr, std::memory_order_release);
    renderer_.discard_render_target();
    if (IsWindow(hwnd)) {
        DestroyWindow(hwnd);
    }
    cleanup_resources();
}

LRESULT CALLBACK QuestOverlay::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    QuestOverlay* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<QuestOverlay*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<QuestOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return self->handle_message(hwnd, msg, wp, lp);
}

bool QuestOverlay::is_current_position_on_screen() const noexcept {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (!h) return false;
    RECT rc{};
    if (!GetWindowRect(h, &rc)) return false;
    HMONITOR mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONULL);
    return mon != nullptr;
}

void QuestOverlay::compute_scaled_window_size(HWND hwnd, uint16_t scale_percent, int& out_w, int& out_h) const noexcept {
    const uint16_t clamped_pct = std::clamp(scale_percent, kMinUiScalePercent, kMaxUiScalePercent);
    const double req_scale = static_cast<double>(clamped_pct) / 100.0;
    int w = static_cast<int>(std::lround(static_cast<double>(kFullWinWidth) * req_scale));
    int h = static_cast<int>(std::lround(static_cast<double>(kWinHeight) * req_scale));

    RECT mon_rc{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
                        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (mon) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            mon_rc = mi.rcMonitor;
        }
    }
    const int max_w = std::max<int>(720, static_cast<int>(mon_rc.right - mon_rc.left) - 24);
    const int max_h = std::max<int>(422, static_cast<int>(mon_rc.bottom - mon_rc.top) - 24);
    if (w > max_w || h > max_h) {
        const double fit = std::min(static_cast<double>(max_w) / static_cast<double>(kFullWinWidth),
                                    static_cast<double>(max_h) / static_cast<double>(kWinHeight));
        w = std::max<int>(720, static_cast<int>(std::lround(static_cast<double>(kFullWinWidth) * fit)));
        h = std::max<int>(422, static_cast<int>(std::lround(static_cast<double>(kWinHeight) * fit)));
    }
    out_w = w;
    out_h = h;
}

void QuestOverlay::apply_visual_config_on_ui_thread(HWND hwnd, const QuestHelperConfig& cfg) noexcept {
    if (!hwnd) return;
    if (cfg.language != applied_font_lang_) {
        applied_font_lang_ = cfg.language;
        renderer_.set_language(cfg.language);
    }
    if (cfg.use_acrylic_backdrop != applied_acrylic_ || cfg.overlay_opacity != applied_opacity_) {
        applied_acrylic_ = cfg.use_acrylic_backdrop;
        applied_opacity_ = cfg.overlay_opacity;
        renderer_.apply_dwm_backdrop(hwnd, applied_acrylic_, applied_opacity_);
    }

    int new_w = current_win_w_;
    int new_h = current_win_h_;
    compute_scaled_window_size(hwnd, cfg.ui_scale_percent, new_w, new_h);
    if (docked_for_world_map_) {
        applied_scale_percent_ = cfg.ui_scale_percent;
        position_docked_sidebar(hwnd);
        return;
    }
    if (cfg.ui_scale_percent != applied_scale_percent_ || (!has_custom_size_ && (new_w != current_win_w_ || new_h != current_win_h_))) {
        has_custom_size_ = false;
        applied_scale_percent_ = cfg.ui_scale_percent;
        current_win_w_ = new_w;
        current_win_h_ = new_h;

        RECT old_rc{};
        if (GetWindowRect(hwnd, &old_rc)) {
            const int cx = (old_rc.left + old_rc.right) / 2;
            const int cy = (old_rc.top + old_rc.bottom) / 2;
            int new_x = cx - new_w / 2;
            int new_y = cy - new_h / 2;

            RECT mon_rc{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
            if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) {
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(mon, &mi)) {
                    mon_rc = mi.rcMonitor;
                }
            }
            const int max_x = std::max<int>(mon_rc.left + 8, mon_rc.right - new_w - 8);
            const int max_y = std::max<int>(mon_rc.top + 8, mon_rc.bottom - new_h - 8);
            new_x = std::clamp<int>(new_x, mon_rc.left + 8, max_x);
            new_y = std::clamp<int>(new_y, mon_rc.top + 8, max_y);
            SetWindowPos(hwnd, HWND_TOPMOST, new_x, new_y, new_w, new_h, SWP_NOACTIVATE);
        } else {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, new_w, new_h, SWP_NOMOVE | SWP_NOACTIVATE);
        }
    }
}

POINT QuestOverlay::client_to_logical(int px, int py) const noexcept {
    const int w = std::max(1, current_win_w_);
    const int h = std::max(1, current_win_h_);
    return POINT{
        (px * kFullWinWidth) / w,
        (py * kWinHeight) / h,
    };
}

void QuestOverlay::position_near_game_window() {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (!h) return;
    if (has_custom_position_ && is_current_position_on_screen()) {
        return;
    }
    HWND game = find_game_window();
    RECT target{};
    if (game && GetWindowRect(game, &target)) {
        const int x = static_cast<int>(target.left) + std::max<int>(12, static_cast<int>((target.right - target.left) - current_win_w_) / 2);
        const int y = static_cast<int>(target.top) + std::max<int>(12, static_cast<int>((target.bottom - target.top) - current_win_h_) / 2);
        SetWindowPos(h, HWND_TOPMOST, x, y, current_win_w_, current_win_h_, SWP_NOACTIVATE);
    } else {
        const int sx = GetSystemMetrics(SM_CXSCREEN);
        const int sy = GetSystemMetrics(SM_CYSCREEN);
        const int x = std::max<int>(8, (sx - current_win_w_) / 2);
        const int y = std::max<int>(8, (sy - current_win_h_) / 2);
        SetWindowPos(h, HWND_TOPMOST, x, y, current_win_w_, current_win_h_, SWP_NOACTIVATE);
    }
}

void QuestOverlay::position_docked_sidebar(HWND hwnd) {
    if (!hwnd) return;
    RECT target{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    HWND game = find_game_window();
    if (game && GetWindowRect(game, &target) && (target.right - target.left) >= 640) {
        // Use game window bounds so the sidebar docks cleanly on ultrawide and multi-monitor setups.
    } else if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            target = mi.rcWork;
        }
    }

    const int avail_w = std::max<int>(720, static_cast<int>(target.right - target.left));
    const int avail_h = std::max<int>(420, static_cast<int>(target.bottom - target.top));
    int scaled_w = kFullWinWidth;
    int scaled_h = kWinHeight;
    compute_scaled_window_size(hwnd, applied_scale_percent_, scaled_w, scaled_h);

    // Keep docked sidebar compact (at most 42% of game window width) so the center of the World Map stays clear.
    const int max_dock_w = std::max<int>(720, static_cast<int>(static_cast<double>(avail_w) * 0.42));
    int dock_w = std::min(scaled_w, max_dock_w);
    int dock_h = static_cast<int>(std::lround(static_cast<double>(dock_w) * (static_cast<double>(kWinHeight) / static_cast<double>(kFullWinWidth))));
    if (dock_h > avail_h - 48) {
        dock_h = avail_h - 48;
        dock_w = std::max<int>(720, static_cast<int>(std::lround(static_cast<double>(dock_h) * (static_cast<double>(kFullWinWidth) / static_cast<double>(kWinHeight)))));
    }

    const int x = static_cast<int>(target.right) - dock_w - 14;
    const int y = static_cast<int>(target.top) + std::max<int>(16, (avail_h - dock_h) / 2);
    current_win_w_ = dock_w;
    current_win_h_ = dock_h;
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, dock_w, dock_h, SWP_NOACTIVATE);
}

void QuestOverlay::handle_world_map_state_on_ui_thread(HWND hwnd, bool is_open) {
    if (!hwnd) return;
    const bool prev_open = world_map_open_;
    world_map_open_ = is_open;
    if (prev_open == is_open) {
        return;
    }

    QuestHelperConfig cfg_copy{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfg_copy = cfg_;
    }

    if (is_open) {
        if (cfg_copy.world_map_auto_dock) {
            const bool already_vis = visible_.load(std::memory_order_acquire);
            if (!already_vis) {
                auto_opened_for_world_map_ = true;
                docked_for_world_map_ = true;
                set_visible_on_ui_thread(true, true);
            } else {
                if (!docked_for_world_map_ && GetWindowRect(hwnd, &saved_floating_rc_)) {
                    has_saved_floating_rc_ = true;
                }
                docked_for_world_map_ = true;
                position_docked_sidebar(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (visible_.load(std::memory_order_acquire)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else {
        if (auto_opened_for_world_map_) {
            auto_opened_for_world_map_ = false;
            docked_for_world_map_ = false;
            if (visible_.load(std::memory_order_acquire)) {
                set_visible_on_ui_thread(false);
            }
        } else if (docked_for_world_map_) {
            docked_for_world_map_ = false;
            int restore_w = current_win_w_;
            int restore_h = current_win_h_;
            compute_scaled_window_size(hwnd, cfg_copy.ui_scale_percent, restore_w, restore_h);
            current_win_w_ = restore_w;
            current_win_h_ = restore_h;
            if (has_saved_floating_rc_) {
                SetWindowPos(hwnd, HWND_TOPMOST, saved_floating_rc_.left, saved_floating_rc_.top,
                    restore_w, restore_h, SWP_NOACTIVATE);
                has_saved_floating_rc_ = false;
            } else {
                position_near_game_window();
            }
            if (visible_.load(std::memory_order_acquire)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (visible_.load(std::memory_order_acquire)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
}

void QuestOverlay::set_visible_on_ui_thread(bool show, bool no_activate) {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (!h) return;

    if (show) {
        HWND fg = GetForegroundWindow();
        if (fg && fg != h) {
            return_hwnd_ = fg;
        }
        QuestHelperConfig cfg_copy{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cfg_copy = cfg_;
        }
        apply_visual_config_on_ui_thread(h, cfg_copy);
        renderer_.refresh_hdr_state(h);
        if (docked_for_world_map_) {
            position_docked_sidebar(h);
        } else {
            position_near_game_window();
        }
        ClipCursor(nullptr);
        visible_.store(true, std::memory_order_release);
        refresh_requested_.store(true, std::memory_order_release);
        SetTimer(h, kTimerRefreshId, 500, nullptr);
        if (no_activate) {
            ShowWindow(h, SW_SHOWNOACTIVATE);
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(h, SW_SHOW);
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetForegroundWindow(h);
            SetFocus(h);
        }
        InvalidateRect(h, nullptr, FALSE);
    } else {
        KillTimer(h, kTimerRefreshId);
        if (anim_timer_active_) {
            KillTimer(h, kTimerAnimId);
            anim_timer_active_ = false;
        }
        auto_opened_for_world_map_ = false;
        docked_for_world_map_ = false;
        hover_logical_ = POINT{-1, -1};
        cancel_hotkey_capture(h);
        set_search_focused(false);
        if (dragging_window_) {
            dragging_window_ = false;
            if (GetCapture() == h) {
                ReleaseCapture();
            }
        }
        visible_.store(false, std::memory_order_release);
        ShowWindow(h, SW_HIDE);
        if (return_hwnd_ && IsWindow(return_hwnd_) && return_hwnd_ != h) {
            SetForegroundWindow(return_hwnd_);
        }
    }
}

void QuestOverlay::cancel_hotkey_capture(HWND hwnd) {
    if (capturing_hotkey_idx_ >= 0) {
        capturing_hotkey_idx_ = -1;
        capture_cooldown_until_ms_.store(GetTickCount64() + kPostCaptureCooldownMs, std::memory_order_release);
        capturing_hotkey_.store(false, std::memory_order_release);
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void QuestOverlay::finish_hotkey_capture(HWND hwnd, uint32_t new_vk) {
    if (capturing_hotkey_idx_ < 0) return;
    if (capturing_hotkey_idx_ == 0 && new_vk == 0) {
        // Menu hotkey cannot be unbound.
        cancel_hotkey_capture(hwnd);
        return;
    }
    if (!is_safe_hotkey_vk(new_vk)) {
        return;
    }

    QuestHelperConfig updated{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        updated = cfg_;
    }

    // Reject binding an optional hotkey onto the menu hotkey without clobbering the target row.
    if (capturing_hotkey_idx_ > 0 && new_vk != 0 && new_vk == updated.hotkey_menu) {
        if (updated.audio_feedback) {
            nax::play_ui_sound_async(nax::UiSoundKind::ToggleOff);
        }
        cancel_hotkey_capture(hwnd);
        return;
    }

    // Move key cleanly if another optional hotkey already holds new_vk.
    if (new_vk != 0) {
        if (capturing_hotkey_idx_ != 1 && updated.hotkey_refresh == new_vk) updated.hotkey_refresh = 0;
        if (capturing_hotkey_idx_ != 2 && updated.hotkey_pin_best == new_vk) updated.hotkey_pin_best = 0;
        if (capturing_hotkey_idx_ != 3 && updated.hotkey_clear_pin == new_vk) updated.hotkey_clear_pin = 0;
    }

    switch (capturing_hotkey_idx_) {
        case 0: updated.hotkey_menu = new_vk; break;
        case 1: updated.hotkey_refresh = new_vk; break;
        case 2: updated.hotkey_pin_best = new_vk; break;
        case 3: updated.hotkey_clear_pin = new_vk; break;
        default: break;
    }
    clamp_config(updated);

    // Commit config and arm cooldown BEFORE clearing capturing_hotkey_ so the simulation thread
    // never observes an unguarded window where the newly captured key fires immediately.
    commit_config_change(updated, true);
    capture_cooldown_until_ms_.store(GetTickCount64() + kPostCaptureCooldownMs, std::memory_order_release);
    capturing_hotkey_idx_ = -1;
    capturing_hotkey_.store(false, std::memory_order_release);
    if (GetCapture() == hwnd) {
        ReleaseCapture();
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

void QuestOverlay::commit_config_change(const QuestHelperConfig& new_cfg, bool persist_to_disk) {
    QuestHelperConfig clamped = new_cfg;
    clamp_config(clamped);

    save_in_flight_.store(true, std::memory_order_release);
    FILETIME mtime{};
    if (persist_to_disk && !ini_path_.empty()) {
        if (save_config_file_atomic(ini_path_, clamped)) {
            get_file_mtime(ini_path_, mtime);
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfg_ = clamped;
        if (mtime.dwLowDateTime != 0 || mtime.dwHighDateTime != 0) {
            last_saved_mtime_ = mtime;
        }
    }
    menu_config_version_.fetch_add(1, std::memory_order_acq_rel);
    save_in_flight_.store(false, std::memory_order_release);

    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h) {
        apply_visual_config_on_ui_thread(h, clamped);
        InvalidateRect(h, nullptr, FALSE);
    }
}

void QuestOverlay::refresh_filtered_indices(const QuestHelperConfig& cfg_copy, const QuestWorldSnapshot& snap_copy) {
    if (cached_filter_snap_ptr_ == &snap_copy &&
        cached_filter_cat_ == category_filter_ &&
        cached_filter_sort_ == quest_sort_mode_ &&
        cached_filter_world_ == cfg_copy.show_world_encounters &&
        cached_filter_chall_ == cfg_copy.show_challenges &&
        cached_filter_search_ == quest_search_utf8_) {
        return;
    }
    cached_filter_snap_ptr_ = &snap_copy;
    cached_filter_cat_ = category_filter_;
    cached_filter_sort_ = quest_sort_mode_;
    cached_filter_world_ = cfg_copy.show_world_encounters;
    cached_filter_chall_ = cfg_copy.show_challenges;
    cached_filter_search_ = quest_search_utf8_;

    filtered_indices_ = filter_and_sort_quests(
        snap_copy.quests, category_filter_, cfg_copy.show_world_encounters, cfg_copy.show_challenges,
        quest_search_utf8_, quest_sort_mode_);

    bool sel_exists = false;
    for (size_t idx : filtered_indices_) {
        if (snap_copy.quests[idx].mission_key == selected_mission_key_) {
            sel_exists = true;
            break;
        }
    }
    if (!sel_exists) {
        selected_mission_key_ = filtered_indices_.empty() ? 0 : snap_copy.quests[filtered_indices_[0]].mission_key;
        detail_scroll_ = 0;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Preserve explicit "Scan All Resources" mode (focus_mission_key_ == 0) across Tab 0 visits;
        // only sync focus when a non-zero quest focus is already active.
        if (focus_mission_key_ != 0 && focus_mission_key_ != selected_mission_key_) {
            focus_mission_key_ = selected_mission_key_;
            refresh_requested_.store(true, std::memory_order_release);
        }
    }
}

LRESULT QuestOverlay::handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case kMsgToggle: {
            const bool next = !visible_.load(std::memory_order_acquire);
            if (!next) {
                auto_opened_for_world_map_ = false;
                docked_for_world_map_ = false;
            }
            set_visible_on_ui_thread(next);
            return 0;
        }
        case kMsgWorldMapState: {
            handle_world_map_state_on_ui_thread(hwnd, wp != 0);
            return 0;
        }
        case kMsgRepaint: {
            QuestHelperConfig cfg_copy{};
            {
                std::lock_guard<std::mutex> lock(mutex_);
                cfg_copy = cfg_;
            }
            apply_visual_config_on_ui_thread(hwnd, cfg_copy);
            if (visible_.load(std::memory_order_acquire)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerRefreshId && visible_.load(std::memory_order_acquire) && capturing_hotkey_idx_ >= 0) {
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == kTimerAnimId && visible_.load(std::memory_order_acquire)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_NCCALCSIZE:
            if (wp == TRUE) {
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            if (mmi) {
                mmi->ptMinTrackSize.x = 760;
                mmi->ptMinTrackSize.y = 460;
            }
            return 0;
        }
        case WM_NCHITTEST: {
            RECT wrc{};
            if (GetWindowRect(hwnd, &wrc)) {
                const int sx = static_cast<short>(LOWORD(lp));
                const int sy = static_cast<short>(HIWORD(lp));
                constexpr int kGrip = 7;
                const bool on_left = (sx >= wrc.left && sx < wrc.left + kGrip);
                const bool on_right = (sx <= wrc.right && sx > wrc.right - kGrip);
                const bool on_top = (sy >= wrc.top && sy < wrc.top + kGrip);
                const bool on_bottom = (sy <= wrc.bottom && sy > wrc.bottom - kGrip);
                if (on_top && on_left) return HTTOPLEFT;
                if (on_top && on_right) return HTTOPRIGHT;
                if (on_bottom && on_left) return HTBOTTOMLEFT;
                if (on_bottom && on_right) return HTBOTTOMRIGHT;
                if (on_left) return HTLEFT;
                if (on_right) return HTRIGHT;
                if (on_top) return HTTOP;
                if (on_bottom) return HTBOTTOM;
            }
            return HTCLIENT;
        }
        case WM_SIZE: {
            const int nw = static_cast<int>(LOWORD(lp));
            const int nh = static_cast<int>(HIWORD(lp));
            if (nw >= 320 && nh >= 240 && (nw != current_win_w_ || nh != current_win_h_)) {
                current_win_w_ = nw;
                current_win_h_ = nh;
                if (!docked_for_world_map_) {
                    has_custom_size_ = true;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint(hwnd);
            return 0;
        case WM_LBUTTONDOWN: {
            const int raw_x = static_cast<short>(LOWORD(lp));
            const int raw_y = static_cast<short>(HIWORD(lp));
            if (capturing_hotkey_idx_ >= 0) {
                cancel_hotkey_capture(hwnd);
                return 0;
            }
            // Hit-test interactive controls BEFORE starting header drag so header buttons (Clear Pin, Refresh, etc.)
            // always remain clickable regardless of layout width or UI scale.
            const POINT pt = client_to_logical(raw_x, raw_y);
            for (auto it = hit_rects_.rbegin(); it != hit_rects_.rend(); ++it) {
                if (PtInRect(&it->rc, pt)) {
                    if (it->kind == kHitScrollbar) {
                        dragging_scrollbar_id_ = it->arg1;
                        SetCapture(hwnd);
                        apply_scrollbar_y(hwnd, it->arg1, pt.y);
                        return 0;
                    }
                    handle_click(hwnd, pt.x, pt.y);
                    return 0;
                }
            }
            set_search_focused(false);
            if (pt.y < kHeaderHeight) {
                dragging_window_ = true;
                RECT rc{};
                GetWindowRect(hwnd, &rc);
                POINT spt{raw_x, raw_y};
                ClientToScreen(hwnd, &spt);
                drag_offset_.x = spt.x - rc.left;
                drag_offset_.y = spt.y - rc.top;
                SetCapture(hwnd);
                return 0;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_RBUTTONDOWN:
            if (capturing_hotkey_idx_ >= 0) {
                cancel_hotkey_capture(hwnd);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_MOUSEMOVE: {
            const int raw_x = static_cast<short>(LOWORD(lp));
            const int raw_y = static_cast<short>(HIWORD(lp));
            if (dragging_scrollbar_id_ >= 0) {
                const POINT pt = client_to_logical(raw_x, raw_y);
                apply_scrollbar_y(hwnd, dragging_scrollbar_id_, pt.y);
                return 0;
            }
            if (dragging_window_) {
                POINT pt{raw_x, raw_y};
                ClientToScreen(hwnd, &pt);
                if (docked_for_world_map_) {
                    docked_for_world_map_ = false;
                    auto_opened_for_world_map_ = false;
                    has_saved_floating_rc_ = false;
                    int restore_w = current_win_w_;
                    int restore_h = current_win_h_;
                    compute_scaled_window_size(hwnd, applied_scale_percent_, restore_w, restore_h);
                    current_win_w_ = restore_w;
                    current_win_h_ = restore_h;
                    SetWindowPos(hwnd, HWND_TOPMOST, pt.x - drag_offset_.x, pt.y - drag_offset_.y,
                        restore_w, restore_h, SWP_NOACTIVATE);
                } else {
                    SetWindowPos(hwnd, HWND_TOPMOST, pt.x - drag_offset_.x, pt.y - drag_offset_.y,
                        0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                }
                has_custom_position_ = true;
                return 0;
            }
            if (!tracking_mouse_leave_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) {
                    tracking_mouse_leave_ = true;
                }
            }
            const POINT prev_hover = hover_logical_;
            hover_logical_ = client_to_logical(raw_x, raw_y);
            // Repaint only when the hovered interactive hit rect changes to avoid idle GPU work.
            int prev_idx = -1;
            int cur_idx = -1;
            for (int i = static_cast<int>(hit_rects_.size()) - 1; i >= 0; --i) {
                if (prev_idx < 0 && PtInRect(&hit_rects_[static_cast<size_t>(i)].rc, prev_hover)) prev_idx = i;
                if (cur_idx < 0 && PtInRect(&hit_rects_[static_cast<size_t>(i)].rc, hover_logical_)) cur_idx = i;
                if (prev_idx >= 0 && cur_idx >= 0) break;
            }
            if (prev_idx != cur_idx) {
                const uint64_t now_ms = GetTickCount64();
                if (now_ms >= last_hover_paint_ms_ + 28u) {
                    last_hover_paint_ms_ = now_ms;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_mouse_leave_ = false;
            if (hover_logical_.x >= 0 || hover_logical_.y >= 0) {
                hover_logical_ = POINT{-1, -1};
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (dragging_scrollbar_id_ >= 0) {
                dragging_scrollbar_id_ = -1;
                if (GetCapture() == hwnd) {
                    ReleaseCapture();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (dragging_window_) {
                dragging_window_ = false;
                if (GetCapture() == hwnd) {
                    ReleaseCapture();
                }
            }
            return 0;
        case WM_CAPTURECHANGED:
            dragging_window_ = false;
            dragging_scrollbar_id_ = -1;
            if (capturing_hotkey_idx_ >= 0) {
                capturing_hotkey_idx_ = -1;
                capture_cooldown_until_ms_.store(GetTickCount64() + kPostCaptureCooldownMs, std::memory_order_release);
                capturing_hotkey_.store(false, std::memory_order_release);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_CANCELMODE:
        case WM_KILLFOCUS:
            if (dragging_window_ || dragging_scrollbar_id_ >= 0) {
                dragging_window_ = false;
                dragging_scrollbar_id_ = -1;
                if (GetCapture() == hwnd) {
                    ReleaseCapture();
                }
            }
            cancel_hotkey_capture(hwnd);
            if (msg == WM_KILLFOCUS && search_focused_) {
                set_search_focused(false);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MBUTTONDOWN:
            if (capturing_hotkey_idx_ >= 0) {
                finish_hotkey_capture(hwnd, nax::hk::make_chord(VK_MBUTTON, nax::hk::current_sync_modifiers()));
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_XBUTTONDOWN:
            if (capturing_hotkey_idx_ >= 0) {
                const WORD btn = HIWORD(wp);
                finish_hotkey_capture(
                    hwnd,
                    nax::hk::make_chord((btn == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2, nax::hk::current_sync_modifiers()));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_MOUSEWHEEL: {
            POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            ScreenToClient(hwnd, &pt);
            const POINT lpt = client_to_logical(pt.x, pt.y);
            handle_mouse_wheel(hwnd, lpt.x, lpt.y, GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        case WM_KEYDOWN:
            handle_keydown(hwnd, wp, lp);
            return 0;
        case WM_SYSKEYDOWN:
            // Capture Alt+<key> combos (such as Alt+F6) and bare F10 while rebinding without triggering system menu/beep.
            if (capturing_hotkey_idx_ >= 0) {
                if ((lp & (1LL << 30)) == 0) {
                    handle_keydown(hwnd, wp, lp);
                }
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (capturing_hotkey_idx_ >= 0 && nax::hk::is_modifier_vk(static_cast<uint32_t>(wp))) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CHAR:
            handle_char(hwnd, static_cast<wchar_t>(wp));
            return 0;
        case WM_CLOSE:
            if (stop_requested_.load(std::memory_order_acquire)) {
                PostQuitMessage(0);
            } else {
                set_visible_on_ui_thread(false);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void QuestOverlay::handle_mouse_wheel(HWND hwnd, int x, int /*y*/, int delta) {
    const int step = (delta > 0) ? -1 : 1;
    if (active_tab_ == 0) {
        if (x < kNavRailWidth + kLeftPaneWidth + kPad) {
            list_scroll_ = std::max(0, list_scroll_ + step * 2);
        } else {
            detail_scroll_ = std::clamp(detail_scroll_ + step * 36, 0, std::max(0, last_max_detail_scroll_));
        }
    } else if (active_tab_ == 1) {
        memory_scroll_ = std::max(0, memory_scroll_ + step * 3);
    } else if (active_tab_ == 2) {
        bounty_scroll_ = std::max(0, bounty_scroll_ + step * 3);
    } else if (active_tab_ == 3) {
        teleporter_scroll_ = std::max(0, teleporter_scroll_ + step * 3);
    } else if (active_tab_ == 4) {
        nearby_scroll_ = std::max(0, nearby_scroll_ + step * 2);
    } else if (active_tab_ == 5) {
        dash_poi_scroll_ = std::max(0, dash_poi_scroll_ + step * 3);
    } else if (active_tab_ == 6) {
        puzzle_scroll_ = std::max(0, puzzle_scroll_ + step * 3);
    } else if (active_tab_ == 7) {
        if (vendor_search_utf8_.empty() && x < 395) {
            vendor_dir_scroll_ = std::max(0, vendor_dir_scroll_ + step * 3);
        } else {
            vendor_scroll_ = std::max(0, vendor_scroll_ + step * 3);
        }
    } else if (active_tab_ == 9) {
        if (x < kNavRailWidth + 340 + kPad) {
            mount_scroll_ = std::max(0, mount_scroll_ + step * 2);
        } else {
            mount_detail_scroll_ = std::clamp(mount_detail_scroll_ + step * 36, 0, std::max(0, last_max_mount_detail_scroll_));
        }
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

void QuestOverlay::apply_scrollbar_y(HWND hwnd, int scroll_id, int logical_y) {
    for (const auto& sb : scrollbars_) {
        if (sb.id != scroll_id || sb.max_scroll <= 0) {
            continue;
        }
        const int span = std::max<int>(1, static_cast<int>(sb.track_rc.bottom - sb.track_rc.top));
        const float ratio = std::clamp(
            static_cast<float>(logical_y - sb.track_rc.top) / static_cast<float>(span), 0.0f, 1.0f);
        const int val = std::clamp(static_cast<int>(std::lround(ratio * static_cast<float>(sb.max_scroll))), 0, sb.max_scroll);
        switch (scroll_id) {
            case 0: list_scroll_ = val; break;
            case 1: detail_scroll_ = val; break;
            case 2: memory_scroll_ = val; break;
            case 3: bounty_scroll_ = val; break;
            case 4: teleporter_scroll_ = val; break;
            case 5: nearby_scroll_ = val; break;
            case 6: dash_poi_scroll_ = val; break;
            case 7: puzzle_scroll_ = val; break;
            case 8: vendor_dir_scroll_ = val; break;
            case 9: vendor_scroll_ = val; break;
            case 10: mount_scroll_ = val; break;
            default: break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }
}

void QuestOverlay::handle_keydown(HWND hwnd, WPARAM wp, LPARAM lp) {
    const bool is_repeat = (lp & (1LL << 30)) != 0;
    const uint32_t vk = static_cast<uint32_t>(wp);

    if (capturing_hotkey_idx_ >= 0) {
        if (is_repeat) return;
        if (nax::hk::is_modifier_vk(vk)) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (vk == VK_ESCAPE) {
            cancel_hotkey_capture(hwnd);
            return;
        }
        const uint32_t mods = nax::hk::current_sync_modifiers();
        if (mods == 0u && (vk == VK_DELETE || vk == VK_BACK)) {
            finish_hotkey_capture(hwnd, 0);
            return;
        }
        finish_hotkey_capture(hwnd, nax::hk::make_chord(vk, mods));
        return;
    }

    if (vk == VK_ESCAPE) {
        if (search_focused_) {
            set_search_focused(false);
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        set_visible_on_ui_thread(false);
        return;
    }

    if (search_focused_) {
        std::string& target_str =
            (active_tab_ == 1) ? memory_search_utf8_ :
            (active_tab_ == 2) ? bounty_search_utf8_ :
            (active_tab_ == 3) ? teleporter_search_utf8_ :
            (active_tab_ == 4) ? nearby_search_utf8_ :
            (active_tab_ == 5) ? dash_search_utf8_ :
            (active_tab_ == 6) ? puzzle_search_utf8_ :
            (active_tab_ == 7) ? vendor_search_utf8_ :
            (active_tab_ == 9) ? mount_search_utf8_ : quest_search_utf8_;
        if (vk == VK_BACK && !target_str.empty()) {
            // Trim trailing UTF-8 codepoint.
            while (!target_str.empty() && (static_cast<unsigned char>(target_str.back()) & 0xC0) == 0x80) {
                target_str.pop_back();
            }
            if (!target_str.empty()) {
                target_str.pop_back();
            }
            if (active_tab_ == 4) {
                std::lock_guard<std::mutex> lock(mutex_);
                nearby_query_utf8_ = nearby_search_utf8_;
                refresh_requested_.store(true, std::memory_order_release);
            } else if (active_tab_ == 1) {
                memory_scroll_ = 0;
            } else if (active_tab_ == 2) {
                bounty_scroll_ = 0;
            } else if (active_tab_ == 3) {
                teleporter_scroll_ = 0;
            } else if (active_tab_ == 5) {
                dash_poi_scroll_ = 0;
            } else if (active_tab_ == 6) {
                puzzle_scroll_ = 0;
            } else if (active_tab_ == 7) {
                vendor_scroll_ = 0;
            } else if (active_tab_ == 9) {
                mount_scroll_ = 0;
            } else {
                list_scroll_ = 0;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (vk == VK_RETURN) {
            set_search_focused(false);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return;
    }
    // Note: ToggleMenu hotkey is owned exclusively by the simulation thread to avoid double-toggle races.
}

void QuestOverlay::handle_char(HWND hwnd, wchar_t ch) {
    if (!search_focused_ || capturing_hotkey_idx_ >= 0) {
        return;
    }
    if (ch < 32 || ch == 127) {
        return;
    }
    std::string& target_str =
        (active_tab_ == 1) ? memory_search_utf8_ :
        (active_tab_ == 2) ? bounty_search_utf8_ :
        (active_tab_ == 3) ? teleporter_search_utf8_ :
        (active_tab_ == 4) ? nearby_search_utf8_ :
        (active_tab_ == 5) ? dash_search_utf8_ :
        (active_tab_ == 6) ? puzzle_search_utf8_ :
        (active_tab_ == 7) ? vendor_search_utf8_ :
        (active_tab_ == 9) ? mount_search_utf8_ : quest_search_utf8_;
    if (target_str.size() >= 96) {
        return;
    }
    char utf8[8]{};
    const int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, utf8, sizeof(utf8), nullptr, nullptr);
    if (n > 0) {
        target_str.append(utf8, static_cast<size_t>(n));
        if (active_tab_ == 4) {
            std::lock_guard<std::mutex> lock(mutex_);
            nearby_query_utf8_ = nearby_search_utf8_;
            refresh_requested_.store(true, std::memory_order_release);
            nearby_scroll_ = 0;
        } else if (active_tab_ == 1) {
            memory_scroll_ = 0;
        } else if (active_tab_ == 2) {
            bounty_scroll_ = 0;
        } else if (active_tab_ == 3) {
            teleporter_scroll_ = 0;
        } else if (active_tab_ == 5) {
            dash_poi_scroll_ = 0;
        } else if (active_tab_ == 6) {
            puzzle_scroll_ = 0;
        } else if (active_tab_ == 7) {
            vendor_scroll_ = 0;
        } else if (active_tab_ == 9) {
            mount_scroll_ = 0;
        } else {
            list_scroll_ = 0;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void QuestOverlay::handle_click(HWND hwnd, int x, int y) {
    set_search_focused(false);
    POINT pt{x, y};

    QuestHelperConfig cfg_copy{};
    std::shared_ptr<const QuestWorldSnapshot> snap_ptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfg_copy = cfg_;
        snap_ptr = snapshot_;
    }
    static const QuestWorldSnapshot kEmptySnap{};
    const QuestWorldSnapshot& snap_copy = snap_ptr ? *snap_ptr : kEmptySnap;

    for (auto it = hit_rects_.rbegin(); it != hit_rects_.rend(); ++it) {
        if (!PtInRect(&it->rc, pt)) {
            continue;
        }
        switch (it->kind) {
            case kHitClose:
                set_visible_on_ui_thread(false);
                return;
            case kHitLang:
                if (cfg_copy.language == UiLanguage::English) {
                    cfg_copy.language = UiLanguage::German;
                } else if (cfg_copy.language == UiLanguage::German) {
                    cfg_copy.language = UiLanguage::Chinese;
                } else {
                    cfg_copy.language = UiLanguage::English;
                }
                commit_config_change(cfg_copy, true);
                return;
            case kHitRefresh:
                refresh_requested_.store(true, std::memory_order_release);
                if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ActionSweep);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitClearPin: {
                PinCommand cmd{};
                cmd.type = PinCommand::Type::ClearPin;
                queue_pin_command_from_ui(cmd);
                if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOff);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitTab:
                active_tab_ = it->arg1;
                if ((active_tab_ >= 1 && active_tab_ <= 7) || active_tab_ == 9) {
                    refresh_requested_.store(true, std::memory_order_release);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitCategory:
                category_filter_ = static_cast<QuestCategory>(it->arg1);
                list_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSearchBox:
                set_search_focused(true);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSearchClear:
                if (active_tab_ == 4) {
                    nearby_search_utf8_.clear();
                    std::lock_guard<std::mutex> lock(mutex_);
                    focus_mission_key_ = 0;
                    nearby_query_utf8_.clear();
                    refresh_requested_.store(true, std::memory_order_release);
                    nearby_scroll_ = 0;
                } else if (active_tab_ == 1) {
                    memory_search_utf8_.clear();
                    memory_scroll_ = 0;
                } else if (active_tab_ == 2) {
                    bounty_search_utf8_.clear();
                    bounty_scroll_ = 0;
                } else if (active_tab_ == 3) {
                    teleporter_search_utf8_.clear();
                    teleporter_scroll_ = 0;
                } else if (active_tab_ == 5) {
                    dash_search_utf8_.clear();
                    dash_poi_scroll_ = 0;
                } else if (active_tab_ == 6) {
                    puzzle_search_utf8_.clear();
                    puzzle_scroll_ = 0;
                } else if (active_tab_ == 7) {
                    vendor_search_utf8_.clear();
                    vendor_scroll_ = 0;
                } else if (active_tab_ == 9) {
                    mount_search_utf8_.clear();
                    mount_scroll_ = 0;
                } else {
                    quest_search_utf8_.clear();
                    list_scroll_ = 0;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSelectQuest: {
                if (const QuestEntry* q = find_quest_by_key(snap_copy, it->key1)) {
                    selected_mission_key_ = q->mission_key;
                    detail_scroll_ = 0;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        focus_mission_key_ = selected_mission_key_;
                        nearby_query_utf8_.clear();
                    }
                    nearby_search_utf8_.clear();
                    refresh_requested_.store(true, std::memory_order_release);
                    if (world_map_open_ && cfg_copy.world_map_center_on_pin && q->best_coord.valid) {
                        queue_world_map_center_from_ui(q->best_coord.x, q->best_coord.y, q->best_coord.z);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitPinStep: {
                if (const QuestEntry* q = find_quest_by_key(snap_copy, it->key1)) {
                    const QuestStepInfo* st = nullptr;
                    for (const auto& cand : q->steps) {
                        if (cand.mission_key == it->key2) {
                            st = &cand;
                            break;
                        }
                    }
                    if (!st && it->arg1 >= 0 && static_cast<size_t>(it->arg1) < q->steps.size()) {
                        st = &q->steps[static_cast<size_t>(it->arg1)];
                    }
                    if (st && st->coord.valid) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = st->coord.x;
                        cmd.y = st->coord.y;
                        cmd.z = st->coord.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = q->title + " - " + st->objective_text;
                        cmd.detail = q->description;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitPinBest: {
                if (const QuestEntry* q = find_quest_by_key(snap_copy, it->key1)) {
                    if (q->best_coord.valid) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = q->best_coord.x;
                        cmd.y = q->best_coord.y;
                        cmd.z = q->best_coord.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = q->title;
                        for (const auto& step : q->steps) {
                            if (step.status == StepStatus::Active && !step.objective_text.empty()) {
                                cmd.detail = step.objective_text;
                                break;
                            }
                        }
                        if (cmd.detail.empty()) {
                            cmd.detail = q->description;
                        }
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitFindNearby: {
                active_tab_ = 4;
                nearby_scroll_ = 0;
                nearby_search_utf8_.clear();
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    nearby_query_utf8_.clear();
                    focus_mission_key_ = selected_mission_key_;
                }
                refresh_requested_.store(true, std::memory_order_release);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitPinNearby: {
                const NearbyResourceMatch* found = nullptr;
                for (const auto& m : snap_copy.nearby_matches) {
                    if (m.actor_key == it->key1) {
                        found = &m;
                        break;
                    }
                }
                if (found) {
                    PinCommand cmd{};
                    cmd.type = PinCommand::Type::SetPin;
                    cmd.x = found->x;
                    cmd.y = found->y;
                    cmd.z = found->z;
                    cmd.icon_type = cfg_copy.pin_icon_type;
                    cmd.color_index = cfg_copy.pin_color_index;
                    cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                    cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                    cmd.label = found->matched_for + ": " + found->display_name;
                    cmd.detail = found->matched_for;
                    queue_pin_command_from_ui(cmd);
                    if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitNearbyAll: {
                nearby_search_utf8_.clear();
                nearby_scroll_ = 0;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    focus_mission_key_ = 0;
                    nearby_query_utf8_.clear();
                }
                refresh_requested_.store(true, std::memory_order_release);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitToggleSetting: {
                switch (it->arg1) {
                    case 0: cfg_copy.pin_use_trace_waypoint = !cfg_copy.pin_use_trace_waypoint; break;
                    case 1: cfg_copy.replace_previous_mod_pin = !cfg_copy.replace_previous_mod_pin; break;
                    case 2: cfg_copy.show_challenges = !cfg_copy.show_challenges; break;
                    case 3: cfg_copy.show_completed_steps = !cfg_copy.show_completed_steps; break;
                    case 4: cfg_copy.audio_feedback = !cfg_copy.audio_feedback; break;
                    case 5: cfg_copy.show_world_encounters = !cfg_copy.show_world_encounters; break;
                    case 6: cfg_copy.hide_learned_memories_on_map = !cfg_copy.hide_learned_memories_on_map; break;
                    case 7: cfg_copy.reveal_teleporters_on_map = !cfg_copy.reveal_teleporters_on_map; break;
                    case 8: cfg_copy.show_minimap_icons_on_world_map = !cfg_copy.show_minimap_icons_on_world_map; break;
                    case 9: cfg_copy.show_quests_on_map = !cfg_copy.show_quests_on_map; break;
                    case 10: cfg_copy.map_show_not_started_quests = !cfg_copy.map_show_not_started_quests; break;
                    case 11: cfg_copy.map_show_in_progress_quests = !cfg_copy.map_show_in_progress_quests; break;
                    case 12: cfg_copy.map_show_completed_quests = !cfg_copy.map_show_completed_quests; break;
                    case 13: cfg_copy.map_quests_nearby_only = !cfg_copy.map_quests_nearby_only; break;
                    case 14: cfg_copy.map_show_challenge_quests = !cfg_copy.map_show_challenge_quests; break;
                    case 15: cfg_copy.keep_carried_actor_on_teleport = !cfg_copy.keep_carried_actor_on_teleport; break;
                    case 16: cfg_copy.reveal_unknown_merchants_on_map = !cfg_copy.reveal_unknown_merchants_on_map; break;
                    case 17: cfg_copy.use_acrylic_backdrop = !cfg_copy.use_acrylic_backdrop; break;
                    case 18: cfg_copy.world_map_auto_dock = !cfg_copy.world_map_auto_dock; break;
                    case 19: cfg_copy.world_map_center_on_pin = !cfg_copy.world_map_center_on_pin; break;
                    default: break;
                }
                commit_config_change(cfg_copy, true);
                return;
            }
            case kHitDockToggle: {
                if (docked_for_world_map_) {
                    docked_for_world_map_ = false;
                    auto_opened_for_world_map_ = false;
                    int restore_w = current_win_w_;
                    int restore_h = current_win_h_;
                    compute_scaled_window_size(hwnd, cfg_copy.ui_scale_percent, restore_w, restore_h);
                    current_win_w_ = restore_w;
                    current_win_h_ = restore_h;
                    if (has_saved_floating_rc_) {
                        SetWindowPos(hwnd, HWND_TOPMOST, saved_floating_rc_.left, saved_floating_rc_.top,
                            restore_w, restore_h, SWP_NOACTIVATE);
                        has_saved_floating_rc_ = false;
                    } else {
                        position_near_game_window();
                    }
                } else {
                    if (GetWindowRect(hwnd, &saved_floating_rc_)) {
                        has_saved_floating_rc_ = true;
                    }
                    docked_for_world_map_ = true;
                    position_docked_sidebar(hwnd);
                }
                if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitRadiusPreset: {
                static constexpr float kPresets[5] = {100.0f, 200.0f, 300.0f, 500.0f, 1000.0f};
                if (it->arg1 >= 0 && it->arg1 < 5) {
                    cfg_copy.resource_scan_radius_meters = kPresets[it->arg1];
                    commit_config_change(cfg_copy, true);
                    refresh_requested_.store(true, std::memory_order_release);
                }
                return;
            }
            case kHitColorPreset: {
                if (it->arg1 >= 0 && it->arg1 <= kMaxPinColorIndex) {
                    cfg_copy.pin_color_index = static_cast<uint8_t>(it->arg1);
                    commit_config_change(cfg_copy, true);
                }
                return;
            }
            case kHitUiScalePreset: {
                static constexpr uint16_t kScalePresets[6] = {100, 115, 125, 150, 175, 200};
                if (it->arg1 >= 0 && it->arg1 < 6) {
                    cfg_copy.ui_scale_percent = kScalePresets[it->arg1];
                    commit_config_change(cfg_copy, true);
                }
                return;
            }
            case kHitSortMode: {
                if (quest_sort_mode_ == QuestSortMode::Distance) {
                    quest_sort_mode_ = QuestSortMode::Name;
                } else if (quest_sort_mode_ == QuestSortMode::Name) {
                    quest_sort_mode_ = QuestSortMode::Recent;
                } else {
                    quest_sort_mode_ = QuestSortMode::Distance;
                }
                list_scroll_ = 0;
                if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitHotkeyRow: {
                capturing_hotkey_idx_ = it->arg1;
                capturing_hotkey_.store(true, std::memory_order_release);
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitMemoryRegion:
                memory_region_filter_ = static_cast<WorldRegion>(it->arg1);
                memory_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitMemoryToggleLearned:
                memory_show_learned_ = !memory_show_learned_;
                memory_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSelectMemory:
                selected_memory_key_ = it->key1;
                if (world_map_open_ && cfg_copy.world_map_center_on_pin) {
                    if (const MemoryFragmentEntry* m = find_memory_by_key(snap_copy, it->key1)) {
                        queue_world_map_center_from_ui(m->x, m->y, m->z);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitPinMemory: {
                if (const MemoryFragmentEntry* m = find_memory_by_key(snap_copy, it->key1)) {
                    PinCommand cmd{};
                    cmd.type = PinCommand::Type::SetPin;
                    cmd.x = m->x;
                    cmd.y = m->y;
                    cmd.z = m->z;
                    cmd.icon_type = cfg_copy.pin_icon_type;
                    cmd.color_index = cfg_copy.pin_color_index;
                    cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                    cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                    cmd.label = "Memory: " + m->title;
                    cmd.detail = m->description;
                    queue_pin_command_from_ui(cmd);
                    if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitBountyRegion:
                bounty_region_filter_ = static_cast<WorldRegion>(it->arg1);
                bounty_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitBountyToggleCompleted:
                bounty_show_completed_ = !bounty_show_completed_;
                bounty_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSelectBounty:
                selected_bounty_key_ = it->key1;
                if (world_map_open_ && cfg_copy.world_map_center_on_pin) {
                    if (const BountyEntry* b = find_bounty_by_key(snap_copy, it->key1)) {
                        if (b->outlaw_coord.valid) {
                            queue_world_map_center_from_ui(b->outlaw_coord.x, b->outlaw_coord.y, b->outlaw_coord.z);
                        }
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitPinBountyOutlaw: {
                if (const BountyEntry* b = find_bounty_by_key(snap_copy, it->key1)) {
                    if (b->outlaw_coord.valid) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = b->outlaw_coord.x;
                        cmd.y = b->outlaw_coord.y;
                        cmd.z = b->outlaw_coord.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = b->title;
                        cmd.detail = b->description;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitPinBountyTurnin: {
                if (const BountyEntry* b = find_bounty_by_key(snap_copy, it->key1)) {
                    if (b->turnin_coord.valid) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = b->turnin_coord.x;
                        cmd.y = b->turnin_coord.y;
                        cmd.z = b->turnin_coord.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = b->title + " (Turn-in)";
                        cmd.detail = b->region_title;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitTeleporterRegion:
                teleporter_region_filter_ = static_cast<WorldRegion>(it->arg1);
                teleporter_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitTeleporterToggleUnlocked:
                teleporter_show_unlocked_ = !teleporter_show_unlocked_;
                teleporter_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSelectTeleporter:
                selected_teleporter_key_ = it->key1;
                if (world_map_open_ && cfg_copy.world_map_center_on_pin) {
                    if (const TeleporterEntry* tp = find_teleporter_by_key(snap_copy, it->key1)) {
                        queue_world_map_center_from_ui(tp->x, tp->y, tp->z);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitPinTeleporter: {
                if (const TeleporterEntry* tp = find_teleporter_by_key(snap_copy, it->key1)) {
                    PinCommand cmd{};
                    cmd.type = PinCommand::Type::SetPin;
                    cmd.x = tp->x;
                    cmd.y = tp->y;
                    cmd.z = tp->z;
                    cmd.icon_type = cfg_copy.pin_icon_type;
                    cmd.color_index = cfg_copy.pin_color_index;
                    cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                    cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                    cmd.label = "Nexus: " + tp->title;
                    cmd.detail = teleporter_unlock_hint(*tp, cfg_copy.language);
                    queue_pin_command_from_ui(cmd);
                    if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitDashRegion: {
                dash_region_filter_ = static_cast<WorldRegion>(it->arg1);
                dash_poi_scroll_ = 0;
                if (snap_copy.cleanup_route.active) {
                    CleanupRouteCommand ccmd{};
                    ccmd.type = CleanupRouteCommand::Type::UpdateFilter;
                    ccmd.region = dash_region_filter_;
                    ccmd.category_mask = dash_cleanup_mask_;
                    queue_cleanup_command_from_ui(ccmd);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitDashPoiKind:
                dash_poi_kind_filter_ = static_cast<CompletionPoiKind>(it->arg1);
                dash_poi_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitDashToggleCompleted:
                dash_show_completed_ = !dash_show_completed_;
                dash_poi_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitDashPinPoi: {
                for (const auto& p : snap_copy.completion_pois) {
                    if (p.unique_id == it->key1 && p.has_coord) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = p.x;
                        cmd.y = p.y;
                        cmd.z = p.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = p.title;
                        cmd.detail = !p.description.empty() ? p.description : p.subtitle;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                        break;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitCleanupToggleMask: {
                const uint32_t bit = static_cast<uint32_t>(it->arg1);
                const uint32_t next = dash_cleanup_mask_ ^ bit;
                if (next != 0u) {
                    dash_cleanup_mask_ = next;
                    dash_poi_scroll_ = 0;
                    if (snap_copy.cleanup_route.active) {
                        CleanupRouteCommand ccmd{};
                        ccmd.type = CleanupRouteCommand::Type::UpdateFilter;
                        ccmd.region = dash_region_filter_;
                        ccmd.category_mask = dash_cleanup_mask_;
                        queue_cleanup_command_from_ui(ccmd);
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitCleanupStartStop: {
                CleanupRouteCommand ccmd{};
                ccmd.type = snap_copy.cleanup_route.active
                    ? CleanupRouteCommand::Type::Stop
                    : CleanupRouteCommand::Type::Start;
                ccmd.region = dash_region_filter_;
                ccmd.category_mask = dash_cleanup_mask_;
                queue_cleanup_command_from_ui(ccmd);
                if (cfg_copy.audio_feedback) {
                    nax::play_ui_sound_async(snap_copy.cleanup_route.active
                        ? nax::UiSoundKind::ToggleOff : nax::UiSoundKind::ToggleOn);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitCleanupSkip: {
                if (snap_copy.cleanup_route.active) {
                    CleanupRouteCommand ccmd{};
                    ccmd.type = CleanupRouteCommand::Type::SkipCurrent;
                    ccmd.region = dash_region_filter_;
                    ccmd.category_mask = dash_cleanup_mask_;
                    queue_cleanup_command_from_ui(ccmd);
                    if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ActionSweep);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitVendorRegion:
                vendor_region_filter_ = static_cast<WorldRegion>(it->arg1);
                vendor_dir_scroll_ = 0;
                vendor_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitVendorToggleBuyable:
                vendor_buyable_only_ = !vendor_buyable_only_;
                vendor_dir_scroll_ = 0;
                vendor_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitVendorSelectNpc:
                selected_vendor_npc_ = it->key1;
                vendor_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitVendorCategory:
                vendor_category_filter_ = static_cast<VendorItemCategory>(it->arg1);
                vendor_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitVendorPinNpc: {
                for (const auto& v : snap_copy.vendor_offers) {
                    if (v.npc_sched_idx == it->key1 && v.has_coord) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = v.x;
                        cmd.y = v.y;
                        cmd.z = v.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = v.merchant_name;
                        cmd.detail = !v.merchant_role.empty() ? v.merchant_role : v.unlock_hint;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                        break;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitDashMode:
                dash_sub_mode_ = std::clamp(it->arg1, 0, 1);
                dash_poi_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitDashPuzzleCat:
                dash_puzzle_cat_ = static_cast<PuzzleGuideCategory>(it->arg1);
                puzzle_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitPuzzleRegion:
                puzzle_region_filter_ = static_cast<WorldRegion>(it->arg1);
                puzzle_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitPuzzleToggleCompleted:
                puzzle_show_completed_ = !puzzle_show_completed_;
                puzzle_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitDashPinPuzzle: {
                const size_t pidx = static_cast<size_t>(it->arg1);
                if (pidx < cached_puzzle_items_.size() && cached_puzzle_items_[pidx].has_coord) {
                    const auto& p = cached_puzzle_items_[pidx];
                    PinCommand cmd{};
                    cmd.type = PinCommand::Type::SetPin;
                    cmd.x = p.x;
                    cmd.y = p.y;
                    cmd.z = p.z;
                    cmd.icon_type = cfg_copy.pin_icon_type;
                    cmd.color_index = cfg_copy.pin_color_index;
                    cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                    cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                    cmd.label = p.title;
                    cmd.detail = p.solution_text;
                    queue_pin_command_from_ui(cmd);
                    if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitDashPinGuide: {
                const size_t gidx = static_cast<size_t>(it->arg1);
                if (gidx < cached_guide_items_.size() && cached_guide_items_[gidx].has_coord) {
                    const auto& g = cached_guide_items_[gidx];
                    PinCommand cmd{};
                    cmd.type = PinCommand::Type::SetPin;
                    cmd.x = g.x;
                    cmd.y = g.y;
                    cmd.z = g.z;
                    cmd.icon_type = cfg_copy.pin_icon_type;
                    cmd.color_index = cfg_copy.pin_color_index;
                    cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                    cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                    cmd.label = g.title;
                    cmd.detail = g.unlock_explanation;
                    queue_pin_command_from_ui(cmd);
                    if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitVendorPin: {
                for (const auto& v : snap_copy.vendor_offers) {
                    if (v.npc_sched_idx == it->key1 && v.item_idx == static_cast<uint16_t>(it->key2) && v.has_coord) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = v.x;
                        cmd.y = v.y;
                        cmd.z = v.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = v.merchant_name + ": " + v.item_name;
                        cmd.detail = !v.unlock_hint.empty() ? v.unlock_hint : v.merchant_role;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                        break;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            case kHitMountCategory:
                mount_cat_filter_ = static_cast<MountGuideCategory>(it->arg1);
                mount_scroll_ = 0;
                mount_detail_scroll_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitSelectMount:
                selected_mount_id_ = it->key1;
                mount_detail_scroll_ = 0;
                if (world_map_open_ && cfg_copy.world_map_center_on_pin) {
                    for (const auto& m : cached_mount_items_) {
                        if (m.id == it->key1 && m.has_coord) {
                            queue_world_map_center_from_ui(m.x, m.y, m.z);
                            break;
                        }
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            case kHitPinMount: {
                for (const auto& m : cached_mount_items_) {
                    if (m.id == it->key1 && m.has_coord) {
                        PinCommand cmd{};
                        cmd.type = PinCommand::Type::SetPin;
                        cmd.x = m.x;
                        cmd.y = m.y;
                        cmd.z = m.z;
                        cmd.icon_type = cfg_copy.pin_icon_type;
                        cmd.color_index = cfg_copy.pin_color_index;
                        cmd.is_trace_pin = cfg_copy.pin_use_trace_waypoint;
                        cmd.replace_previous = cfg_copy.replace_previous_mod_pin;
                        cmd.label = m.name;
                        cmd.detail = !m.steps.empty() ? m.steps[0] : m.summary;
                        queue_pin_command_from_ui(cmd);
                        if (cfg_copy.audio_feedback) nax::play_ui_sound_async(nax::UiSoundKind::ToggleOn);
                        break;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            default:
                break;
        }
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

void QuestOverlay::paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC paint_dc = BeginPaint(hwnd, &ps);

    // Acquire config and snapshot once so filtered_indices_ and rendered rows always match the same snapshot.
    QuestHelperConfig cfg_copy{};
    std::shared_ptr<const QuestWorldSnapshot> snap_ptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfg_copy = cfg_;
        snap_ptr = snapshot_;
    }

    if (!renderer_.begin_frame(hwnd, paint_dc, kFullWinWidth, kWinHeight, cfg_copy.overlay_opacity)) {
        EndPaint(hwnd, &ps);
        return;
    }
    FluentRenderer& hdc = renderer_;

    hit_rects_.clear();
    scrollbars_.clear();
    struct PendingScrollbar {
        RECT track_rc{};
        int scroll_pos = 0;
        int max_scroll = 0;
        int visible_span = 1;
        int scroll_id = -1;
    };
    std::vector<PendingScrollbar> pending_scrollbars;
    int content_ox = 0;
    auto is_hovered = [&](const RECT& rc) -> bool {
        if (hover_logical_.x < 0) return false;
        POINT adj{hover_logical_.x - content_ox, hover_logical_.y};
        return PtInRect(&rc, adj) != FALSE;
    };
    auto add_hit = [&](const RECT& rc, int kind, int arg1 = 0, uint32_t key1 = 0, uint32_t key2 = 0) {
        RECT abs_rc{rc.left + content_ox, rc.top, rc.right + content_ox, rc.bottom};
        hit_rects_.push_back(HitRect{abs_rc, kind, arg1, key1, key2});
    };
    auto draw_scrollbar = [&](RECT track_rc, int scroll_pos, int max_scroll, int visible_span, int scroll_id) {
        if (max_scroll <= 0 || track_rc.bottom - track_rc.top < 28) {
            return;
        }
        RECT abs_track{track_rc.left + content_ox, track_rc.top, track_rc.right + content_ox, track_rc.bottom};
        pending_scrollbars.push_back(PendingScrollbar{abs_track, scroll_pos, max_scroll, visible_span, scroll_id});
    };

    static const QuestWorldSnapshot kEmptySnap{};
    const QuestWorldSnapshot& snap_copy = snap_ptr ? *snap_ptr : kEmptySnap;
    const UiLanguage lang = cfg_copy.language;
    auto tr = [&](const wchar_t* en, const wchar_t* ger, const wchar_t* zh) -> std::wstring {
        switch (lang) {
            case UiLanguage::German:  return ger;
            case UiLanguage::Chinese: return zh;
            case UiLanguage::English:
            default:                  return en;
        }
    };
    auto tr_u8 = [&](const char* en, const char* ger, const char* zh) -> const char* {
        switch (lang) {
            case UiLanguage::German:  return ger;
            case UiLanguage::Chinese: return zh;
            case UiLanguage::English:
            default:                  return en;
        }
    };

    // =========================================================================
    // 1. Left Fluent NavigationView Rail (x = 0 .. kNavRailWidth)
    // =========================================================================
    renderer_.draw_nav_rail_bg(kNavRailWidth, kWinHeight);
    renderer_.draw_accent_pill(14.0f, 12.0f, 3.0f, 26.0f, kColAccent, 0.95f);
    draw_text_line(hdc, font_bold_, RECT{24, 10, kNavRailWidth - 8, 28}, L"Nax-QuestHelper", kColText);
    draw_text_line(hdc, font_small_, RECT{24, 26, kNavRailWidth - 8, 42}, kQuestHelperVersionW, kColGold);
    renderer_.draw_line(12.0f, static_cast<float>(kHeaderHeight), static_cast<float>(kNavRailWidth - 12),
                        static_cast<float>(kHeaderHeight), RGB(255, 255, 255), 0.08f, 1.0f);

    const uint32_t mem_remaining = (snap_copy.memory_fragments.size() >= snap_copy.memory_learned_count)
        ? static_cast<uint32_t>(snap_copy.memory_fragments.size() - snap_copy.memory_learned_count)
        : 0u;
    const uint32_t bty_remaining = (snap_copy.bounties.size() >= snap_copy.bounty_completed_count)
        ? static_cast<uint32_t>(snap_copy.bounties.size() - snap_copy.bounty_completed_count)
        : 0u;
    const uint32_t tp_remaining = (snap_copy.teleporters.size() >= snap_copy.teleporter_unlocked_count)
        ? static_cast<uint32_t>(snap_copy.teleporters.size() - snap_copy.teleporter_unlocked_count)
        : 0u;

    const std::wstring nav_labels[10] = {
        tr(L"Quests", L"Quests", L"任务"),
        tr(L"Memories", L"Erinner.", L"记忆"),
        tr(L"Bounties", L"Kopfgeld", L"悬赏"),
        tr(L"Teleporters", L"Teleporter", L"传送点"),
        tr(L"Nearby", L"In Naehe", L"附近"),
        snap_copy.cleanup_route.active ? tr(L"Completion*", L"Fortschr.*", L"完成度*") : tr(L"Completion", L"Fortschritt", L"完成度"),
        tr(L"Puzzles & Abyss", L"Raetsel & Abyss", L"谜题与深渊"),
        tr(L"Vendors", L"Haendler", L"商人"),
        tr(L"Settings", L"Optionen", L"设置"),
        tr(L"Mounts", L"Reittiere", L"坐骑指南"),
    };
    const std::wstring page_titles[10] = {
        tr(L"Quests & Objectives", L"Quests & Ziele", L"任务与目标"),
        tr(L"Visione Memory Fragments", L"Visione-Erinnerungsfragmente", L"视觉记忆碎片"),
        tr(L"Regional Bounties", L"Regionale Kopfgelder", L"地区悬赏"),
        tr(L"Abyss Nexus Teleporters", L"Abyss-Nexus-Teleporter", L"深渊枢纽传送点"),
        tr(L"Nearby Loot, Crops & NPCs", L"Beute, Ressourcen & NPCs", L"附近战利品与资源"),
        tr(L"100% Completion & Route", L"100% Fortschritt & Route", L"100% 完成度与路线"),
        tr(L"Puzzles & Abyss Guide", L"Raetsel- & Abyss-Guide", L"谜题与深渊指南"),
        tr(L"Nearby Vendors & Items", L"Haendler & Sortiment", L"附近商人与商品"),
        tr(L"Settings & Hotkeys", L"Einstellungen & Tasten", L"设置与快捷键"),
        tr(L"Mounts & ELI5 Unlock Guide", L"Reittiere & Freischalt-Guide", L"坐骑解锁保姆级指南"),
    };
    const std::wstring nav_badges[10] = {
        L"",
        snap_copy.memory_fragments_ready ? std::to_wstring(mem_remaining) : L"",
        snap_copy.bounties_ready ? std::to_wstring(bty_remaining) : L"",
        snap_copy.teleporters_ready ? std::to_wstring(tp_remaining) : L"",
        L"",
        snap_copy.cleanup_route.active ? L"ON" : L"",
        L"",
        L"",
        L"",
        L"14",
    };

    const int nav_order[10] = {0, 1, 2, 3, 4, 5, 6, 7, 9, 8};
    const int nav_top = kHeaderHeight + 10;
    const int nav_item_h = 34;
    const int nav_gap = 3;
    float target_ind_y = static_cast<float>(nav_top + 7);
    for (int pos = 0; pos < 10; ++pos) {
        const int i = nav_order[pos];
        const int y0 = nav_top + pos * (nav_item_h + nav_gap);
        RECT nrc{10, y0, kNavRailWidth - 10, y0 + nav_item_h};
        const bool sel = (active_tab_ == i);
        const bool hov = is_hovered(nrc);
        if (sel) {
            target_ind_y = static_cast<float>(y0) + 7.0f;
            draw_round_box(hdc, nrc, RGB(36, 48, 68), RGB(92, 162, 232), 6, hov);
        } else if (hov) {
            draw_round_box(hdc, nrc, RGB(34, 39, 52), RGB(52, 58, 74), 6, true);
        }
        const COLORREF icol = (i == 5 && snap_copy.cleanup_route.active)
            ? kColGreen
            : (sel ? kColBlue : (hov ? kColText : kColMuted));
        renderer_.draw_nav_icon(static_cast<NavIconKind>(i), static_cast<float>(nrc.left + 18),
                                static_cast<float>(y0 + nav_item_h / 2), icol, sel);

        const int text_right = nav_badges[i].empty() ? (nrc.right - 8) : (nrc.right - 40);
        const COLORREF tcol = (i == 5 && snap_copy.cleanup_route.active) ? kColGreen : (sel ? kColText : kColMuted);
        draw_text_line(hdc, sel ? font_bold_ : font_body_, RECT{nrc.left + 34, y0, text_right, y0 + nav_item_h},
            nav_labels[i], tcol);

        if (!nav_badges[i].empty()) {
            RECT brc{nrc.right - 36, y0 + 8, nrc.right - 6, y0 + nav_item_h - 8};
            const bool is_on = (i == 5 && snap_copy.cleanup_route.active);
            draw_round_box(hdc, brc, is_on ? kColToggleOnBg : RGB(24, 28, 38),
                           is_on ? kColToggleOnBd : RGB(52, 58, 74), 8);
            draw_text_line(hdc, font_small_, brc, nav_badges[i], is_on ? kColGreen : kColGold, DT_CENTER);
        }
        add_hit(nrc, kHitTab, i);
    }

    // Smooth 60fps animated Fluent vertical left indicator pill on the NavigationView rail
    if (!nav_indicator_init_) {
        nav_indicator_y_ = target_ind_y;
        nav_indicator_init_ = true;
    } else {
        const float dy = target_ind_y - nav_indicator_y_;
        if (std::fabs(dy) > 0.6f) {
            nav_indicator_y_ += dy * 0.32f;
            if (!anim_timer_active_) {
                SetTimer(hwnd, kTimerAnimId, 16, nullptr);
                anim_timer_active_ = true;
            }
        } else {
            nav_indicator_y_ = target_ind_y;
            if (anim_timer_active_) {
                KillTimer(hwnd, kTimerAnimId);
                anim_timer_active_ = false;
            }
        }
    }
    renderer_.draw_accent_pill(12.0f, nav_indicator_y_, 3.2f, 20.0f, kColBlue, 0.98f);

    // Bottom live status card inside the Navigation Rail
    RECT rail_stat{10, kWinHeight - 104, kNavRailWidth - 10, kWinHeight - 12};
    draw_round_box(hdc, rail_stat, kColCard, kColBorder, 7);
    draw_text_line(hdc, font_small_, RECT{rail_stat.left + 8, rail_stat.top + 6, rail_stat.right - 8, rail_stat.top + 22},
        snap_copy.world_ready ? tr(L"PLAYER POS", L"POSITION", L"玩家坐标") : tr(L"STATUS", L"STATUS", L"状态"),
        kColDim);
    std::wstring coord_short = snap_copy.world_ready
        ? utf8_to_wide(format_coords(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z))
        : tr(L"Waiting...", L"Warte...", L"等待中...");
    draw_text_line(hdc, font_small_, RECT{rail_stat.left + 8, rail_stat.top + 22, rail_stat.right - 8, rail_stat.top + 40},
        coord_short, snap_copy.world_ready ? kColText : kColGold);
    if (snap_copy.active_pin.has_mod_pin) {
        renderer_.draw_line(static_cast<float>(rail_stat.left + 8), static_cast<float>(rail_stat.top + 45),
                            static_cast<float>(rail_stat.right - 8), static_cast<float>(rail_stat.top + 45),
                            RGB(255, 255, 255), 0.08f, 1.0f);
        draw_text_line(hdc, font_small_, RECT{rail_stat.left + 8, rail_stat.top + 48, rail_stat.right - 8, rail_stat.top + 64},
            tr(L"ACTIVE PIN", L"AKTIVER PIN", L"当前标记"), kColGold);
        draw_text_line(hdc, font_small_, RECT{rail_stat.left + 8, rail_stat.top + 64, rail_stat.right - 8, rail_stat.bottom - 6},
            utf8_to_wide(snap_copy.active_pin.label), kColText);
    } else {
        std::wstring mode_lbl = renderer_.is_acrylic_active() ? L"Fluent Acrylic" : L"Fluent Layered";
        if (renderer_.is_hdr_display()) {
            mode_lbl += L" (HDR)";
        }
        draw_text_line(hdc, font_small_, RECT{rail_stat.left + 8, rail_stat.top + 52, rail_stat.right - 8, rail_stat.bottom - 8},
            mode_lbl, kColDim);
    }

    // =========================================================================
    // 2. Top Page Header Bar (x = kNavRailWidth .. kFullWinWidth, y = 0 .. kHeaderHeight)
    // =========================================================================
    const int page_idx = std::clamp(active_tab_, 0, 9);
    draw_text_line(hdc, font_title_, RECT{kNavRailWidth + kPad, 6, kFullWinWidth - 380, kHeaderHeight},
        page_titles[page_idx], kColText);
    renderer_.draw_line(static_cast<float>(kNavRailWidth + kPad), static_cast<float>(kHeaderHeight),
                        static_cast<float>(kFullWinWidth - kPad), static_cast<float>(kHeaderHeight),
                        RGB(255, 255, 255), 0.08f, 1.0f);

    // Header buttons: Close (Windows 11 red hover), Language, Refresh, Clear Pin, Map Dock
    RECT rc_close{kFullWinWidth - 42, 10, kFullWinWidth - 12, 38};
    const bool close_hov = is_hovered(rc_close);
    draw_round_box(hdc, rc_close, close_hov ? kColBtnDanger : kColBtn, close_hov ? RGB(220, 76, 84) : kColBorder, 6, close_hov);
    draw_text_line(hdc, font_bold_, rc_close, L"\x00D7", kColText, DT_CENTER);
    add_hit(rc_close, kHitClose);

    RECT rc_lang{kFullWinWidth - 96, 10, kFullWinWidth - 50, 38};
    draw_round_box(hdc, rc_lang, kColBtn, kColBorder, 6, is_hovered(rc_lang));
    draw_text_line(hdc, font_bold_, rc_lang, tr(L"EN", L"DE", L"中文"), kColGold, DT_CENTER);
    add_hit(rc_lang, kHitLang);

    RECT rc_ref{kFullWinWidth - 188, 10, kFullWinWidth - 104, 38};
    draw_round_box(hdc, rc_ref, kColBtn, kColBorder, 6, is_hovered(rc_ref));
    draw_text_line(hdc, font_small_, rc_ref, tr(L"Refresh", L"Aktualis.", L"刷新"), kColText, DT_CENTER);
    add_hit(rc_ref, kHitRefresh);

    int next_hdr_right = kFullWinWidth - 196;
    if (snap_copy.active_pin.has_mod_pin) {
        RECT rc_clr{next_hdr_right - 98, 10, next_hdr_right, 38};
        draw_round_box(hdc, rc_clr, kColBtnDanger, RGB(204, 72, 72), 6, is_hovered(rc_clr));
        draw_text_line(hdc, font_small_, rc_clr, tr(L"Clear Pin", L"Pin entfernen", L"清除标记"), kColText, DT_CENTER);
        add_hit(rc_clr, kHitClearPin);
        next_hdr_right = rc_clr.left - 8;
    }

    // =========================================================================
    // 3. Content Area (translated by +kNavRailWidth so all 9 tabs use 0..kWinWidth)
    // =========================================================================
    content_ox = kNavRailWidth;
    renderer_.set_offset(static_cast<float>(kNavRailWidth), 0.0f);
    const int body_y = kHeaderHeight + 10;
    const int body_h = kWinHeight - body_y - kPad;

    if (active_tab_ == 0) {
        refresh_filtered_indices(cfg_copy, snap_copy);

        // Filter rows on top of left pane:
        // Row 1: Active, Available (unlocked not-started), Done (completed), World (world triggers)
        // Row 2: Main, Faction, Side
        const int left_x = kPad;
        const QuestCategory row1_vals[4] = {
            QuestCategory::All, QuestCategory::Available, QuestCategory::Completed, QuestCategory::World
        };
        const wchar_t* row1_en[4] = {
            cfg_copy.show_world_encounters ? L"All" : L"Active", L"Available", L"Done", L"World"
        };
        const wchar_t* row1_de[4] = {
            cfg_copy.show_world_encounters ? L"Alle" : L"Aktiv", L"Offen", L"Erledigt", L"Welt"
        };
        const wchar_t* row1_zh[4] = {
            cfg_copy.show_world_encounters ? L"全部" : L"进行中", L"可接", L"已完成", L"世界"
        };
        int cx = left_x;
        for (int c = 0; c < 4; ++c) {
            const int cw = 82;
            RECT crc{cx, body_y, cx + cw, body_y + 22};
            const bool sel = (category_filter_ == row1_vals[c]);
            draw_round_box(hdc, crc, sel ? kColBtnAccent : kColPanel, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, crc, tr(row1_en[c], row1_de[c], row1_zh[c]), sel ? kColText : kColMuted, DT_CENTER);
            add_hit(crc, kHitCategory, static_cast<int>(row1_vals[c]));
            cx += cw + 5;
        }

        const QuestCategory row2_vals[3] = {
            QuestCategory::Main, QuestCategory::Faction, QuestCategory::Side
        };
        const wchar_t* row2_en[3] = {L"Main", L"Faction", L"Side"};
        const wchar_t* row2_de[3] = {L"Haupt", L"Fraktion", L"Neben"};
        const wchar_t* row2_zh[3] = {L"主线", L"阵营", L"支线"};
        const int row2_w[3] = {74, 84, 72};
        cx = left_x;
        for (int c = 0; c < 3; ++c) {
            const int cw = row2_w[c];
            RECT crc{cx, body_y + 26, cx + cw, body_y + 48};
            const bool sel = (category_filter_ == row2_vals[c]);
            draw_round_box(hdc, crc, sel ? kColBtnAccent : kColPanel, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, crc, tr(row2_en[c], row2_de[c], row2_zh[c]), sel ? kColText : kColMuted, DT_CENTER);
            add_hit(crc, kHitCategory, static_cast<int>(row2_vals[c]));
            cx += cw + 5;
        }
        // Sort cycle pill (Dist / Name / Recent) aligned cleanly on Row 2
        {
            RECT src_rc{cx, body_y + 26, left_x + kLeftPaneWidth, body_y + 48};
            std::wstring sort_lbl;
            if (quest_sort_mode_ == QuestSortMode::Distance) {
                sort_lbl = tr(L"Sort: Dist", L"Sort: Entf.", L"排序: 距离");
            } else if (quest_sort_mode_ == QuestSortMode::Name) {
                sort_lbl = tr(L"Sort: Name", L"Sort: Name", L"排序: 名称");
            } else {
                sort_lbl = tr(L"Sort: Recent", L"Sort: Neu", L"排序: 最新");
            }
            draw_round_box(hdc, src_rc, kColBtn, kColGold, 4);
            draw_text_line(hdc, font_small_, src_rc, sort_lbl, kColGold, DT_CENTER);
            add_hit(src_rc, kHitSortMode);
        }

        // Search input box
        const int search_y = body_y + 54;
        RECT s_rc{left_x, search_y, left_x + kLeftPaneWidth - 28, search_y + 26};
        draw_round_box(hdc, s_rc, kColInputBg, search_focused_ ? kColGold : kColBorder, 4);
        std::wstring s_txt = quest_search_utf8_.empty()
            ? tr(L"Search quests or items...", L"Quests oder Gegenstaende suchen...", L"搜索任务或物品...")
            : utf8_to_wide(quest_search_utf8_) + (search_focused_ ? L"|" : L"");
        draw_text_line(hdc, font_small_, RECT{s_rc.left + 8, s_rc.top, s_rc.right - 6, s_rc.bottom},
            s_txt, quest_search_utf8_.empty() ? kColDim : kColText);
        add_hit(s_rc, kHitSearchBox);

        RECT sc_rc{s_rc.right + 4, search_y, left_x + kLeftPaneWidth, search_y + 26};
        draw_round_box(hdc, sc_rc, kColBtn, kColBorder, 4);
        draw_text_line(hdc, font_small_, sc_rc, L"x", kColMuted, DT_CENTER);
        add_hit(sc_rc, kHitSearchClear);

        // Quest List Pane
        const int list_y = search_y + 32;
        const int list_h = body_y + body_h - list_y;
        RECT list_panel{left_x, list_y, left_x + kLeftPaneWidth, list_y + list_h};
        draw_round_box(hdc, list_panel, kColPanel, kColBorder, 6);

        const int item_h = 54;
        const int visible_rows = std::max(1, (list_h - 10) / item_h);
        const int max_scroll = std::max(0, static_cast<int>(filtered_indices_.size()) - visible_rows);
        list_scroll_ = std::clamp(list_scroll_, 0, max_scroll);
        draw_scrollbar(RECT{list_panel.right - 9, list_panel.top + 4, list_panel.right - 2, list_panel.bottom - 4},
            list_scroll_, max_scroll, visible_rows, 0);

        if (filtered_indices_.empty()) {
            draw_text_line(hdc, font_body_, list_panel,
                snap_copy.world_ready ? tr(L"No matching active quests.", L"Keine passenden aktiven Quests.", L"没有匹配的进行中任务。")
                                      : tr(L"Load into the world to inspect quests.", L"Welt laden, um Quests anzuzeigen.", L"进入游戏世界后查看任务。"),
                kColMuted, DT_CENTER);
        } else {
            for (int r = 0; r < visible_rows; ++r) {
                const size_t fi = static_cast<size_t>(list_scroll_ + r);
                if (fi >= filtered_indices_.size()) break;
                const size_t qidx = filtered_indices_[fi];
                if (qidx >= snap_copy.quests.size()) break;
                const auto& q = snap_copy.quests[qidx];
                const bool sel = (q.mission_key == selected_mission_key_);
                RECT row_rc{left_x + 6, list_y + 6 + r * item_h, left_x + kLeftPaneWidth - 6, list_y + 6 + r * item_h + item_h - 4};
                draw_round_box(hdc, row_rc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 5);
                add_hit(row_rc, kHitSelectQuest, 0, q.mission_key);

                draw_text_line(hdc, font_bold_, RECT{row_rc.left + 8, row_rc.top + 4, row_rc.right - 108, row_rc.top + 24},
                    utf8_to_wide(q.title), kColText);

                // Distance + compass + elevation badge (prefix '~' for approximate LandmarkFallback coords)
                if (q.best_coord.valid && q.distance_m >= 0.0f) {
                    const bool is_exact = is_exact_coord_source(q.best_coord.source);
                    const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                        ? format_elevation_delta(snap_copy.player_y, q.best_coord.y)
                        : std::string{};
                    std::wstring dtxt = utf8_to_wide((is_exact ? "" : "~") + format_distance(q.distance_m) + " " + q.compass_dir + elev);
                    const COLORREF dcol = !is_exact ? kColMuted : (q.best_coord_is_upcoming ? kColBlue : kColGold);
                    draw_text_line(hdc, font_small_, RECT{row_rc.right - 106, row_rc.top + 4, row_rc.right - 8, row_rc.top + 24},
                        dtxt, dcol, DT_RIGHT);
                }

                // Current active step text
                std::wstring sub_txt;
                if (q.active_step_index >= 0 && static_cast<size_t>(q.active_step_index) < q.steps.size()) {
                    sub_txt = utf8_to_wide(q.steps[static_cast<size_t>(q.active_step_index)].objective_text);
                } else if (!q.steps.empty()) {
                    sub_txt = utf8_to_wide(q.steps[0].objective_text);
                }
                draw_text_line(hdc, font_small_, RECT{row_rc.left + 8, row_rc.top + 25, row_rc.right - 8, row_rc.bottom - 4},
                    sub_txt, kColMuted);
            }
        }

        // Right Detail Pane
        const int right_x = left_x + kLeftPaneWidth + 12;
        const int right_w = kWinWidth - right_x - kPad;
        const int action_bar_h = 42;
        RECT det_panel{right_x, body_y, right_x + right_w, body_y + body_h - action_bar_h - 8};
        draw_round_box(hdc, det_panel, kColPanel, kColBorder, 6);

        const QuestEntry* sel_q = find_quest_by_key(snap_copy, selected_mission_key_);

        if (!sel_q) {
            draw_text_line(hdc, font_body_, det_panel,
                tr(L"Select a quest on the left to inspect all steps and objective locations.",
                   L"Links eine Quest waehlen, um alle Schritte und Zielorte zu sehen.",
                   L"在左侧选择一个任务以查看完整步骤和目标位置。"),
                kColMuted, DT_CENTER);
        } else {
            RECT det_clip{det_panel.left + 2, det_panel.top + 2, det_panel.right - 2, det_panel.bottom - 2};
            renderer_.push_clip(det_clip);

            int y = det_panel.top + 12 - detail_scroll_;
            const int inner_l = det_panel.left + 14;
            const int inner_r = det_panel.right - 14;

            draw_text_line(hdc, font_title_, RECT{inner_l, y, inner_r, y + 26}, utf8_to_wide(sel_q->title), kColText);
            y += 26;

            if (!sel_q->parent_quest_title.empty()) {
                draw_text_line(hdc, font_small_, RECT{inner_l, y, inner_r, y + 18},
                    utf8_to_wide(sel_q->parent_quest_title), kColGold);
                y += 20;
            }

            if (!sel_q->description.empty()) {
                const int dh = draw_text_wrapped(hdc, font_body_, RECT{inner_l, y, inner_r, y + 80},
                    utf8_to_wide(sel_q->description), kColMuted);
                y += dh + 10;
            }

            // Section header: Objective Steps
            draw_text_line(hdc, font_section_, RECT{inner_l, y, inner_r, y + 22},
                tr(L"Objective Steps (Full Chain)", L"Quest-Schritte (Vollstaendige Kette)", L"任务步骤（完整流程）"), kColText);
            y += 26;

            for (size_t s = 0; s < sel_q->steps.size(); ++s) {
                const auto& st = sel_q->steps[s];
                if (!cfg_copy.show_completed_steps && st.status == StepStatus::Completed) {
                    continue;
                }

                // Estimate card height
                int card_h = 46;
                if (!st.required_items.empty()) {
                    card_h += static_cast<int>(st.required_items.size()) * 42;
                }

                RECT card{inner_l, y, inner_r, y + card_h};
                const COLORREF cfill = (st.status == StepStatus::Active) ? kColCardSel : kColCard;
                const COLORREF cbrd = (st.status == StepStatus::Active) ? kColBorderAcc : kColBorder;
                draw_round_box(hdc, card, cfill, cbrd, 5);

                const std::wstring badge = (st.status == StepStatus::Active)
                    ? tr(L"[NOW]", L"[AKTIV]", L"[当前]")
                    : (st.status == StepStatus::Completed ? tr(L"[DONE]", L"[FERTIG]", L"[完成]") : tr(L"[NEXT]", L"[NAECH.]", L"[后续]"));
                const COLORREF badge_col = (st.status == StepStatus::Active)
                    ? kColGold
                    : (st.status == StepStatus::Completed ? kColGreen : kColBlue);

                std::wstring line1 = badge + L" " + std::to_wstring(s + 1) + L". " + utf8_to_wide(st.objective_text);
                const int pin_btn_w = st.coord.valid ? 74 : 0;
                draw_text_line(hdc, font_bold_, RECT{card.left + 10, card.top + 5, card.right - pin_btn_w - 14, card.top + 24},
                    line1, (st.status == StepStatus::Completed) ? kColMuted : kColText);

                if (st.coord.valid) {
                    const bool has_ppos = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z);
                    std::string sub_info;
                    if (has_ppos) {
                        const float dist = horizontal_distance(snap_copy.player_x, snap_copy.player_z, st.coord.x, st.coord.z);
                        const char* dir = bearing_to_compass(compute_bearing_deg(snap_copy.player_x, snap_copy.player_z, st.coord.x, st.coord.z));
                        const std::string elev = format_elevation_delta(snap_copy.player_y, st.coord.y);
                        sub_info = format_distance(dist) + " " + dir + elev + "  " + format_coords(st.coord.x, st.coord.y, st.coord.z);
                    } else {
                        sub_info = format_coords(st.coord.x, st.coord.y, st.coord.z);
                    }
                    if (st.coord.radius_m > 1.0f) {
                        char rbuf[32];
                        std::snprintf(rbuf, sizeof(rbuf), "  (r=%.0fm)", st.coord.radius_m);
                        sub_info += rbuf;
                    }
                    if (!st.coord.stage_name.empty()) {
                        sub_info += "  [" + st.coord.stage_name + "]";
                    }
                    draw_text_line(hdc, font_small_, RECT{card.left + 10, card.top + 24, card.right - pin_btn_w - 14, card.top + 42},
                        utf8_to_wide(sub_info), badge_col);

                    RECT pin_rc{card.right - pin_btn_w - 8, card.top + 9, card.right - 8, card.top + 35};
                    RECT clipped_pin_rc{};
                    if (IntersectRect(&clipped_pin_rc, &pin_rc, &det_clip) && !IsRectEmpty(&clipped_pin_rc)) {
                        draw_round_box(hdc, pin_rc, kColBtnAccent, kColBorderAcc, 4);
                        draw_text_line(hdc, font_small_, pin_rc, tr(L"Set Pin", L"Pin setzen", L"标记位置"), kColText, DT_CENTER);
                        add_hit(clipped_pin_rc, kHitPinStep, static_cast<int>(s), sel_q->mission_key, st.mission_key);
                    }
                } else {
                    std::wstring fallback_info = !st.coord.stage_name.empty()
                        ? (tr(L"Dynamic stage: ", L"Dynamische Zone: ", L"动态区域: ") + utf8_to_wide(st.coord.stage_name) + tr(L" (use Nearby Finder)", L" (Naehe-Suche nutzen)", L"（请使用附近目标查找）"))
                        : tr(L"No static waypoint (check items / Nearby Finder)", L"Kein fester Wegpunkt (Items / Naehe-Suche pruefen)", L"无固定路径点（请查看物品或附近目标）");
                    draw_text_line(hdc, font_small_, RECT{card.left + 10, card.top + 24, card.right - 10, card.top + 42},
                        fallback_info, kColDim);
                }

                // Required items inside this step
                int iy = card.top + 44;
                for (const auto& req : st.required_items) {
                    const bool have_enough = req.owned_count >= req.required_count;
                    char cnt_buf[64];
                    std::snprintf(cnt_buf, sizeof(cnt_buf), "%llu / %u",
                        static_cast<unsigned long long>(req.owned_count), req.required_count);
                    std::wstring rline = tr(L"Required: ", L"Benoetigt: ", L"需要: ") + utf8_to_wide(req.display_name) +
                                         L"  (" + utf8_to_wide(cnt_buf) + L")";
                    draw_text_line(hdc, font_bold_, RECT{card.left + 14, iy, card.right - 10, iy + 18},
                        rline, have_enough ? kColGreen : kColGold);
                    if (!req.hint_text.empty()) {
                        draw_text_line(hdc, font_small_, RECT{card.left + 14, iy + 18, card.right - 10, iy + 36},
                            utf8_to_wide(req.hint_text), kColMuted);
                    }
                    iy += 40;
                }

                y += card_h + 8;
            }

            const int content_h = (y + detail_scroll_) - static_cast<int>(det_panel.top);
            const int max_det_scroll = std::max<int>(0, content_h - static_cast<int>(det_panel.bottom - det_panel.top) + 12);
            last_max_detail_scroll_ = max_det_scroll;
            const int clamped_scroll = std::clamp(detail_scroll_, 0, max_det_scroll);
            if (clamped_scroll != detail_scroll_) {
                detail_scroll_ = clamped_scroll;
                PostMessageW(hwnd, kMsgRepaint, 0, 0);
            }

            renderer_.pop_clip();
            draw_scrollbar(RECT{det_panel.right - 9, det_panel.top + 4, det_panel.right - 2, det_panel.bottom - 4},
                detail_scroll_, max_det_scroll, static_cast<int>(det_panel.bottom - det_panel.top), 1);

            // Bottom Action Bar
            const int act_y = det_panel.bottom + 8;
            RECT act_pin{right_x, act_y, right_x + 180, act_y + action_bar_h};
            draw_round_box(hdc, act_pin, sel_q->best_coord.valid ? kColBtnAccent : kColCard,
                sel_q->best_coord.valid ? kColBorderAcc : kColBorder, 5);
            draw_text_line(hdc, font_bold_, act_pin,
                tr(L"Pin Best Objective", L"Bestes Ziel markieren", L"标记最佳目标"),
                sel_q->best_coord.valid ? kColText : kColDim, DT_CENTER);
            if (sel_q->best_coord.valid) {
                add_hit(act_pin, kHitPinBest, 0, sel_q->mission_key);
            }

            RECT act_near{act_pin.right + 10, act_y, act_pin.right + 190, act_y + action_bar_h};
            draw_round_box(hdc, act_near, kColBtn, kColBorder, 5);
            draw_text_line(hdc, font_bold_, act_near, tr(L"Find Nearby Targets", L"Ziele in der Naehe", L"查找附近目标"), kColText, DT_CENTER);
            add_hit(act_near, kHitFindNearby);

            RECT act_clr{act_near.right + 10, act_y, right_x + right_w, act_y + action_bar_h};
            draw_round_box(hdc, act_clr, kColBtn, kColBorder, 5);
            draw_text_line(hdc, font_bold_, act_clr, tr(L"Clear Mod Pin", L"Mod-Pin loeschen", L"清除模组标记"),
                snap_copy.active_pin.has_mod_pin ? kColText : kColDim, DT_CENTER);
            if (snap_copy.active_pin.has_mod_pin) {
                add_hit(act_clr, kHitClearPin);
            }
        }
    } else if (active_tab_ == 1) {
        // Tab 1: Visione Memory Fragments Tracker (live learned status from ClientKnowledgeActorComponent +0x150)
        filtered_memory_indices_ = filter_and_sort_memory_fragments(
            snap_copy.memory_fragments, memory_region_filter_, memory_show_learned_, memory_search_utf8_);

        // Top region filter row + Hide Learned toggle + live learned progress counter
        static constexpr WorldRegion kMemRegions[8] = {
            WorldRegion::All, WorldRegion::Hernand, WorldRegion::Pailune, WorldRegion::Demeniss,
            WorldRegion::Delesyia, WorldRegion::CrimsonDesert, WorldRegion::Abyss, WorldRegion::Archive
        };
        int rx = kPad;
        for (int i = 0; i < 8; ++i) {
            const int rw = (i == 0) ? 48 : ((i == 6) ? 58 : 74);
            RECT rrc{rx, body_y, rx + rw, body_y + 24};
            const bool sel = (memory_region_filter_ == kMemRegions[i]);
            draw_round_box(hdc, rrc, sel ? kColBtnAccent : kColPanel, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, rrc, utf8_to_wide(region_display_name(kMemRegions[i], lang)),
                sel ? kColText : kColMuted, DT_CENTER);
            add_hit(rrc, kHitMemoryRegion, static_cast<int>(kMemRegions[i]));
            rx += rw + 4;
        }

        RECT tog_rc{rx + 6, body_y, rx + 126, body_y + 24};
        draw_round_box(hdc, tog_rc, memory_show_learned_ ? kColPanel : kColCardSel,
            memory_show_learned_ ? kColBorder : kColGreen, 4);
        draw_text_line(hdc, font_small_, tog_rc,
            memory_show_learned_ ? tr(L"Showing All", L"Alle zeigen", L"显示全部") : tr(L"Unlearned Only", L"Nur ungelernt", L"仅未学习"),
            memory_show_learned_ ? kColMuted : kColGreen, DT_CENTER);
        add_hit(tog_rc, kHitMemoryToggleLearned);

        char prog_buf[96];
        std::snprintf(prog_buf, sizeof(prog_buf), "%u / %zu %s",
            snap_copy.memory_learned_count,
            snap_copy.memory_fragments.size(),
            tr_u8("learned", "gelernt", "已学习"));
        draw_text_line(hdc, font_bold_, RECT{tog_rc.right + 8, body_y, kWinWidth - kPad, body_y + 24},
            utf8_to_wide(prog_buf), kColGold, DT_RIGHT);

        // Left pane: Search + Scrollable Memory Fragment list
        const int left_x = kPad;
        const int search_y = body_y + 30;
        RECT s_rc{left_x, search_y, left_x + kLeftPaneWidth - 28, search_y + 26};
        draw_round_box(hdc, s_rc, kColInputBg, search_focused_ ? kColGold : kColBorder, 4);
        std::wstring s_txt = memory_search_utf8_.empty()
            ? tr(L"Search memory fragments...", L"Erinnerungsfragmente suchen...", L"搜索记忆碎片...")
            : utf8_to_wide(memory_search_utf8_) + (search_focused_ ? L"|" : L"");
        draw_text_line(hdc, font_small_, RECT{s_rc.left + 8, s_rc.top, s_rc.right - 6, s_rc.bottom},
            s_txt, memory_search_utf8_.empty() ? kColDim : kColText);
        add_hit(s_rc, kHitSearchBox);

        RECT sc_rc{s_rc.right + 4, search_y, left_x + kLeftPaneWidth, search_y + 26};
        draw_round_box(hdc, sc_rc, kColBtn, kColBorder, 4);
        draw_text_line(hdc, font_small_, sc_rc, L"x", kColMuted, DT_CENTER);
        add_hit(sc_rc, kHitSearchClear);

        const int list_y = search_y + 32;
        const int list_h = body_y + body_h - list_y;
        RECT list_rc{left_x, list_y, left_x + kLeftPaneWidth, list_y + list_h};
        draw_round_box(hdc, list_rc, kColPanel, kColBorder, 6);

        // Maintain valid selection
        const MemoryFragmentEntry* sel_mf = nullptr;
        if (selected_memory_key_ != 0) {
            for (size_t idx : filtered_memory_indices_) {
                if (idx < snap_copy.memory_fragments.size() &&
                    snap_copy.memory_fragments[idx].knowledge_key == selected_memory_key_) {
                    sel_mf = &snap_copy.memory_fragments[idx];
                    break;
                }
            }
        }
        if (!sel_mf && !filtered_memory_indices_.empty()) {
            const size_t first_idx = filtered_memory_indices_.front();
            if (first_idx < snap_copy.memory_fragments.size()) {
                sel_mf = &snap_copy.memory_fragments[first_idx];
                selected_memory_key_ = sel_mf->knowledge_key;
            }
        }

        const int row_h = 46;
        const int vis_rows = std::max<int>(1, (list_h - 10) / row_h);
        const int max_sc = std::max<int>(0, static_cast<int>(filtered_memory_indices_.size()) - vis_rows);
        memory_scroll_ = std::clamp(memory_scroll_, 0, max_sc);
        draw_scrollbar(RECT{list_rc.right - 9, list_rc.top + 4, list_rc.right - 2, list_rc.bottom - 4},
            memory_scroll_, max_sc, vis_rows, 2);

        if (filtered_memory_indices_.empty()) {
            draw_text_line(hdc, font_body_, list_rc,
                snap_copy.memory_fragments_ready
                    ? tr(L"No matching memory fragments.", L"Keine passenden Erinnerungsfragmente.", L"没有匹配的记忆碎片。")
                    : tr(L"Waiting for world data...", L"Warte auf Weltdaten...", L"等待世界数据..."),
                kColMuted, DT_CENTER);
        } else {
            for (int r = 0; r < vis_rows; ++r) {
                const size_t fi = static_cast<size_t>(memory_scroll_ + r);
                if (fi >= filtered_memory_indices_.size()) break;
                const size_t m_idx = filtered_memory_indices_[fi];
                if (m_idx >= snap_copy.memory_fragments.size()) continue;
                const auto& mf = snap_copy.memory_fragments[m_idx];
                const bool is_sel = (sel_mf && mf.knowledge_key == sel_mf->knowledge_key);

                RECT rrc{list_rc.left + 6, list_rc.top + 5 + r * row_h, list_rc.right - 6, list_rc.top + 5 + r * row_h + row_h - 4};
                draw_round_box(hdc, rrc, is_sel ? kColCardSel : kColCard, is_sel ? kColBorderAcc : kColBorder, 5);
                add_hit(rrc, kHitSelectMemory, 0, mf.knowledge_key);

                draw_text_line(hdc, font_bold_, RECT{rrc.left + 8, rrc.top + 3, rrc.right - 92, rrc.top + 22},
                    utf8_to_wide(mf.title), mf.is_learned ? kColMuted : kColText);

                std::string sub = std::string(region_display_name(mf.region, lang));
                if (!mf.group_label.empty()) {
                    sub += " - " + mf.group_label;
                }
                draw_text_line(hdc, font_small_, RECT{rrc.left + 8, rrc.top + 22, rrc.right - 92, rrc.bottom - 2},
                    utf8_to_wide(sub), kColMuted);

                if (mf.is_learned) {
                    draw_text_line(hdc, font_bold_, RECT{rrc.right - 88, rrc.top + 4, rrc.right - 8, rrc.bottom - 4},
                        tr(L"LEARNED", L"GELERNT", L"已学习"), kColGreen, DT_RIGHT);
                } else {
                    std::string dstr = format_distance(mf.distance_m);
                    if (!mf.compass_dir.empty()) dstr += " " + mf.compass_dir;
                    draw_text_line(hdc, font_bold_, RECT{rrc.right - 88, rrc.top + 4, rrc.right - 8, rrc.bottom - 4},
                        utf8_to_wide(dstr), kColGold, DT_RIGHT);
                }
            }
        }

        // Right pane: Memory Fragment Detail + Pin Button
        const int right_x = left_x + kLeftPaneWidth + 12;
        const int right_w = kWinWidth - right_x - kPad;
        const int action_bar_h = 36;
        RECT det_rc{right_x, search_y, right_x + right_w, body_y + body_h - action_bar_h - 8};
        draw_round_box(hdc, det_rc, kColPanel, kColBorder, 6);

        if (!sel_mf) {
            draw_text_line(hdc, font_body_, det_rc,
                tr(L"Select a Memory Fragment on the left to view its location and pin it on the map.",
                   L"Links ein Erinnerungsfragment auswaehlen, um Position und Pin anzuzeigen.",
                   L"在左侧选择一个记忆碎片以查看位置并在地图上标记。"),
                kColMuted, DT_CENTER);
        } else {
            renderer_.push_clip(RECT{det_rc.left + 2, det_rc.top + 2, det_rc.right - 2, det_rc.bottom - 2});

            int y = det_rc.top + 14;
            draw_text_line(hdc, font_title_, RECT{det_rc.left + 14, y, det_rc.right - 120, y + 26},
                utf8_to_wide(sel_mf->title), kColText);

            RECT badge{det_rc.right - 114, y + 2, det_rc.right - 14, y + 24};
            draw_round_box(hdc, badge, sel_mf->is_learned ? kColGreen : kColBtnAccent, kColBorder, 4);
            draw_text_line(hdc, font_small_, badge,
                sel_mf->is_learned ? tr(L"LEARNED", L"GELERNT", L"已学习") : tr(L"UNLEARNED", L"UNGELERNT", L"未学习"),
                sel_mf->is_learned ? RGB(14, 24, 18) : kColText, DT_CENTER);
            y += 32;

            std::string meta = std::string(region_display_name(sel_mf->region, lang));
            if (!sel_mf->group_label.empty()) meta += "  |  " + sel_mf->group_label;
            draw_text_line(hdc, font_bold_, RECT{det_rc.left + 14, y, det_rc.right - 14, y + 20},
                utf8_to_wide(meta), kColBlue);
            y += 28;

            const int loc_card_h = 84;
            const int max_desc_h = std::max<int>(36, static_cast<int>(det_rc.bottom - y - loc_card_h - 24));
            if (!sel_mf->description.empty()) {
                RECT desc_rc{det_rc.left + 14, y, det_rc.right - 14, y + max_desc_h};
                const int dh = draw_text_wrapped(hdc, font_body_, desc_rc, utf8_to_wide(sel_mf->description), kColText);
                y += std::max<int>(std::min<int>(dh, max_desc_h) + 12, 36);
            }

            // Location Card
            RECT loc_card{det_rc.left + 14, y, det_rc.right - 14, y + loc_card_h};
            draw_round_box(hdc, loc_card, kColCard, kColBorder, 5);
            draw_text_line(hdc, font_section_, RECT{loc_card.left + 12, loc_card.top + 8, loc_card.right - 12, loc_card.top + 28},
                tr(L"World Location", L"Weltposition", L"世界位置"), kColGold);
            const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                ? format_elevation_delta(snap_copy.player_y, sel_mf->y)
                : std::string{};
            std::string loc_line = format_coords(sel_mf->x, sel_mf->y, sel_mf->z) +
                "   |   " + format_distance(sel_mf->distance_m) + " " + sel_mf->compass_dir + elev;
            draw_text_line(hdc, font_bold_, RECT{loc_card.left + 12, loc_card.top + 34, loc_card.right - 12, loc_card.top + 56},
                utf8_to_wide(loc_line), kColText);
            draw_text_line(hdc, font_small_, RECT{loc_card.left + 12, loc_card.top + 56, loc_card.right - 12, loc_card.top + 76},
                tr(L"Automatically hides once learned in-game (live Knowledge sync).",
                   L"Wird automatisch ausgeblendet, sobald es im Spiel gelernt wurde.",
                   L"在游戏中学习后自动隐藏（实时知识同步）。"),
                kColMuted);

            renderer_.pop_clip();

            const int act_y = det_rc.bottom + 8;
            RECT act_pin{right_x, act_y, right_x + 240, act_y + action_bar_h};
            draw_round_box(hdc, act_pin, kColBtnAccent, kColBorderAcc, 5);
            draw_text_line(hdc, font_bold_, act_pin,
                tr(L"Pin Memory on Map & Compass", L"Erinnerung auf Karte markieren", L"在地图和罗盘上标记"), kColText, DT_CENTER);
            add_hit(act_pin, kHitPinMemory, 0, sel_mf->knowledge_key);

            RECT act_clr{act_pin.right + 10, act_y, right_x + right_w, act_y + action_bar_h};
            draw_round_box(hdc, act_clr, kColBtn, kColBorder, 5);
            draw_text_line(hdc, font_bold_, act_clr, tr(L"Clear Mod Pin", L"Mod-Pin loeschen", L"清除模组标记"),
                snap_copy.active_pin.has_mod_pin ? kColText : kColDim, DT_CENTER);
            if (snap_copy.active_pin.has_mod_pin) {
                add_hit(act_clr, kHitClearPin);
            }
        }
    } else if (active_tab_ == 2) {
        // Tab 2: Regional Bounties Tracker (exact outlaw coordinates via NPCScheduleManager + turn-in jail)
        filtered_bounty_indices_ = filter_and_sort_bounties(
            snap_copy.bounties, bounty_region_filter_, bounty_show_completed_, bounty_search_utf8_);

        static constexpr WorldRegion kBountyRegions[6] = {
            WorldRegion::All, WorldRegion::Hernand, WorldRegion::Pailune,
            WorldRegion::Demeniss, WorldRegion::Delesyia, WorldRegion::CrimsonDesert
        };
        int rx = kPad;
        for (int i = 0; i < 6; ++i) {
            const int rw = (i == 0) ? 54 : 84;
            RECT rrc{rx, body_y, rx + rw, body_y + 24};
            const bool sel = (bounty_region_filter_ == kBountyRegions[i]);
            draw_round_box(hdc, rrc, sel ? kColBtnAccent : kColPanel, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, rrc, utf8_to_wide(region_display_name(kBountyRegions[i], lang)),
                sel ? kColText : kColMuted, DT_CENTER);
            add_hit(rrc, kHitBountyRegion, static_cast<int>(kBountyRegions[i]));
            rx += rw + 5;
        }

        RECT tog_rc{rx + 6, body_y, rx + 132, body_y + 24};
        draw_round_box(hdc, tog_rc, bounty_show_completed_ ? kColPanel : kColCardSel,
            bounty_show_completed_ ? kColBorder : kColGreen, 4);
        draw_text_line(hdc, font_small_, tog_rc,
            bounty_show_completed_ ? tr(L"Showing All", L"Alle zeigen", L"显示全部") : tr(L"Hide Completed", L"Erledigte ausbl.", L"隐藏已完成"),
            bounty_show_completed_ ? kColMuted : kColGreen, DT_CENTER);
        add_hit(tog_rc, kHitBountyToggleCompleted);

        char prog_buf[96];
        std::snprintf(prog_buf, sizeof(prog_buf), "%u / %zu %s",
            snap_copy.bounty_completed_count,
            snap_copy.bounties.size(),
            tr_u8("completed", "erledigt", "已完成"));
        draw_text_line(hdc, font_bold_, RECT{tog_rc.right + 8, body_y, kWinWidth - kPad, body_y + 24},
            utf8_to_wide(prog_buf), kColGold, DT_RIGHT);

        // Left pane: Search + Scrollable Bounty list
        const int left_x = kPad;
        const int search_y = body_y + 30;
        RECT s_rc{left_x, search_y, left_x + kLeftPaneWidth - 28, search_y + 26};
        draw_round_box(hdc, s_rc, kColInputBg, search_focused_ ? kColGold : kColBorder, 4);
        std::wstring s_txt = bounty_search_utf8_.empty()
            ? tr(L"Search bounties or outlaws...", L"Kopfgelder oder Banditen suchen...", L"搜索悬赏或通缉犯...")
            : utf8_to_wide(bounty_search_utf8_) + (search_focused_ ? L"|" : L"");
        draw_text_line(hdc, font_small_, RECT{s_rc.left + 8, s_rc.top, s_rc.right - 6, s_rc.bottom},
            s_txt, bounty_search_utf8_.empty() ? kColDim : kColText);
        add_hit(s_rc, kHitSearchBox);

        RECT sc_rc{s_rc.right + 4, search_y, left_x + kLeftPaneWidth, search_y + 26};
        draw_round_box(hdc, sc_rc, kColBtn, kColBorder, 4);
        draw_text_line(hdc, font_small_, sc_rc, L"x", kColMuted, DT_CENTER);
        add_hit(sc_rc, kHitSearchClear);

        const int list_y = search_y + 32;
        const int list_h = body_y + body_h - list_y;
        RECT list_rc{left_x, list_y, left_x + kLeftPaneWidth, list_y + list_h};
        draw_round_box(hdc, list_rc, kColPanel, kColBorder, 6);

        const BountyEntry* sel_b = nullptr;
        if (selected_bounty_key_ != 0) {
            for (size_t idx : filtered_bounty_indices_) {
                if (idx < snap_copy.bounties.size() &&
                    snap_copy.bounties[idx].mission_key == selected_bounty_key_) {
                    sel_b = &snap_copy.bounties[idx];
                    break;
                }
            }
        }
        if (!sel_b && !filtered_bounty_indices_.empty()) {
            const size_t first_idx = filtered_bounty_indices_.front();
            if (first_idx < snap_copy.bounties.size()) {
                sel_b = &snap_copy.bounties[first_idx];
                selected_bounty_key_ = sel_b->mission_key;
            }
        }

        const int row_h = 46;
        const int vis_rows = std::max<int>(1, (list_h - 10) / row_h);
        const int max_sc = std::max<int>(0, static_cast<int>(filtered_bounty_indices_.size()) - vis_rows);
        bounty_scroll_ = std::clamp(bounty_scroll_, 0, max_sc);
        draw_scrollbar(RECT{list_rc.right - 9, list_rc.top + 4, list_rc.right - 2, list_rc.bottom - 4},
            bounty_scroll_, max_sc, vis_rows, 3);

        if (filtered_bounty_indices_.empty()) {
            draw_text_line(hdc, font_body_, list_rc,
                snap_copy.bounties_ready
                    ? tr(L"No matching bounties.", L"Keine passenden Kopfgelder.", L"没有匹配的悬赏。")
                    : tr(L"Waiting for world data...", L"Warte auf Weltdaten...", L"等待世界数据..."),
                kColMuted, DT_CENTER);
        } else {
            for (int r = 0; r < vis_rows; ++r) {
                const size_t fi = static_cast<size_t>(bounty_scroll_ + r);
                if (fi >= filtered_bounty_indices_.size()) break;
                const size_t b_idx = filtered_bounty_indices_[fi];
                if (b_idx >= snap_copy.bounties.size()) continue;
                const auto& b = snap_copy.bounties[b_idx];
                const bool is_sel = (sel_b && b.mission_key == sel_b->mission_key);

                RECT rrc{list_rc.left + 6, list_rc.top + 5 + r * row_h, list_rc.right - 6, list_rc.top + 5 + r * row_h + row_h - 4};
                draw_round_box(hdc, rrc, is_sel ? kColCardSel : kColCard, is_sel ? kColBorderAcc : kColBorder, 5);
                add_hit(rrc, kHitSelectBounty, 0, b.mission_key);

                draw_text_line(hdc, font_bold_, RECT{rrc.left + 8, rrc.top + 3, rrc.right - 92, rrc.top + 22},
                    utf8_to_wide(b.title), (b.status == BountyStatus::Completed) ? kColMuted : kColText);

                const std::wstring st_tag = (b.status == BountyStatus::Active) ? tr(L"[ACTIVE] ", L"[AKTIV] ", L"[进行中] ")
                    : ((b.status == BountyStatus::Completed) ? tr(L"[DONE] ", L"[ERLEDIGT] ", L"[已完成] ") : std::wstring{});
                std::wstring sub = st_tag + utf8_to_wide(region_display_name(b.region, lang));
                draw_text_line(hdc, font_small_, RECT{rrc.left + 8, rrc.top + 22, rrc.right - 92, rrc.bottom - 2},
                    sub, (b.status == BountyStatus::Active) ? kColGreen : kColMuted);

                std::string dstr = format_distance(b.distance_m);
                if (!b.compass_dir.empty()) dstr += " " + b.compass_dir;
                draw_text_line(hdc, font_bold_, RECT{rrc.right - 88, rrc.top + 4, rrc.right - 8, rrc.bottom - 4},
                    utf8_to_wide(dstr), (b.status == BountyStatus::Completed) ? kColDim : kColGold, DT_RIGHT);
            }
        }

        // Right pane: Bounty Detail + Outlaw Pin + Turn-in Jail Pin
        const int right_x = left_x + kLeftPaneWidth + 12;
        const int right_w = kWinWidth - right_x - kPad;
        const int action_bar_h = 36;
        RECT det_rc{right_x, search_y, right_x + right_w, body_y + body_h - action_bar_h - 8};
        draw_round_box(hdc, det_rc, kColPanel, kColBorder, 6);

        if (!sel_b) {
            draw_text_line(hdc, font_body_, det_rc,
                tr(L"Select a Bounty on the left to see the outlaw location and pin it on your map.",
                   L"Links ein Kopfgeld auswaehlen, um den Aufenthaltsort des Banditen zu markieren.",
                   L"在左侧选择一个悬赏以查看通缉犯位置并在地图上标记。"),
                kColMuted, DT_CENTER);
        } else {
            renderer_.push_clip(RECT{det_rc.left + 2, det_rc.top + 2, det_rc.right - 2, det_rc.bottom - 2});

            int y = det_rc.top + 14;
            draw_text_line(hdc, font_title_, RECT{det_rc.left + 14, y, det_rc.right - 120, y + 26},
                utf8_to_wide(sel_b->title), kColText);

            const COLORREF bcol = (sel_b->status == BountyStatus::Active) ? kColGreen
                : ((sel_b->status == BountyStatus::Completed) ? kColBtn : kColGold);
            const COLORREF btxt = (sel_b->status == BountyStatus::Completed) ? kColMuted : RGB(18, 20, 26);
            const std::wstring bstr = (sel_b->status == BountyStatus::Active) ? tr(L"ACTIVE", L"AKTIV", L"进行中")
                : ((sel_b->status == BountyStatus::Completed) ? tr(L"COMPLETED", L"ERLEDIGT", L"已完成") : tr(L"AVAILABLE", L"OFFEN", L"可接取"));
            RECT badge{det_rc.right - 114, y + 2, det_rc.right - 14, y + 24};
            draw_round_box(hdc, badge, bcol, kColBorder, 4);
            draw_text_line(hdc, font_small_, badge, bstr, btxt, DT_CENTER);
            y += 32;

            std::string reg_line = !sel_b->region_title.empty()
                ? sel_b->region_title
                : std::string(region_display_name(sel_b->region, lang));
            draw_text_line(hdc, font_bold_, RECT{det_rc.left + 14, y, det_rc.right - 14, y + 20},
                utf8_to_wide(reg_line), kColBlue);
            y += 28;

            const int cards_h = sel_b->turnin_coord.valid ? (66 + 10 + 62) : 66;
            const int max_desc_h = std::max<int>(36, static_cast<int>(det_rc.bottom - y - cards_h - 24));
            if (!sel_b->description.empty()) {
                RECT desc_rc{det_rc.left + 14, y, det_rc.right - 14, y + max_desc_h};
                const int dh = draw_text_wrapped(hdc, font_body_, desc_rc, utf8_to_wide(sel_b->description), kColText);
                y += std::max<int>(std::min<int>(dh, max_desc_h) + 12, 36);
            }

            // Outlaw Location Card
            RECT out_card{det_rc.left + 14, y, det_rc.right - 14, y + 66};
            draw_round_box(hdc, out_card, kColCard, kColBorderAcc, 5);
            draw_text_line(hdc, font_section_, RECT{out_card.left + 12, out_card.top + 8, out_card.right - 12, out_card.top + 28},
                tr(L"Outlaw Location", L"Aufenthaltsort des Banditen", L"通缉犯位置"), kColGold);
            const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                ? format_elevation_delta(snap_copy.player_y, sel_b->outlaw_coord.y)
                : std::string{};
            std::string oloc = format_coords(sel_b->outlaw_coord.x, sel_b->outlaw_coord.y, sel_b->outlaw_coord.z) +
                "   |   " + format_distance(sel_b->distance_m) + " " + sel_b->compass_dir + elev;
            draw_text_line(hdc, font_bold_, RECT{out_card.left + 12, out_card.top + 34, out_card.right - 12, out_card.top + 56},
                utf8_to_wide(oloc), kColText);
            y += 76;

            // Turn-in Constabulary / Jail Card (if resolved)
            if (sel_b->turnin_coord.valid) {
                RECT turn_card{det_rc.left + 14, y, det_rc.right - 14, y + 62};
                draw_round_box(hdc, turn_card, kColCard, kColBorder, 5);
                draw_text_line(hdc, font_bold_, RECT{turn_card.left + 12, turn_card.top + 8, turn_card.right - 12, turn_card.top + 26},
                    tr(L"Bounty Turn-In (Constabulary / Jail)", L"Abgabeort (Wache / Gefaengnis)", L"悬赏交付点（警备所 / 监狱）"), kColMuted);
                const float tdist = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                    ? horizontal_distance(snap_copy.player_x, snap_copy.player_z, sel_b->turnin_coord.x, sel_b->turnin_coord.z)
                    : -1.0f;
                std::string tloc = format_coords(sel_b->turnin_coord.x, sel_b->turnin_coord.y, sel_b->turnin_coord.z) +
                    "   |   " + format_distance(tdist);
                draw_text_line(hdc, font_small_, RECT{turn_card.left + 12, turn_card.top + 32, turn_card.right - 12, turn_card.top + 52},
                    utf8_to_wide(tloc), kColText);
            }

            renderer_.pop_clip();

            const int act_y = det_rc.bottom + 8;
            RECT act_pin{right_x, act_y, right_x + 200, act_y + action_bar_h};
            draw_round_box(hdc, act_pin, kColBtnAccent, kColBorderAcc, 5);
            draw_text_line(hdc, font_bold_, act_pin,
                tr(L"Pin Outlaw Location", L"Bandit markieren", L"标记通缉犯位置"), kColText, DT_CENTER);
            add_hit(act_pin, kHitPinBountyOutlaw, 0, sel_b->mission_key);

            RECT act_turn{act_pin.right + 8, act_y, act_pin.right + 178, act_y + action_bar_h};
            draw_round_box(hdc, act_turn, sel_b->turnin_coord.valid ? kColBtn : kColCard, kColBorder, 5);
            draw_text_line(hdc, font_bold_, act_turn,
                tr(L"Pin Turn-In Jail", L"Abgabe markieren", L"标记交付点"),
                sel_b->turnin_coord.valid ? kColText : kColDim, DT_CENTER);
            if (sel_b->turnin_coord.valid) {
                add_hit(act_turn, kHitPinBountyTurnin, 0, sel_b->mission_key);
            }

            RECT act_clr{act_turn.right + 8, act_y, right_x + right_w, act_y + action_bar_h};
            draw_round_box(hdc, act_clr, kColBtn, kColBorder, 5);
            draw_text_line(hdc, font_bold_, act_clr, tr(L"Clear Pin", L"Pin loeschen", L"清除标记"),
                snap_copy.active_pin.has_mod_pin ? kColText : kColDim, DT_CENTER);
            if (snap_copy.active_pin.has_mod_pin) {
                add_hit(act_clr, kHitClearPin);
            }
        }
    } else if (active_tab_ == 3) {
        // Tab 3: Abyss Nexus Teleporters Tracker (clear ACQUIRED vs MISSING status + vanilla map reveal)
        filtered_teleporter_indices_ = filter_and_sort_teleporters(
            snap_copy.teleporters, teleporter_region_filter_, teleporter_show_unlocked_, teleporter_search_utf8_);

        static constexpr WorldRegion kTpRegions[7] = {
            WorldRegion::All, WorldRegion::Hernand, WorldRegion::Pailune, WorldRegion::Demeniss,
            WorldRegion::Delesyia, WorldRegion::CrimsonDesert, WorldRegion::Abyss
        };
        int rx = kPad;
        for (int i = 0; i < 7; ++i) {
            const int rw = (i == 0) ? 50 : ((i == 6) ? 62 : 76);
            RECT rrc{rx, body_y, rx + rw, body_y + 24};
            const bool sel = (teleporter_region_filter_ == kTpRegions[i]);
            draw_round_box(hdc, rrc, sel ? kColBtnAccent : kColPanel, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, rrc, utf8_to_wide(region_display_name(kTpRegions[i], lang)),
                sel ? kColText : kColMuted, DT_CENTER);
            add_hit(rrc, kHitTeleporterRegion, static_cast<int>(kTpRegions[i]));
            rx += rw + 4;
        }

        RECT tog_rc{rx + 6, body_y, rx + 132, body_y + 24};
        draw_round_box(hdc, tog_rc, teleporter_show_unlocked_ ? kColPanel : kColCardSel,
            teleporter_show_unlocked_ ? kColBorder : kColGold, 4);
        draw_text_line(hdc, font_small_, tog_rc,
            teleporter_show_unlocked_ ? tr(L"Showing All", L"Alle zeigen", L"显示全部") : tr(L"Missing Only", L"Nur fehlende", L"仅未激活"),
            teleporter_show_unlocked_ ? kColText : kColGold, DT_CENTER);
        add_hit(tog_rc, kHitTeleporterToggleUnlocked);

        char prog_buf[96];
        std::snprintf(prog_buf, sizeof(prog_buf), "%u / %zu %s",
            snap_copy.teleporter_unlocked_count,
            snap_copy.teleporters.size(),
            tr_u8("acquired", "aktiviert", "已激活"));
        draw_text_line(hdc, font_bold_, RECT{tog_rc.right + 8, body_y, kWinWidth - kPad, body_y + 24},
            utf8_to_wide(prog_buf), kColGreen, DT_RIGHT);

        // Full-width Search bar + Clear Pin button (if pinned)
        const int search_y = body_y + 30;
        const int search_right = snap_copy.active_pin.has_mod_pin ? (kWinWidth - kPad - 144) : (kWinWidth - kPad - 32);
        RECT s_rc{kPad, search_y, search_right, search_y + 26};
        draw_round_box(hdc, s_rc, kColInputBg, search_focused_ ? kColGold : kColBorder, 4);
        std::wstring s_txt = teleporter_search_utf8_.empty()
            ? tr(L"Search teleporters, Sky Islands, or landmarks...", L"Teleporter, Himmelsinseln oder Orte suchen...", L"搜索传送点、天空岛或地标...")
            : utf8_to_wide(teleporter_search_utf8_) + (search_focused_ ? L"|" : L"");
        draw_text_line(hdc, font_small_, RECT{s_rc.left + 10, s_rc.top, s_rc.right - 8, s_rc.bottom},
            s_txt, teleporter_search_utf8_.empty() ? kColDim : kColText);
        add_hit(s_rc, kHitSearchBox);

        RECT sc_rc{s_rc.right + 4, search_y, s_rc.right + 30, search_y + 26};
        draw_round_box(hdc, sc_rc, kColBtn, kColBorder, 4, is_hovered(sc_rc));
        draw_text_line(hdc, font_small_, sc_rc, L"X", kColMuted, DT_CENTER);
        add_hit(sc_rc, kHitSearchClear);

        if (snap_copy.active_pin.has_mod_pin) {
            RECT clr_tp{sc_rc.right + 6, search_y, kWinWidth - kPad, search_y + 26};
            draw_round_box(hdc, clr_tp, kColBtnDanger, RGB(204, 72, 72), 4, is_hovered(clr_tp));
            draw_text_line(hdc, font_small_, clr_tp, tr(L"Clear Mod Pin", L"Pin loeschen", L"清除标记"), kColText, DT_CENTER);
            add_hit(clr_tp, kHitClearPin);
        }

        const int list_y = search_y + 32;
        const int list_h = body_y + body_h - list_y;
        RECT list_rc{kPad, list_y, kWinWidth - kPad, list_y + list_h};
        draw_round_box(hdc, list_rc, kColPanel, kColBorder, 6);

        const int row_h = 54;
        const int vis_rows = std::max<int>(1, (list_h - 10) / row_h);
        const int max_sc = std::max<int>(0, static_cast<int>(filtered_teleporter_indices_.size()) - vis_rows);
        teleporter_scroll_ = std::clamp(teleporter_scroll_, 0, max_sc);
        draw_scrollbar(RECT{list_rc.right - 9, list_rc.top + 4, list_rc.right - 2, list_rc.bottom - 4},
            teleporter_scroll_, max_sc, vis_rows, 4);

        if (filtered_teleporter_indices_.empty()) {
            draw_text_line(hdc, font_body_, list_rc,
                snap_copy.teleporters_ready
                    ? tr(L"No matching Abyss Nexus teleporters.", L"Keine passenden Abyss-Nexus-Teleporter.", L"没有匹配的深渊枢纽传送点。")
                    : tr(L"Waiting for world data...", L"Warte auf Weltdaten...", L"等待世界数据..."),
                kColMuted, DT_CENTER);
        } else {
            for (int r = 0; r < vis_rows; ++r) {
                const size_t fi = static_cast<size_t>(teleporter_scroll_ + r);
                if (fi >= filtered_teleporter_indices_.size()) break;
                const size_t t_idx = filtered_teleporter_indices_[fi];
                if (t_idx >= snap_copy.teleporters.size()) continue;
                const auto& tp = snap_copy.teleporters[t_idx];
                const bool is_sel = (selected_teleporter_key_ == tp.knowledge_key);

                RECT rrc{list_rc.left + 8, list_rc.top + 5 + r * row_h, list_rc.right - 14, list_rc.top + 5 + r * row_h + row_h - 5};
                draw_round_box(hdc, rrc, is_sel ? kColCardSel : kColCard,
                    is_sel ? kColBorderAcc : (tp.is_unlocked ? kColToggleOnBd : kColBorder), 5, is_hovered(rrc));
                add_hit(rrc, kHitSelectTeleporter, 0, tp.knowledge_key);

                // Status badge pill on the left
                RECT bdg{rrc.left + 8, rrc.top + 6, rrc.left + 82, rrc.top + 24};
                draw_round_box(hdc, bdg, tp.is_unlocked ? kColToggleOnBg : kColInputBg,
                    tp.is_unlocked ? kColToggleOnBd : kColGold, 6);
                draw_text_line(hdc, font_small_, bdg,
                    tp.is_unlocked ? tr(L"ACQUIRED", L"AKTIV", L"已激活") : tr(L"MISSING", L"FEHLT", L"未激活"),
                    tp.is_unlocked ? kColGreen : kColGold, DT_CENTER);

                // Title + Region/Kind
                std::string hdr_line = tp.title + "   -   " +
                    region_display_name(tp.region, lang) + " (" + teleporter_kind_display_name(tp.kind, lang) + ")";
                draw_text_line(hdc, font_bold_, RECT{bdg.right + 10, rrc.top + 5, rrc.right - 220, rrc.top + 25},
                    utf8_to_wide(hdr_line), tp.is_unlocked ? kColGreen : kColText);

                // Line 2: Specific puzzle/unlock instruction if known; otherwise clean coordinates (no generic filler)
                const std::string specific_hint = teleporter_unlock_hint(tp, lang);
                if (!specific_hint.empty()) {
                    draw_text_line(hdc, font_small_, RECT{rrc.left + 10, rrc.top + 27, rrc.right - 82, rrc.bottom - 4},
                        utf8_to_wide(specific_hint), kColBlue);
                } else {
                    std::string coord_line = format_coords(tp.x, tp.y, tp.z);
                    if (tp.kind == TeleporterKind::SkyIsland || tp.y > 1200.0f) {
                        coord_line += "   |   Sky Layer (Middle Mouse / R3)";
                    }
                    draw_text_line(hdc, font_small_, RECT{rrc.left + 10, rrc.top + 27, rrc.right - 82, rrc.bottom - 4},
                        utf8_to_wide(coord_line), kColMuted);
                }

                // Right-aligned distance + compass + elevation delta + one-click Pin button
                const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                    ? format_elevation_delta(snap_copy.player_y, tp.y)
                    : std::string{};
                std::string dstr = format_distance(tp.distance_m);
                if (!tp.compass_dir.empty()) dstr += " " + tp.compass_dir;
                dstr += elev;
                draw_text_line(hdc, font_small_, RECT{rrc.right - 216, rrc.top + 6, rrc.right - 82, rrc.top + 24},
                    utf8_to_wide(dstr), (tp.y > 1200.0f) ? kColBlue : kColGold, DT_RIGHT);

                RECT prc{rrc.right - 74, rrc.top + 11, rrc.right - 8, rrc.bottom - 11};
                draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 5, is_hovered(prc));
                draw_text_line(hdc, font_small_, prc, tr(L"Pin", L"Pin", L"标记"), kColText, DT_CENTER);
                add_hit(prc, kHitPinTeleporter, 0, tp.knowledge_key);
            }
        }
    } else if (active_tab_ == 4) {
        // Tab 4: Nearby World Resources & NPCs Finder
        RECT s_rc{kPad, body_y, kPad + 360, body_y + 28};
        draw_round_box(hdc, s_rc, kColInputBg, search_focused_ ? kColGold : kColBorder, 4);
        std::wstring s_txt = nearby_search_utf8_.empty()
            ? tr(L"Filter actors or drops (e.g. barley, meat, iron, boar)...",
                 L"Akteure/Beute filtern (z.B. barley, meat, iron, boar)...",
                 L"筛选目标或掉落物（如 大麦、肉、铁矿、野猪）...")
            : utf8_to_wide(nearby_search_utf8_) + (search_focused_ ? L"|" : L"");
        draw_text_line(hdc, font_small_, RECT{s_rc.left + 8, s_rc.top, s_rc.right - 6, s_rc.bottom},
            s_txt, nearby_search_utf8_.empty() ? kColDim : kColText);
        add_hit(s_rc, kHitSearchBox);

        RECT sc_rc{s_rc.right + 6, body_y, s_rc.right + 34, body_y + 28};
        draw_round_box(hdc, sc_rc, kColBtn, kColBorder, 4);
        draw_text_line(hdc, font_small_, sc_rc, L"x", kColMuted, DT_CENTER);
        add_hit(sc_rc, kHitSearchClear);

        const bool all_resources_mode = snap_copy.nearby_filter_label.empty() && nearby_search_utf8_.empty();
        RECT all_rc{sc_rc.right + 10, body_y, sc_rc.right + 165, body_y + 28};
        draw_round_box(hdc, all_rc, all_resources_mode ? kColBtnAccent : kColBtn,
            all_resources_mode ? kColBorderAcc : kColBorder, 4);
        draw_text_line(hdc, font_small_, all_rc, tr(L"Scan All Resources", L"Alle Ressourcen", L"扫描全部资源"), kColText, DT_CENTER);
        add_hit(all_rc, kHitNearbyAll);

        char stat_buf[160];
        if (lang == UiLanguage::Chinese) {
            std::snprintf(stat_buf, sizeof(stat_buf), "已加载: %u  |  匹配: %zu  |  半径: %.0fm",
                snap_copy.total_loaded_actors, snap_copy.nearby_matches.size(), cfg_copy.resource_scan_radius_meters);
        } else {
            std::snprintf(stat_buf, sizeof(stat_buf), "Loaded: %u  |  Matches: %zu  |  Radius: %.0fm",
                snap_copy.total_loaded_actors, snap_copy.nearby_matches.size(), cfg_copy.resource_scan_radius_meters);
        }
        draw_text_line(hdc, font_small_, RECT{all_rc.right + 12, body_y, kWinWidth - kPad, body_y + 28},
            utf8_to_wide(stat_buf), kColMuted, DT_RIGHT);

        int list_top_y = body_y + 36;
        if (!snap_copy.nearby_filter_label.empty()) {
            RECT filt_rc{kPad, body_y + 34, kWinWidth - kPad, body_y + 56};
            draw_round_box(hdc, filt_rc, kColCard, kColBorder, 4);
            std::string filt_txt = std::string(tr_u8("Active Filter: ", "Aktiver Filter: ", "当前筛选: ")) + snap_copy.nearby_filter_label;
            draw_text_line(hdc, font_small_, RECT{filt_rc.left + 8, filt_rc.top, filt_rc.right - 8, filt_rc.bottom},
                utf8_to_wide(filt_txt), kColGold);
            list_top_y = body_y + 62;
        }

        RECT list_rc{kPad, list_top_y, kWinWidth - kPad, body_y + body_h};
        draw_round_box(hdc, list_rc, kColPanel, kColBorder, 6);

        const int row_h = 44;
        const int vis_rows = std::max<int>(1, static_cast<int>(list_rc.bottom - list_rc.top - 12) / row_h);
        const int max_sc = std::max<int>(0, static_cast<int>(snap_copy.nearby_matches.size()) - vis_rows);
        nearby_scroll_ = std::clamp(nearby_scroll_, 0, max_sc);
        draw_scrollbar(RECT{list_rc.right - 9, list_rc.top + 4, list_rc.right - 2, list_rc.bottom - 4},
            nearby_scroll_, max_sc, vis_rows, 5);

        if (snap_copy.nearby_matches.empty()) {
            const int mid_y = (list_rc.top + list_rc.bottom) / 2;
            if (!snap_copy.nearby_filter_label.empty()) {
                std::wstring line1 = utf8_to_wide(
                    std::string(tr_u8("0 loaded matches for [", "Keine geladenen Treffer fuer [", "在游戏加载范围（~120米）内未找到 [")) +
                    snap_copy.nearby_filter_label +
                    std::string(tr_u8("] within game streaming range (~120m).", "] im Streaming-Bereich (~120m).", "] 的匹配目标。")));
                draw_text_line(hdc, font_bold_, RECT{list_rc.left + 16, mid_y - 24, list_rc.right - 16, mid_y},
                    line1, kColGold, DT_CENTER);
                draw_text_line(hdc, font_body_, RECT{list_rc.left + 16, mid_y + 2, list_rc.right - 16, mid_y + 28},
                    tr(L"Click 'Scan All Resources' to list all loaded crops, wildlife, chests, and NPCs nearby, or move closer.",
                       L"Klicke 'Alle Ressourcen' fuer alle geladenen Pflanzen, Wildtiere, Truhen und NPCs in der Naehe.",
                       L"点击“扫描全部资源”列出附近所有已加载的作物、野生动物、宝箱和NPC，或靠近目标区域。"),
                    kColMuted, DT_CENTER);
            } else {
                draw_text_line(hdc, font_body_, list_rc,
                    tr(L"No gatherables, crops, wildlife, chests, or unique NPCs are currently streamed in around you.",
                       L"Derzeit keine Ressourcen, Pflanzen, Wildtiere, Truhen oder einzigartigen NPCs in Reichweite geladen.",
                       L"当前周围没有已加载的采集物、作物、野生动物、宝箱或特殊NPC。"),
                    kColMuted, DT_CENTER);
            }
        } else {
            for (int r = 0; r < vis_rows; ++r) {
                const size_t idx = static_cast<size_t>(nearby_scroll_ + r);
                if (idx >= snap_copy.nearby_matches.size()) break;
                const auto& m = snap_copy.nearby_matches[idx];
                RECT rrc{list_rc.left + 8, list_rc.top + 6 + r * row_h, list_rc.right - 8, list_rc.top + 6 + r * row_h + row_h - 4};
                draw_round_box(hdc, rrc, kColCard, kColBorder, 5);

                const std::wstring ktag = (m.kind == NearbyTargetKind::Loot) ? tr(L"[LOOT]", L"[LOOT]", L"[战利品]")
                    : (m.kind == NearbyTargetKind::Gatherable ? tr(L"[GATHER]", L"[GATHER]", L"[采集]")
                    : (m.kind == NearbyTargetKind::Wildlife ? tr(L"[WILD]", L"[WILD]", L"[野生]")
                    : (m.kind == NearbyTargetKind::Enemy ? tr(L"[ENEMY]", L"[ENEMY]", L"[敌人]") : L"[NPC]")));
                const COLORREF kcol = (m.kind == NearbyTargetKind::Loot) ? kColGold
                    : (m.kind == NearbyTargetKind::Gatherable ? kColGreen
                    : (m.kind == NearbyTargetKind::Wildlife ? RGB(90, 210, 185)
                    : (m.kind == NearbyTargetKind::Enemy ? kColAccent : kColBlue)));

                draw_text_line(hdc, font_bold_, RECT{rrc.left + 10, rrc.top, rrc.left + 86, rrc.bottom}, ktag, kcol);
                draw_text_line(hdc, font_bold_, RECT{rrc.left + 90, rrc.top + 2, rrc.right - 290, rrc.top + 21},
                    utf8_to_wide(m.display_name), kColText);
                draw_text_line(hdc, font_small_, RECT{rrc.left + 90, rrc.top + 21, rrc.right - 290, rrc.bottom - 2},
                    utf8_to_wide(m.matched_for + "  " + format_coords(m.x, m.y, m.z)), kColMuted);

                const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                    ? format_elevation_delta(snap_copy.player_y, m.y)
                    : std::string{};
                std::wstring dist_w = utf8_to_wide(format_distance(m.distance_m) + " " + m.compass_dir + elev);
                draw_text_line(hdc, font_bold_, RECT{rrc.right - 280, rrc.top, rrc.right - 102, rrc.bottom},
                    dist_w, kColGold, DT_RIGHT);

                RECT prc{rrc.right - 92, rrc.top + 7, rrc.right - 8, rrc.bottom - 7};
                draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 4);
                draw_text_line(hdc, font_small_, prc, tr(L"Set Pin", L"Pin setzen", L"标记位置"), kColText, DT_CENTER);
                add_hit(prc, kHitPinNearby, 0, m.actor_key);
            }
        }
    } else if (active_tab_ == 5) {
        // Tab 5: Live 100% Region Completion Dashboard + Auto-Advancing Cleanup Route + Expanded Categories
        RECT left_rc{kPad, body_y, kPad + kLeftPaneWidth, body_y + body_h};
        RECT right_top{left_rc.right + 12, body_y, kWinWidth - kPad, body_y + 150};
        RECT right_bot{left_rc.right + 12, right_top.bottom + 10, kWinWidth - kPad, body_y + body_h};
        draw_round_box(hdc, left_rc, kColPanel, kColBorder, 6);
        draw_round_box(hdc, right_top, kColPanel, snap_copy.cleanup_route.active ? kColGreen : kColBorder, 6);
        draw_round_box(hdc, right_bot, kColPanel, kColBorder, 6);

        // Left pane: Per-Region Completion Cards
        const auto summaries = compute_region_completion_summaries(snap_copy);
        draw_text_line(hdc, font_section_, RECT{left_rc.left + 12, left_rc.top + 8, left_rc.right - 12, left_rc.top + 28},
            tr(L"Region Completion", L"Regionen-Fortschritt", L"区域完成度"), kColText);
        int ry = left_rc.top + 32;
        const int card_h = 56;
        for (const auto& s : summaries) {
            if (ry + card_h > left_rc.bottom - 6) break;
            RECT crc{left_rc.left + 8, ry, left_rc.right - 8, ry + card_h - 4};
            const bool sel = (dash_region_filter_ == s.region);
            draw_round_box(hdc, crc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 5);
            add_hit(crc, kHitDashRegion, static_cast<int>(s.region));

            const CompletionCounter ov = s.overall();
            char pct_buf[32];
            std::snprintf(pct_buf, sizeof(pct_buf), "%.1f%% (%u/%u)", ov.percent(), ov.done, ov.total);
            draw_text_line(hdc, font_bold_, RECT{crc.left + 10, crc.top + 3, crc.right - 150, crc.top + 21},
                utf8_to_wide(region_display_name(s.region, cfg_copy.language)), sel ? kColText : kColText);
            draw_text_line(hdc, font_bold_, RECT{crc.right - 148, crc.top + 3, crc.right - 10, crc.top + 21},
                utf8_to_wide(pct_buf), ov.missing() == 0 && ov.total > 0 ? kColGreen : kColGold, DT_RIGHT);

            // Progress bar
            RECT bar_bg{crc.left + 10, crc.top + 23, crc.right - 10, crc.top + 30};
            fill_solid_rect(hdc, bar_bg, kColInputBg);
            const int fill_w = (ov.total > 0)
                ? static_cast<int>(static_cast<float>(bar_bg.right - bar_bg.left) * static_cast<float>(ov.done) / static_cast<float>(ov.total))
                : (bar_bg.right - bar_bg.left);
            if (fill_w > 0) {
                fill_solid_rect(hdc, RECT{bar_bg.left, bar_bg.top, bar_bg.left + fill_w, bar_bg.bottom},
                    ov.missing() == 0 ? kColGreen : kColBlue);
            }

            char detail_buf[128];
            const uint32_t poi_done = s.pois.done + s.mounts.done + s.factions.done + s.puzzles.done;
            const uint32_t poi_tot = s.pois.total + s.mounts.total + s.factions.total + s.puzzles.total;
            std::snprintf(detail_buf, sizeof(detail_buf), "Q:%u/%u  M:%u/%u  B:%u/%u  TP:%u/%u  POI:%u/%u",
                s.quests.done, s.quests.total, s.memories.done, s.memories.total,
                s.bounties.done, s.bounties.total, s.teleporters.done, s.teleporters.total,
                poi_done, poi_tot);
            draw_text_line(hdc, font_small_, RECT{crc.left + 10, crc.top + 32, crc.right - 10, crc.bottom - 2},
                utf8_to_wide(detail_buf), kColMuted);
            ry += card_h;
        }

        // Right top pane: Auto-Advancing Cleanup Route
        {
            const auto& cr = snap_copy.cleanup_route;
            std::wstring hdr = tr(L"Auto-Advancing Cleanup Route", L"Automatische 100%-Aufraeumroute", L"自动推进清理路线");
            hdr += cr.active ? tr(L"  [ACTIVE]", L"  [AKTIV]", L"  [运行中]") : tr(L"  [IDLE]", L"  [INAKTIV]", L"  [未启动]");
            draw_text_line(hdc, font_section_, RECT{right_top.left + 12, right_top.top + 8, right_top.right - 220, right_top.top + 28},
                hdr, cr.active ? kColGreen : kColText);

            RECT start_btn{right_top.right - 210, right_top.top + 8, right_top.right - 104, right_top.top + 32};
            draw_round_box(hdc, start_btn, cr.active ? kColBtnDanger : kColGreen, cr.active ? RGB(204, 72, 72) : kColBorder, 4);
            draw_text_line(hdc, font_bold_, start_btn,
                cr.active ? tr(L"Stop Route", L"Stoppen", L"停止路线") : tr(L"Start Route", L"Starten", L"开始路线"),
                cr.active ? kColText : RGB(14, 22, 18), DT_CENTER);
            add_hit(start_btn, kHitCleanupStartStop, 0);

            RECT skip_btn{right_top.right - 98, right_top.top + 8, right_top.right - 12, right_top.top + 32};
            draw_round_box(hdc, skip_btn, kColBtn, kColBorder, 4);
            draw_text_line(hdc, font_small_, skip_btn, tr(L"Skip Target", L"Ueberspr.", L"跳过目标"),
                cr.active ? kColText : kColDim, DT_CENTER);
            add_hit(skip_btn, kHitCleanupSkip, 0);

            // Category mask toggles (green = ON, muted dark = OFF)
            struct MaskPill { uint32_t bit; const wchar_t* en; const wchar_t* de; const wchar_t* zh; };
            const MaskPill mpills[5] = {
                {kCleanupMaskQuests, L"Quests", L"Quests", L"任务"},
                {kCleanupMaskMemories, L"Memories", L"Erinner.", L"记忆"},
                {kCleanupMaskBounties, L"Bounties", L"Kopfgeld", L"悬赏"},
                {kCleanupMaskTeleporters, L"Teleporters", L"Teleporter", L"传送点"},
                {kCleanupMaskPois, L"POIs/Know.", L"Orte/Wissen", L"地标/知识"},
            };
            int mx = right_top.left + 12;
            const int my = right_top.top + 38;
            for (const auto& mp : mpills) {
                const bool on = (dash_cleanup_mask_ & mp.bit) != 0u;
                RECT mrc{mx, my, mx + 98, my + 24};
                draw_round_box(hdc, mrc, on ? kColToggleOnBg : kColInputBg, on ? kColToggleOnBd : kColBorder, 4);
                std::wstring lbl = (on ? L"\x2713 " : L"") + tr(mp.en, mp.de, mp.zh);
                draw_text_line(hdc, font_small_, mrc, lbl, on ? kColGreen : kColDim, DT_CENTER);
                add_hit(mrc, kHitCleanupToggleMask, static_cast<int>(mp.bit));
                mx += 104;
            }

            if (cr.active && cr.has_target) {
                std::wstring line1 = tr(L"Current Target: ", L"Aktuelles Ziel: ", L"当前目标: ") +
                    L"[" + utf8_to_wide(cleanup_target_kind_display_name(cr.current_target.kind, cfg_copy.language)) + L"] " +
                    utf8_to_wide(cr.current_target.title);
                draw_text_line(hdc, font_bold_, RECT{right_top.left + 12, right_top.top + 70, right_top.right - 12, right_top.top + 92},
                    line1, kColGold);
                char info_buf[160];
                std::snprintf(info_buf, sizeof(info_buf), "%s %s  |  Remaining: %u  |  Completed this session: %u",
                    format_distance(cr.current_target.distance_m).c_str(),
                    cr.current_target.compass_dir.c_str(),
                    cr.remaining_count, cr.completed_in_session);
                draw_text_line(hdc, font_small_, RECT{right_top.left + 12, right_top.top + 94, right_top.right - 12, right_top.top + 114},
                    utf8_to_wide(info_buf), kColText);
                draw_text_line(hdc, font_small_, RECT{right_top.left + 12, right_top.top + 116, right_top.right - 12, right_top.bottom - 8},
                    tr(L"Automatically pins the nearest missing target on your compass and advances upon live discovery.",
                       L"Pinnt automatisch das naechste fehlende Ziel auf den Kompass und schaltet bei Entdeckung weiter.",
                       L"自动在罗盘上标记最近的未完成目标，并在实时完成或发现后自动切换下一个。"),
                    kColMuted);
            } else {
                draw_text_line(hdc, font_body_, RECT{right_top.left + 12, right_top.top + 72, right_top.right - 12, right_top.top + 96},
                    tr(L"Toggle categories above to filter the list below & Cleanup Route, then click Start Route.",
                       L"Kategorien oben filtern die Liste unten & Route, dann Starten klicken.",
                       L"上方开关实时筛选下方列表与自动路线，点击开始路线即可自动标记。"),
                    kColMuted);
                CleanupRouteTarget preview_t{};
                uint32_t preview_rem = 0;
                select_nearest_cleanup_target(snap_copy, dash_region_filter_, dash_cleanup_mask_, {}, preview_t, preview_rem);
                char st_buf[160];
                std::snprintf(st_buf, sizeof(st_buf), "%s: %s  |  Matching missing targets: %u",
                    tr_u8("Region", "Region", "区域"),
                    region_display_name(dash_region_filter_, cfg_copy.language),
                    preview_rem);
                draw_text_line(hdc, font_small_, RECT{right_top.left + 12, right_top.top + 100, right_top.right - 12, right_top.bottom - 8},
                    utf8_to_wide(st_buf), kColBlue);
            }
        }

        // Right bottom pane: Next Steps & Unlocks (filtered by category pills above) | All Categories
        {
            const int ky = right_bot.top + 8;
            RECT mode_guide_rc{right_bot.left + 10, ky, right_bot.left + 186, ky + 24};
            RECT mode_all_rc{right_bot.left + 192, ky, right_bot.left + 324, ky + 24};
            draw_round_box(hdc, mode_guide_rc, dash_sub_mode_ == 0 ? kColBtnAccent : kColCard,
                dash_sub_mode_ == 0 ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_bold_, mode_guide_rc,
                tr(L"Next Steps & Unlocks", L"Naechste Schritte", L"下一步与解锁"),
                dash_sub_mode_ == 0 ? kColText : kColMuted, DT_CENTER);
            add_hit(mode_guide_rc, kHitDashMode, 0);

            draw_round_box(hdc, mode_all_rc, dash_sub_mode_ == 1 ? kColBtnAccent : kColCard,
                dash_sub_mode_ == 1 ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_bold_, mode_all_rc,
                tr(L"All Categories", L"Alle Kategorien", L"全部分类"),
                dash_sub_mode_ == 1 ? kColText : kColMuted, DT_CENTER);
            add_hit(mode_all_rc, kHitDashMode, 1);

            if (dash_sub_mode_ == 0) {
                const std::string hint_str = build_region_progression_hint(snap_copy, dash_region_filter_, cfg_copy.language);
                RECT hint_rc{right_bot.left + 10, ky + 29, right_bot.right - 10, ky + 61};
                draw_round_box(hdc, hint_rc, kColInputBg, kColBorder, 4);
                draw_text_wrapped(hdc, font_small_, RECT{hint_rc.left + 8, hint_rc.top + 3, hint_rc.right - 8, hint_rc.bottom - 2},
                    utf8_to_wide(hint_str), kColBlue);

                cached_guide_items_ = build_progression_guide(snap_copy, dash_region_filter_, cfg_copy.language, dash_cleanup_mask_);
                const int list_top = ky + 66;
                const int row_h = 64;
                const int visible_rows = std::max<int>(1, static_cast<int>(right_bot.bottom - list_top - 6) / row_h);
                const int max_scroll = std::max(0, static_cast<int>(cached_guide_items_.size()) - visible_rows);
                dash_poi_scroll_ = std::clamp(dash_poi_scroll_, 0, max_scroll);
                draw_scrollbar(RECT{right_bot.right - 8, list_top, right_bot.right - 2, right_bot.bottom - 6},
                    dash_poi_scroll_, max_scroll, visible_rows, 6);

                if (cached_guide_items_.empty()) {
                    draw_text_line(hdc, font_body_, RECT{right_bot.left + 12, list_top + 10, right_bot.right - 12, list_top + 36},
                        tr(L"All tracked questlines and progression milestones in this region are complete!",
                           L"Alle verfolgten Questreihen und Meilensteine in dieser Region sind abgeschlossen!",
                           L"该区域所有已追踪的任务线与进度里程碑均已完成！"),
                        kColGreen);
                } else {
                    for (int r = 0; r < visible_rows; ++r) {
                        const size_t idx = static_cast<size_t>(dash_poi_scroll_ + r);
                        if (idx >= cached_guide_items_.size()) break;
                        const auto& g = cached_guide_items_[idx];
                        RECT rrc{right_bot.left + 10, list_top + r * row_h, right_bot.right - 10, list_top + (r + 1) * row_h - 4};
                        draw_round_box(hdc, rrc, kColCard, kColBorder, 4);

                        COLORREF badge_col = kColGold;
                        if (g.tier == ProgressionTier::ActiveQuestline) badge_col = kColGreen;
                        else if (g.tier == ProgressionTier::LockedPrerequisite) badge_col = RGB(230, 110, 96);
                        else if (g.is_sky_layer) badge_col = kColBlue;

                        const std::wstring badge_w = L"[" + utf8_to_wide(g.status_badge) + L"]";
                        draw_text_line(hdc, font_bold_, RECT{rrc.left + 8, rrc.top + 3, rrc.left + 84, rrc.top + 20},
                            badge_w, badge_col);

                        std::string title_line = g.title;
                        if (!g.questline_name.empty() && g.questline_name != g.title) {
                            title_line += "  (" + g.questline_name + ")";
                        }
                        draw_text_line(hdc, font_bold_, RECT{rrc.left + 88, rrc.top + 3, rrc.right - 216, rrc.top + 20},
                            utf8_to_wide(title_line), g.tier == ProgressionTier::LockedPrerequisite ? kColMuted : kColText);

                        draw_text_wrapped(hdc, font_small_, RECT{rrc.left + 8, rrc.top + 22, rrc.right - 76, rrc.bottom - 3},
                            utf8_to_wide(g.unlock_explanation),
                            g.tier == ProgressionTier::LockedPrerequisite ? kColGold : kColMuted);

                        if (g.has_coord) {
                            const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                                ? format_elevation_delta(snap_copy.player_y, g.y)
                                : std::string{};
                            std::wstring dstr = (g.distance_m >= 0.0f)
                                ? utf8_to_wide(format_distance(g.distance_m) + " " + g.compass_dir + elev)
                                : L"";
                            draw_text_line(hdc, font_small_, RECT{rrc.right - 214, rrc.top + 3, rrc.right - 74, rrc.top + 20},
                                dstr, g.is_sky_layer ? kColBlue : kColGold, DT_RIGHT);
                            RECT prc{rrc.right - 68, rrc.top + 14, rrc.right - 6, rrc.bottom - 14};
                            draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 4);
                            draw_text_line(hdc, font_small_, prc, tr(L"Pin", L"Pin", L"标记"), kColText, DT_CENTER);
                            add_hit(prc, kHitDashPinGuide, static_cast<int>(idx));
                        }
                    }
                }
            } else {
                const CompletionPoiKind kinds[6] = {
                    CompletionPoiKind::All, CompletionPoiKind::LandmarkPoi, CompletionPoiKind::KnowledgeBook,
                    CompletionPoiKind::MountTaming, CompletionPoiKind::Faction, CompletionPoiKind::WorldPuzzleChest
                };
                int kx = right_bot.left + 10;
                const int ky2 = ky + 29;
                for (int i = 0; i < 6; ++i) {
                    const bool sel = (dash_poi_kind_filter_ == kinds[i]);
                    const int kw = (i == 0) ? 44 : 70;
                    RECT krc{kx, ky2, kx + kw, ky2 + 24};
                    draw_round_box(hdc, krc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 4);
                    draw_text_line(hdc, font_small_, krc,
                        utf8_to_wide(completion_poi_kind_display_name(kinds[i], cfg_copy.language)),
                        sel ? kColText : kColMuted, DT_CENTER);
                    add_hit(krc, kHitDashPoiKind, static_cast<int>(kinds[i]));
                    kx += kw + 4;
                }
                RECT tog_rc{right_bot.right - 112, ky2, right_bot.right - 10, ky2 + 24};
                draw_round_box(hdc, tog_rc, dash_show_completed_ ? kColCardSel : kColCard, kColBorder, 4);
                draw_text_line(hdc, font_small_, tog_rc,
                    dash_show_completed_ ? tr(L"Show Done: ON", L"Erledigt: AN", L"显示已完成") : tr(L"Missing Only", L"Nur Fehlende", L"仅显示未完成"),
                    dash_show_completed_ ? kColGreen : kColGold, DT_CENTER);
                add_hit(tog_rc, kHitDashToggleCompleted, 0);

                // Search box
                RECT sbox{right_bot.left + 10, ky2 + 29, right_bot.right - 56, ky2 + 53};
                draw_round_box(hdc, sbox, kColInputBg, search_focused_ ? kColBorderAcc : kColBorder, 4);
                std::wstring s_disp = dash_search_utf8_.empty()
                    ? tr(L"Filter POIs, books, mounts, factions, puzzles...", L"Orte, Buecher, Reittiere, Fraktionen filtern...", L"筛选地标、书籍、坐骑、阵营、谜题...")
                    : utf8_to_wide(dash_search_utf8_);
                draw_text_line(hdc, font_small_, RECT{sbox.left + 8, sbox.top, sbox.right - 8, sbox.bottom},
                    s_disp, dash_search_utf8_.empty() ? kColDim : kColText);
                add_hit(sbox, kHitSearchBox, 0);
                RECT clr_rc{sbox.right + 4, sbox.top, right_bot.right - 10, sbox.bottom};
                draw_round_box(hdc, clr_rc, kColBtn, kColBorder, 4);
                draw_text_line(hdc, font_small_, clr_rc, L"X", kColMuted, DT_CENTER);
                add_hit(clr_rc, kHitSearchClear, 0);

                filtered_poi_indices_ = filter_and_sort_completion_pois(
                    snap_copy.completion_pois, dash_region_filter_, dash_poi_kind_filter_,
                    dash_show_completed_, dash_search_utf8_);
                const int list_top = ky2 + 58;
                const int row_h = 36;
                const int visible_rows = std::max<int>(1, static_cast<int>(right_bot.bottom - list_top - 6) / row_h);
                const int max_scroll = std::max(0, static_cast<int>(filtered_poi_indices_.size()) - visible_rows);
                dash_poi_scroll_ = std::clamp(dash_poi_scroll_, 0, max_scroll);
                draw_scrollbar(RECT{right_bot.right - 8, list_top, right_bot.right - 2, right_bot.bottom - 6},
                    dash_poi_scroll_, max_scroll, visible_rows, 6);

                if (filtered_poi_indices_.empty()) {
                    draw_text_line(hdc, font_body_, RECT{right_bot.left + 12, list_top + 10, right_bot.right - 12, list_top + 36},
                        tr(L"No matching completion entries in this filter.", L"Keine passenden Eintraege in diesem Filter.", L"当前筛选条件下无匹配条目。"),
                        kColMuted);
                } else {
                    for (int r = 0; r < visible_rows; ++r) {
                        const size_t idx = static_cast<size_t>(dash_poi_scroll_ + r);
                        if (idx >= filtered_poi_indices_.size()) break;
                        const auto& p = snap_copy.completion_pois[filtered_poi_indices_[idx]];
                        RECT rrc{right_bot.left + 10, list_top + r * row_h, right_bot.right - 10, list_top + (r + 1) * row_h - 4};
                        draw_round_box(hdc, rrc, kColCard, kColBorder, 4);

                        const std::wstring badge = p.is_completed ? tr(L"[DONE]", L"[OK]", L"[完成]") : tr(L"[OPEN]", L"[OFFEN]", L"[未完成]");
                        draw_text_line(hdc, font_bold_, RECT{rrc.left + 8, rrc.top, rrc.left + 64, rrc.bottom},
                            badge, p.is_completed ? kColGreen : kColGold);
                        draw_text_line(hdc, font_bold_, RECT{rrc.left + 68, rrc.top + 1, rrc.right - 216, rrc.top + 17},
                            utf8_to_wide(p.title), kColText);
                        std::string sub = std::string(completion_poi_kind_display_name(p.kind, cfg_copy.language));
                        if (!p.subtitle.empty()) sub += "  -  " + p.subtitle;
                        if (p.has_coord && p.y > 1200.0f) sub += "  [Sky / Abyss Layer]";
                        draw_text_line(hdc, font_small_, RECT{rrc.left + 68, rrc.top + 17, rrc.right - 216, rrc.bottom - 1},
                            utf8_to_wide(sub), kColMuted);

                        if (p.has_coord) {
                            const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                                ? format_elevation_delta(snap_copy.player_y, p.y)
                                : std::string{};
                            std::wstring dstr = (p.distance_m >= 0.0f)
                                ? utf8_to_wide(format_distance(p.distance_m) + " " + p.compass_dir + elev)
                                : L"";
                            draw_text_line(hdc, font_small_, RECT{rrc.right - 216, rrc.top, rrc.right - 74, rrc.bottom},
                                dstr, (p.y > 1200.0f) ? kColBlue : kColGold, DT_RIGHT);
                            RECT prc{rrc.right - 68, rrc.top + 4, rrc.right - 6, rrc.bottom - 4};
                            draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 4);
                            draw_text_line(hdc, font_small_, prc, tr(L"Pin", L"Pin", L"标记"), kColText, DT_CENTER);
                            add_hit(prc, kHitDashPinPoi, 0, p.unique_id);
                        }
                    }
                }
            }
        }
    } else if (active_tab_ == 6) {
        // Tab 6: Dedicated Puzzles & Abyss Section Unlocks Guide
        RECT panel_rc{kPad, body_y, kWinWidth - kPad, body_y + body_h};
        draw_round_box(hdc, panel_rc, kColPanel, kColBorder, 6);

        // Region pills + Show Done / Missing Only toggle
        const WorldRegion pregs[7] = {
            WorldRegion::All, WorldRegion::Hernand, WorldRegion::Pailune,
            WorldRegion::Demeniss, WorldRegion::Delesyia, WorldRegion::CrimsonDesert, WorldRegion::Abyss
        };
        int rx = panel_rc.left + 12;
        const int ry = panel_rc.top + 10;
        for (int i = 0; i < 7; ++i) {
            const bool sel = (puzzle_region_filter_ == pregs[i]);
            const int rw = (i == 0) ? 46 : (i == 5 ? 110 : 82);
            RECT rrc{rx, ry, rx + rw, ry + 24};
            draw_round_box(hdc, rrc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, rrc, utf8_to_wide(region_display_name(pregs[i], cfg_copy.language)),
                sel ? kColText : kColMuted, DT_CENTER);
            add_hit(rrc, kHitPuzzleRegion, static_cast<int>(pregs[i]));
            rx += rw + 5;
        }
        RECT ptog_rc{panel_rc.right - 134, ry, panel_rc.right - 12, ry + 24};
        draw_round_box(hdc, ptog_rc, puzzle_show_completed_ ? kColCardSel : kColCard, kColBorder, 4);
        draw_text_line(hdc, font_small_, ptog_rc,
            puzzle_show_completed_ ? tr(L"Show Done: ON", L"Erledigt: AN", L"显示已完成") : tr(L"Missing Only", L"Nur Fehlende", L"仅显示未完成"),
            puzzle_show_completed_ ? kColGreen : kColGold, DT_CENTER);
        add_hit(ptog_rc, kHitPuzzleToggleCompleted, 0);

        // Abyss Section Unlock Guide Banner
        RECT guide_rc{panel_rc.left + 12, ry + 32, panel_rc.right - 12, ry + 84};
        draw_round_box(hdc, guide_rc, kColInputBg, RGB(60, 118, 168), 5);
        draw_text_line(hdc, font_bold_, RECT{guide_rc.left + 10, guide_rc.top + 4, guide_rc.right - 10, guide_rc.top + 20},
            tr(L"How to Unlock Abyss Sections & Sky Islands", L"So schaltest du Abyss-Abschnitte & Himmelsinseln frei", L"深渊区域与天空岛解锁方法"),
            kColBlue);
        draw_text_wrapped(hdc, font_small_, RECT{guide_rc.left + 10, guide_rc.top + 21, guide_rc.right - 10, guide_rc.bottom - 3},
            tr(L"1) Press Middle Mouse / R3 on World Map to toggle the Sky Layer.  2) Enter each Abyss cluster through its ground Spire gate (late clusters unlock via Main Story).  3) Hold Axiom Force (TAB / L3) to grab and rotate blue pillars until they lock blue and activate the Skybridge portal.  4) Clear each island's Restoration puzzle for an Abyss Artifact & permanent fast-travel point.",
               L"1) Mausrad / R3 auf Weltkarte fuer Himmelsschicht.  2) Betritt neue Abyss-Cluster ueber Boden-Turmtore (spaete Sektionen per Hauptstory).  3) Halte Axiom-Kraft (TAB / L3) an blauen Saeulen bis sie blau einrasten fuer die Himmelsbruecke.  4) Loese Insel-Raetsel fuer Abyss-Artefakte & Schnellreise.",
               L"1) 世界地图按鼠标中键 / R3 切换天空层。  2) 通过地面尖塔传送门进入各深渊集群（后期区域随主线解锁）。  3) 按住原力（TAB / L3）旋转蓝色石柱直至锁定发蓝以开启天桥。  4) 完成空岛复原谜题获取深渊神器与永久传送点。"),
            kColText);

        // Category pills + Search box
        struct PuzCatPill { PuzzleGuideCategory cat; const wchar_t* en; const wchar_t* de; const wchar_t* zh; int w; };
        const PuzCatPill ppills[5] = {
            {PuzzleGuideCategory::All,              L"All",              L"Alle",       L"全部", 48},
            {PuzzleGuideCategory::AbyssUnlock,      L"Abyss & Spires",   L"Abyss",      L"深渊与尖塔", 104},
            {PuzzleGuideCategory::StatueRuin,       L"Statues & Ruins",  L"Statuen",    L"雕像与遗迹", 108},
            {PuzzleGuideCategory::BrazierElemental, L"Braziers & Fire",  L"Feuersch.",  L"火盆与元素", 108},
            {PuzzleGuideCategory::ChestMechanism,   L"Chests & Locks",   L"Truhen",     L"宝箱与机关", 104},
        };
        int px = panel_rc.left + 12;
        const int py = ry + 92;
        for (const auto& pp : ppills) {
            const bool sel = (dash_puzzle_cat_ == pp.cat);
            RECT prc{px, py, px + pp.w, py + 24};
            draw_round_box(hdc, prc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, prc, tr(pp.en, pp.de, pp.zh), sel ? kColText : kColMuted, DT_CENTER);
            add_hit(prc, kHitDashPuzzleCat, static_cast<int>(pp.cat));
            px += pp.w + 5;
        }

        RECT sbox{px + 4, py, panel_rc.right - 56, py + 24};
        draw_round_box(hdc, sbox, kColInputBg, search_focused_ ? kColBorderAcc : kColBorder, 4);
        std::wstring s_disp = puzzle_search_utf8_.empty()
            ? tr(L"Filter puzzles, ruins, or Abyss spots...", L"Raetsel, Ruinen oder Abyss filtern...", L"筛选谜题、遗迹或深渊地点...")
            : utf8_to_wide(puzzle_search_utf8_);
        draw_text_line(hdc, font_small_, RECT{sbox.left + 8, sbox.top, sbox.right - 8, sbox.bottom},
            s_disp, puzzle_search_utf8_.empty() ? kColDim : kColText);
        add_hit(sbox, kHitSearchBox, 0);
        RECT clr_rc{sbox.right + 4, sbox.top, panel_rc.right - 12, sbox.bottom};
        draw_round_box(hdc, clr_rc, kColBtn, kColBorder, 4);
        draw_text_line(hdc, font_small_, clr_rc, L"X", kColMuted, DT_CENTER);
        add_hit(clr_rc, kHitSearchClear, 0);

        auto raw_puzzles = build_puzzle_and_abyss_guide(
            snap_copy, puzzle_region_filter_, dash_puzzle_cat_, puzzle_show_completed_, cfg_copy.language);
        cached_puzzle_items_.clear();
        cached_puzzle_items_.reserve(raw_puzzles.size());
        for (auto& item : raw_puzzles) {
            if (!puzzle_search_utf8_.empty()) {
                auto ci_has = [](std::string_view hay, std::string_view needle) {
                    if (needle.empty()) return true;
                    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                        [](char a, char b) {
                            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                        });
                    return it != hay.end();
                };
                if (!ci_has(item.title, puzzle_search_utf8_) && !ci_has(item.solution_text, puzzle_search_utf8_)) {
                    continue;
                }
            }
            cached_puzzle_items_.push_back(std::move(item));
        }

        const int list_top = py + 32;
        const int row_h = 62;
        const int visible_rows = std::max<int>(1, static_cast<int>(panel_rc.bottom - list_top - 8) / row_h);
        const int max_scroll = std::max(0, static_cast<int>(cached_puzzle_items_.size()) - visible_rows);
        puzzle_scroll_ = std::clamp(puzzle_scroll_, 0, max_scroll);
        draw_scrollbar(RECT{panel_rc.right - 9, list_top, panel_rc.right - 2, panel_rc.bottom - 8},
            puzzle_scroll_, max_scroll, visible_rows, 7);

        if (cached_puzzle_items_.empty()) {
            draw_text_line(hdc, font_body_, RECT{panel_rc.left + 14, list_top + 12, panel_rc.right - 14, list_top + 40},
                tr(L"No matching puzzles or Abyss entries in this filter.",
                   L"Keine passenden Raetsel oder Abyss-Eintraege in diesem Filter.",
                   L"当前筛选条件下无匹配的谜题或深渊条目。"),
                kColMuted);
        } else {
            for (int r = 0; r < visible_rows; ++r) {
                const size_t idx = static_cast<size_t>(puzzle_scroll_ + r);
                if (idx >= cached_puzzle_items_.size()) break;
                const auto& p = cached_puzzle_items_[idx];
                RECT rrc{panel_rc.left + 12, list_top + r * row_h, panel_rc.right - 12, list_top + (r + 1) * row_h - 4};
                draw_round_box(hdc, rrc, kColCard, kColBorder, 5);

                COLORREF bcol = kColGold;
                if (p.is_completed) bcol = kColGreen;
                else if (p.is_sky_layer) bcol = kColBlue;
                const std::wstring bw = L"[" + utf8_to_wide(p.badge) + L"]";
                draw_text_line(hdc, font_bold_, RECT{rrc.left + 10, rrc.top + 3, rrc.left + 88, rrc.top + 20}, bw, bcol);

                std::string tline = p.title + "  -  " + region_display_name(p.region, cfg_copy.language);
                draw_text_line(hdc, font_bold_, RECT{rrc.left + 92, rrc.top + 3, rrc.right - 220, rrc.top + 20},
                    utf8_to_wide(tline), kColText);
                draw_text_wrapped(hdc, font_small_, RECT{rrc.left + 10, rrc.top + 22, rrc.right - 88, rrc.bottom - 3},
                    utf8_to_wide(p.solution_text), kColMuted);

                if (p.has_coord) {
                    const std::string elev = is_coord_nonzero(snap_copy.player_x, snap_copy.player_y, snap_copy.player_z)
                        ? format_elevation_delta(snap_copy.player_y, p.y)
                        : std::string{};
                    std::wstring dstr = (p.distance_m >= 0.0f)
                        ? utf8_to_wide(format_distance(p.distance_m) + " " + p.compass_dir + elev)
                        : L"";
                    draw_text_line(hdc, font_bold_, RECT{rrc.right - 216, rrc.top + 3, rrc.right - 86, rrc.top + 20},
                        dstr, p.is_sky_layer ? kColBlue : kColGold, DT_RIGHT);
                    RECT prc{rrc.right - 78, rrc.top + 14, rrc.right - 8, rrc.bottom - 14};
                    draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 4);
                    draw_text_line(hdc, font_small_, prc, tr(L"Pin", L"Pin", L"标记"), kColText, DT_CENTER);
                    add_hit(prc, kHitDashPinPuzzle, static_cast<int>(idx));
                }
            }
        }
    } else if (active_tab_ == 7) {
        // Tab 7: Nearby Vendors Directory (Categorized Inventory) + Nearest-First Item Search
        RECT panel_rc{kPad, body_y, kWinWidth - kPad, body_y + body_h};
        draw_round_box(hdc, panel_rc, kColPanel, kColBorder, 6);

        // Region pills + Buyable Only toggle
        const WorldRegion vregs[7] = {
            WorldRegion::All, WorldRegion::Hernand, WorldRegion::Pailune,
            WorldRegion::Demeniss, WorldRegion::Delesyia, WorldRegion::CrimsonDesert, WorldRegion::Abyss
        };
        int vx = panel_rc.left + 12;
        const int vy = panel_rc.top + 10;
        for (int i = 0; i < 7; ++i) {
            const bool sel = (vendor_region_filter_ == vregs[i]);
            const int vw = (i == 0) ? 46 : (i == 5 ? 110 : 82);
            RECT vrc{vx, vy, vx + vw, vy + 24};
            draw_round_box(hdc, vrc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 4);
            draw_text_line(hdc, font_small_, vrc, utf8_to_wide(region_display_name(vregs[i], cfg_copy.language)),
                sel ? kColText : kColMuted, DT_CENTER);
            add_hit(vrc, kHitVendorRegion, static_cast<int>(vregs[i]));
            vx += vw + 5;
        }
        RECT buy_rc{panel_rc.right - 134, vy, panel_rc.right - 12, vy + 24};
        draw_round_box(hdc, buy_rc, vendor_buyable_only_ ? kColCardSel : kColCard, kColBorder, 4);
        draw_text_line(hdc, font_small_, buy_rc,
            vendor_buyable_only_ ? tr(L"Buyable Only", L"Nur Kaufbar", L"仅可购买") : tr(L"Buy + Sell", L"Kauf + Verkauf", L"购买 + 出售"),
            vendor_buyable_only_ ? kColGreen : kColBlue, DT_CENTER);
        add_hit(buy_rc, kHitVendorToggleBuyable, 0);

        // Search input
        RECT sbox{panel_rc.left + 12, vy + 32, panel_rc.right - 64, vy + 58};
        draw_round_box(hdc, sbox, kColInputBg, search_focused_ ? kColBorderAcc : kColBorder, 4);
        std::wstring s_disp = vendor_search_utf8_.empty()
            ? tr(L"Search any item to find the nearest vendor (e.g. Arrow, Iron, Plate)...",
                 L"Item suchen, um den naechsten Haendler zu finden (z.B. Pfeil, Eisen)...",
                 L"搜索任意物品以查找最近的可购买商人（如箭矢、铁矿等）...")
            : utf8_to_wide(vendor_search_utf8_);
        draw_text_line(hdc, font_body_, RECT{sbox.left + 10, sbox.top, sbox.right - 10, sbox.bottom},
            s_disp, vendor_search_utf8_.empty() ? kColDim : kColText);
        add_hit(sbox, kHitSearchBox, 0);
        RECT clr_rc{sbox.right + 6, sbox.top, panel_rc.right - 12, sbox.bottom};
        draw_round_box(hdc, clr_rc, kColBtn, kColBorder, 4);
        draw_text_line(hdc, font_small_, clr_rc, L"X", kColMuted, DT_CENTER);
        add_hit(clr_rc, kHitSearchClear, 0);

        const VendorItemCategory vcats[6] = {
            VendorItemCategory::All, VendorItemCategory::WeaponsGear, VendorItemCategory::ConsumablesFood,
            VendorItemCategory::MaterialsCrafting, VendorItemCategory::MountsTransport, VendorItemCategory::SpecialMisc
        };

        if (vendor_search_utf8_.empty()) {
            // Mode A: Master-Detail Nearby Vendors Directory + Selected Vendor Categorized Inventory
            const auto dir = build_vendor_directory(snap_copy.vendor_offers, vendor_region_filter_, vendor_buyable_only_);
            const VendorDirectoryEntry* sel_vendor = nullptr;
            for (const auto& d : dir) {
                if (d.npc_sched_idx == selected_vendor_npc_) {
                    sel_vendor = &d;
                    break;
                }
            }
            if (!sel_vendor && !dir.empty()) {
                selected_vendor_npc_ = dir[0].npc_sched_idx;
                sel_vendor = &dir[0];
            }

            RECT left_pane{panel_rc.left + 12, vy + 66, panel_rc.left + 372, panel_rc.bottom - 10};
            RECT right_pane{left_pane.right + 10, vy + 66, panel_rc.right - 12, panel_rc.bottom - 10};
            draw_round_box(hdc, left_pane, kColInputBg, kColBorder, 5);
            draw_round_box(hdc, right_pane, kColInputBg, kColBorder, 5);

            char hdr_buf[96];
            std::snprintf(hdr_buf, sizeof(hdr_buf), "Nearby Vendors (%zu)", dir.size());
            draw_text_line(hdc, font_bold_, RECT{left_pane.left + 10, left_pane.top + 6, left_pane.right - 10, left_pane.top + 24},
                utf8_to_wide(hdr_buf), kColText);

            const int dir_top = left_pane.top + 28;
            const int dir_row_h = 44;
            const int dir_vis = std::max<int>(1, static_cast<int>(left_pane.bottom - dir_top - 4) / dir_row_h);
            const int dir_max = std::max(0, static_cast<int>(dir.size()) - dir_vis);
            vendor_dir_scroll_ = std::clamp(vendor_dir_scroll_, 0, dir_max);
            draw_scrollbar(RECT{left_pane.right - 6, dir_top, left_pane.right - 1, left_pane.bottom - 4},
                vendor_dir_scroll_, dir_max, dir_vis, 8);

            if (dir.empty()) {
                draw_text_line(hdc, font_small_, RECT{left_pane.left + 10, dir_top + 8, left_pane.right - 10, dir_top + 32},
                    tr(L"No vendors match this region filter.", L"Keine Haendler in dieser Region.", L"当前区域无匹配商人。"),
                    kColMuted);
            } else {
                for (int r = 0; r < dir_vis; ++r) {
                    const size_t idx = static_cast<size_t>(vendor_dir_scroll_ + r);
                    if (idx >= dir.size()) break;
                    const auto& d = dir[idx];
                    const bool is_sel = (d.npc_sched_idx == selected_vendor_npc_);
                    RECT crc{left_pane.left + 6, dir_top + r * dir_row_h, left_pane.right - 6, dir_top + (r + 1) * dir_row_h - 4};
                    draw_round_box(hdc, crc, is_sel ? kColCardSel : kColCard, is_sel ? kColBorderAcc : kColBorder, 4);
                    add_hit(crc, kHitVendorSelectNpc, 0, d.npc_sched_idx);

                    draw_text_line(hdc, font_bold_, RECT{crc.left + 8, crc.top + 2, crc.right - 68, crc.top + 19},
                        utf8_to_wide(d.merchant_name), kColText);
                    char sub_buf[160];
                    if (d.has_coord && d.distance_m >= 0.0f) {
                        std::snprintf(sub_buf, sizeof(sub_buf), "%s %s  -  %u items  -  %s",
                            format_distance(d.distance_m).c_str(), d.compass_dir.c_str(),
                            vendor_buyable_only_ ? d.buyable_count : d.total_count,
                            d.merchant_role.empty() ? region_display_name(d.region, cfg_copy.language) : d.merchant_role.c_str());
                    } else {
                        std::snprintf(sub_buf, sizeof(sub_buf), "%u items  -  %s",
                            vendor_buyable_only_ ? d.buyable_count : d.total_count,
                            d.merchant_role.empty() ? region_display_name(d.region, cfg_copy.language) : d.merchant_role.c_str());
                    }
                    draw_text_line(hdc, font_small_, RECT{crc.left + 8, crc.top + 20, crc.right - 68, crc.bottom - 2},
                        utf8_to_wide(sub_buf), d.has_coord ? kColGold : kColMuted);

                    if (d.has_coord) {
                        RECT prc{crc.right - 56, crc.top + 8, crc.right - 6, crc.bottom - 8};
                        draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 4);
                        draw_text_line(hdc, font_small_, prc, tr(L"Pin", L"Pin", L"标记"), kColText, DT_CENTER);
                        add_hit(prc, kHitVendorPinNpc, 0, d.npc_sched_idx);
                    }
                }
            }

            // Right pane: Selected vendor's categorized inventory
            if (sel_vendor) {
                std::string vhdr = sel_vendor->merchant_name;
                if (!sel_vendor->merchant_role.empty() && sel_vendor->merchant_role != sel_vendor->merchant_name) {
                    vhdr += "  -  " + sel_vendor->merchant_role;
                }
                draw_text_line(hdc, font_bold_, RECT{right_pane.left + 10, right_pane.top + 6, right_pane.right - 106, right_pane.top + 24},
                    utf8_to_wide(vhdr), kColText);
                if (sel_vendor->has_coord) {
                    RECT pin_v{right_pane.right - 98, right_pane.top + 5, right_pane.right - 8, right_pane.top + 27};
                    draw_round_box(hdc, pin_v, kColBtnAccent, kColBorderAcc, 4);
                    draw_text_line(hdc, font_small_, pin_v, tr(L"Pin Vendor", L"Haendler", L"标记商人"), kColText, DT_CENTER);
                    add_hit(pin_v, kHitVendorPinNpc, 0, sel_vendor->npc_sched_idx);
                }

                // Category pills
                int cx = right_pane.left + 8;
                const int cy = right_pane.top + 32;
                for (int i = 0; i < 6; ++i) {
                    const bool sel = (vendor_category_filter_ == vcats[i]);
                    const int cw = (i == 0) ? 44 : 80;
                    RECT crc{cx, cy, cx + cw, cy + 22};
                    draw_round_box(hdc, crc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 4);
                    draw_text_line(hdc, font_small_, crc,
                        utf8_to_wide(vendor_item_category_label(vcats[i], cfg_copy.language)),
                        sel ? kColText : kColMuted, DT_CENTER);
                    add_hit(crc, kHitVendorCategory, static_cast<int>(vcats[i]));
                    cx += cw + 4;
                }

                filtered_vendor_indices_ = filter_and_sort_vendor_offers(
                    snap_copy.vendor_offers, vendor_region_filter_, vendor_buyable_only_,
                    "", vendor_category_filter_, sel_vendor->npc_sched_idx);

                const int ilist_top = cy + 28;
                const int irow_h = 34;
                const int ivis = std::max<int>(1, static_cast<int>(right_pane.bottom - ilist_top - 4) / irow_h);
                const int imax = std::max(0, static_cast<int>(filtered_vendor_indices_.size()) - ivis);
                vendor_scroll_ = std::clamp(vendor_scroll_, 0, imax);
                draw_scrollbar(RECT{right_pane.right - 7, ilist_top, right_pane.right - 1, right_pane.bottom - 4},
                    vendor_scroll_, imax, ivis, 9);

                if (filtered_vendor_indices_.empty()) {
                    draw_text_line(hdc, font_small_, RECT{right_pane.left + 10, ilist_top + 10, right_pane.right - 10, ilist_top + 34},
                        tr(L"No items in this category for the selected vendor.", L"Keine Items in dieser Kategorie.", L"该商人在当前分类下无商品。"),
                        kColMuted);
                } else {
                    for (int r = 0; r < ivis; ++r) {
                        const size_t idx = static_cast<size_t>(vendor_scroll_ + r);
                        if (idx >= filtered_vendor_indices_.size()) break;
                        const auto& v = snap_copy.vendor_offers[filtered_vendor_indices_[idx]];
                        RECT irc{right_pane.left + 8, ilist_top + r * irow_h, right_pane.right - 8, ilist_top + (r + 1) * irow_h - 4};
                        draw_round_box(hdc, irc, kColCard, kColBorder, 4);

                        const auto icat = classify_vendor_item_category(v.item_internal, v.item_name, v.merchant_role);
                        draw_text_line(hdc, font_bold_, RECT{irc.left + 8, irc.top, irc.right - 196, irc.bottom},
                            utf8_to_wide(v.item_name), kColText);
                        draw_text_line(hdc, font_small_, RECT{irc.right - 192, irc.top, irc.right - 116, irc.bottom},
                            utf8_to_wide(vendor_item_category_label(icat, cfg_copy.language)), kColBlue, DT_CENTER);
                        draw_text_line(hdc, font_small_, RECT{irc.right - 112, irc.top, irc.right - 8, irc.bottom},
                            utf8_to_wide(v.unlock_hint), v.max_stock > 0 ? kColGold : kColGreen, DT_RIGHT);
                    }
                }
            }
        } else {
            // Mode B: Item Search — Nearest Available Vendor First
            int cx = panel_rc.left + 12;
            const int cy = vy + 64;
            for (int i = 0; i < 6; ++i) {
                const bool sel = (vendor_category_filter_ == vcats[i]);
                const int cw = (i == 0) ? 46 : 84;
                RECT crc{cx, cy, cx + cw, cy + 22};
                draw_round_box(hdc, crc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 4);
                draw_text_line(hdc, font_small_, crc,
                    utf8_to_wide(vendor_item_category_label(vcats[i], cfg_copy.language)),
                    sel ? kColText : kColMuted, DT_CENTER);
                add_hit(crc, kHitVendorCategory, static_cast<int>(vcats[i]));
                cx += cw + 5;
            }

            filtered_vendor_indices_ = filter_and_sort_vendor_offers(
                snap_copy.vendor_offers, vendor_region_filter_, vendor_buyable_only_,
                vendor_search_utf8_, vendor_category_filter_);

            char cnt_buf[128];
            std::snprintf(cnt_buf, sizeof(cnt_buf), "Nearest available matches: %zu",
                filtered_vendor_indices_.size());
            draw_text_line(hdc, font_small_, RECT{cx + 8, cy, panel_rc.right - 12, cy + 22},
                utf8_to_wide(cnt_buf), kColGold, DT_RIGHT);

            const int list_top = cy + 28;
            const int row_h = 42;
            const int visible_rows = std::max<int>(1, static_cast<int>(panel_rc.bottom - list_top - 8) / row_h);
            const int max_scroll = std::max(0, static_cast<int>(filtered_vendor_indices_.size()) - visible_rows);
            vendor_scroll_ = std::clamp(vendor_scroll_, 0, max_scroll);
            draw_scrollbar(RECT{panel_rc.right - 9, list_top, panel_rc.right - 2, panel_rc.bottom - 8},
                vendor_scroll_, max_scroll, visible_rows, 9);

            if (filtered_vendor_indices_.empty()) {
                draw_text_line(hdc, font_body_, RECT{panel_rc.left + 14, list_top + 12, panel_rc.right - 14, list_top + 40},
                    tr(L"No matching vendor offers found. Try a shorter item or merchant name.",
                       L"Keine passenden Haendler-Angebote gefunden.",
                       L"未找到匹配的商人商品。"),
                    kColMuted);
            } else {
                for (int r = 0; r < visible_rows; ++r) {
                    const size_t idx = static_cast<size_t>(vendor_scroll_ + r);
                    if (idx >= filtered_vendor_indices_.size()) break;
                    const auto& v = snap_copy.vendor_offers[filtered_vendor_indices_[idx]];
                    RECT rrc{panel_rc.left + 12, list_top + r * row_h, panel_rc.right - 12, list_top + (r + 1) * row_h - 4};
                    draw_round_box(hdc, rrc, kColCard, kColBorder, 5);

                    draw_text_line(hdc, font_bold_, RECT{rrc.left + 10, rrc.top + 2, rrc.left + 320, rrc.top + 20},
                        utf8_to_wide(v.item_name), kColText);
                    std::string mline = v.merchant_name;
                    if (!v.merchant_role.empty() && v.merchant_role != v.merchant_name) {
                        mline += " (" + v.merchant_role + ")";
                    }
                    mline += "  -  ";
                    mline += region_display_name(v.region, cfg_copy.language);
                    draw_text_line(hdc, font_small_, RECT{rrc.left + 10, rrc.top + 20, rrc.right - 260, rrc.bottom - 2},
                        utf8_to_wide(mline), kColMuted);

                    draw_text_line(hdc, font_small_, RECT{rrc.left + 330, rrc.top + 2, rrc.right - 200, rrc.top + 20},
                        utf8_to_wide(v.unlock_hint), v.max_stock > 0 ? kColGold : kColGreen);

                    if (v.has_coord) {
                        std::wstring dstr = (v.distance_m >= 0.0f)
                            ? utf8_to_wide(format_distance(v.distance_m) + " " + v.compass_dir)
                            : L"";
                        draw_text_line(hdc, font_bold_, RECT{rrc.right - 196, rrc.top, rrc.right - 88, rrc.bottom},
                            dstr, kColGold, DT_RIGHT);
                        RECT prc{rrc.right - 80, rrc.top + 7, rrc.right - 8, rrc.bottom - 7};
                        draw_round_box(hdc, prc, kColBtnAccent, kColBorderAcc, 4);
                        draw_text_line(hdc, font_small_, prc, tr(L"Pin", L"Pin", L"标记"), kColText, DT_CENTER);
                        add_hit(prc, kHitVendorPin, 0, v.npc_sched_idx, v.item_idx);
                    }
                }
            }
        }
    } else if (active_tab_ == 9) {
        // Tab 9: Mounts & ELI5 Unlock Guide
        cached_mount_items_ = build_mount_unlock_guide(
            snap_copy, mount_cat_filter_, mount_search_utf8_, cfg_copy.language);

        // Top filter row: category pills + search box
        struct MountCatBtn { MountGuideCategory cat; const wchar_t* en; const wchar_t* de; const wchar_t* zh; int w; };
        const MountCatBtn mcats[5] = {
            {MountGuideCategory::All, L"All (14)", L"Alle (14)", L"全部 (14)", 72},
            {MountGuideCategory::FlyingAndMech, L"Flying & Mech", L"Flug & Mech", L"飞行与机甲", 108},
            {MountGuideCategory::LegendaryHorses, L"Leg. Horses", L"Leg. Pferde", L"传奇马匹", 98},
            {MountGuideCategory::LegendaryBeasts, L"Leg. Beasts", L"Leg. Bestien", L"传奇巨兽", 98},
            {MountGuideCategory::SpecialAndWild, L"Special & Wild", L"Spezial", L"特殊坐骑", 104},
        };
        int mx = kPad;
        const int my = body_y;
        for (const auto& mc : mcats) {
            RECT rc{mx, my, mx + mc.w, my + 24};
            const bool active = (mount_cat_filter_ == mc.cat);
            draw_round_box(hdc, rc, active ? kColBtnAccent : kColCard, active ? kColBorderAcc : kColBorder, 5, is_hovered(rc));
            draw_text_line(hdc, active ? font_bold_ : font_small_, rc, tr(mc.en, mc.de, mc.zh), active ? kColText : kColMuted, DT_CENTER);
            add_hit(rc, kHitMountCategory, static_cast<int>(mc.cat));
            mx += mc.w + 6;
        }

        // Search input box on the right of the category pills
        const int search_left = mx + 6;
        const int search_right = kWinWidth - kPad - 32;
        if (search_right > search_left + 80) {
            RECT sbox{search_left, my, search_right, my + 24};
            draw_round_box(hdc, sbox, kColInputBg, search_focused_ ? kColBorderAcc : kColBorder, 5);
            std::wstring stxt = mount_search_utf8_.empty()
                ? tr(L"Filter mounts (Wyvern, ATAG, Royler...)", L"Reittier suchen (Wyvern, ATAG, Royler...)", L"搜索坐骑（飞龙、机甲、传奇马...）")
                : utf8_to_wide(mount_search_utf8_);
            draw_text_line(hdc, font_small_, RECT{sbox.left + 8, sbox.top, sbox.right - 8, sbox.bottom},
                stxt, mount_search_utf8_.empty() ? kColDim : kColText);
            add_hit(sbox, kHitSearchBox);

            RECT sclear{search_right + 4, my, kWinWidth - kPad, my + 24};
            draw_round_box(hdc, sclear, kColCard, kColBorder, 5, is_hovered(sclear));
            draw_text_line(hdc, font_small_, sclear, L"X", kColMuted, DT_CENTER);
            add_hit(sclear, kHitSearchClear);
        }

        const int content_y = my + 32;
        const int content_h = body_h - 32;
        const int left_w = 340;
        RECT list_panel{kPad, content_y, kPad + left_w, content_y + content_h};
        RECT detail_panel{list_panel.right + 12, content_y, kWinWidth - kPad, content_y + content_h};
        draw_round_box(hdc, list_panel, kColPanel, kColBorder, 6);
        draw_round_box(hdc, detail_panel, kColPanel, kColBorder, 6);

        // Ensure selected_mount_id_ points to a visible item
        const MountGuideEntry* selected_mount = nullptr;
        for (const auto& m : cached_mount_items_) {
            if (m.id == selected_mount_id_) {
                selected_mount = &m;
                break;
            }
        }
        if (!selected_mount && !cached_mount_items_.empty()) {
            selected_mount = &cached_mount_items_[0];
            selected_mount_id_ = selected_mount->id;
        }

        // Left pane: scrollable mount list
        const int row_h = 54;
        const int row_gap = 6;
        const int list_pad = 8;
        const int vis_rows = std::max(1, (content_h - list_pad * 2) / (row_h + row_gap));
        const int max_mscroll = std::max(0, static_cast<int>(cached_mount_items_.size()) - vis_rows);
        mount_scroll_ = std::clamp(mount_scroll_, 0, max_mscroll);
        const int sb_reserve = (max_mscroll > 0) ? 14 : 0;

        if (cached_mount_items_.empty()) {
            draw_text_line(hdc, font_body_, RECT{list_panel.left + 12, list_panel.top + 16, list_panel.right - 12, list_panel.top + 40},
                tr(L"No mounts match your filter.", L"Keine Reittiere gefunden.", L"没有符合筛选条件的坐骑。"), kColDim);
        } else {
            for (int r = 0; r < vis_rows; ++r) {
                const size_t idx = static_cast<size_t>(mount_scroll_ + r);
                if (idx >= cached_mount_items_.size()) break;
                const auto& m = cached_mount_items_[idx];
                const int ry = list_panel.top + list_pad + r * (row_h + row_gap);
                RECT rrc{list_panel.left + list_pad, ry, list_panel.right - list_pad - sb_reserve, ry + row_h};
                const bool sel = (selected_mount && selected_mount->id == m.id);
                draw_round_box(hdc, rrc, sel ? kColCardSel : kColCard, sel ? kColBorderAcc : kColBorder, 6, is_hovered(rrc));

                const COLORREF bcol =
                    (m.category == MountGuideCategory::FlyingAndMech) ? kColBlue :
                    (m.category == MountGuideCategory::LegendaryHorses) ? kColGold :
                    (m.category == MountGuideCategory::LegendaryBeasts) ? kColGreen : kColMuted;
                draw_text_line(hdc, font_bold_, RECT{rrc.left + 10, rrc.top + 6, rrc.left + 80, rrc.top + 24},
                    utf8_to_wide(m.badge), bcol);
                draw_text_line(hdc, font_bold_, RECT{rrc.left + 82, rrc.top + 6, rrc.right - 10, rrc.top + 24},
                    utf8_to_wide(m.name), kColText);

                std::wstring sub = utf8_to_wide(region_display_name(m.region, cfg_copy.language));
                if (m.has_coord && m.distance_m >= 0.0f) {
                    sub += L"  |  " + utf8_to_wide(format_distance(m.distance_m) + " " + m.compass_dir);
                } else {
                    sub += m.is_permanent
                        ? tr(L"  |  Permanent", L"  |  Dauerhaft", L"  |  永久")
                        : tr(L"  |  Temporary", L"  |  Temporaer", L"  |  临时");
                }
                draw_text_line(hdc, font_small_, RECT{rrc.left + 10, rrc.top + 28, rrc.right - 10, rrc.bottom - 6},
                    sub, kColMuted);
                add_hit(rrc, kHitSelectMount, 0, m.id);
            }
            if (max_mscroll > 0) {
                RECT track{list_panel.right - 12, list_panel.top + list_pad, list_panel.right - 4, list_panel.bottom - list_pad};
                draw_scrollbar(track, mount_scroll_, max_mscroll, vis_rows, 10);
            }
        }

        // Right pane: ELI5 step-by-step unlock guide for selected mount
        if (selected_mount) {
            const auto& m = *selected_mount;
            int dy = detail_panel.top + 14;
            const int dl = detail_panel.left + 16;
            const int dr = detail_panel.right - 16;

            // Title + Permanent/Temporary pill
            RECT perm_rc{dr - 116, dy, dr, dy + 24};
            draw_round_box(hdc, perm_rc, m.is_permanent ? kColToggleOnBg : kColCard,
                           m.is_permanent ? kColToggleOnBd : kColGold, 6);
            draw_text_line(hdc, font_bold_, perm_rc,
                m.is_permanent ? tr(L"PERMANENT", L"DAUERHAFT", L"永久坐骑") : tr(L"TEMPORARY", L"TEMPORAER", L"临时坐骑"),
                m.is_permanent ? kColGreen : kColGold, DT_CENTER);

            draw_text_line(hdc, font_section_, RECT{dl, dy, dr - 126, dy + 24}, utf8_to_wide(m.name), kColText);
            dy += 28;

            // Summary
            const int sum_h = draw_text_wrapped(hdc, font_body_, RECT{dl, dy, dr, dy + 44}, utf8_to_wide(m.summary), kColMuted);
            dy += std::max(20, sum_h) + 8;

            // Location card
            RECT loc_card{dl, dy, dr, dy + 48};
            draw_round_box(hdc, loc_card, kColCard, kColBorder, 6);
            draw_text_line(hdc, font_bold_, RECT{loc_card.left + 10, loc_card.top + 5, loc_card.right - 10, loc_card.top + 22},
                tr(L"Where to Start", L"Startort", L"起始地点"), kColGold);
            std::wstring loc_line = utf8_to_wide(m.location_hint);
            if (m.has_coord && m.distance_m >= 0.0f) {
                loc_line += L"  (" + utf8_to_wide(format_distance(m.distance_m) + " " + m.compass_dir +
                            format_elevation_delta(snap_copy.player_y, m.y)) + L")";
            }
            draw_text_line(hdc, font_small_, RECT{loc_card.left + 10, loc_card.top + 24, loc_card.right - 10, loc_card.bottom - 5},
                loc_line, kColText);
            dy += 56;

            // Step-by-Step ELI5 Guide header
            draw_text_line(hdc, font_bold_, RECT{dl, dy, dr, dy + 20},
                tr(L"Step-by-Step Unlock Guide (ELI5)", L"Schritt-fuer-Schritt-Anleitung", L"保姆级解锁步骤"), kColBlue);
            dy += 24;

            const int footer_h = 46;
            const int steps_bottom = detail_panel.bottom - footer_h;
            int step_y = dy - mount_detail_scroll_;
            RECT clip_rc{dl - 2 + content_ox, dy, dr + 2 + content_ox, steps_bottom};
            renderer_.push_clip(clip_rc);
            for (const auto& step_text : m.steps) {
                const int text_h = std::max(20, draw_text_wrapped(hdc, font_body_, RECT{dl + 12, -2000, dr - 12, -1880},
                    utf8_to_wide(step_text), kColText));
                const int card_h = text_h + 14;
                if (step_y + card_h >= dy && step_y <= steps_bottom) {
                    RECT scard{dl, step_y, dr, step_y + card_h};
                    draw_round_box(hdc, scard, kColCard, kColBorder, 6);
                    draw_text_wrapped(hdc, font_body_, RECT{scard.left + 10, scard.top + 7, scard.right - 10, scard.bottom - 5},
                        utf8_to_wide(step_text), kColText);
                }
                step_y += card_h + 6;
            }
            renderer_.pop_clip();
            const int total_steps_h = (step_y + mount_detail_scroll_) - dy;
            last_max_mount_detail_scroll_ = std::max(0, total_steps_h - std::max(1, steps_bottom - dy));
            mount_detail_scroll_ = std::clamp(mount_detail_scroll_, 0, last_max_mount_detail_scroll_);

            // Bottom action bar: Pin Location button if landmark coordinate matched
            RECT pin_rc{dl, detail_panel.bottom - 38, dl + 240, detail_panel.bottom - 10};
            if (m.has_coord) {
                draw_round_box(hdc, pin_rc, kColBtnAccent, kColBorderAcc, 6, is_hovered(pin_rc));
                draw_text_line(hdc, font_bold_, pin_rc,
                    tr(L"Pin Starting Location on Map", L"Startort auf Karte markieren", L"在地图上标记起始地点"),
                    kColText, DT_CENTER);
                add_hit(pin_rc, kHitPinMount, 0, m.id);
                if (!m.matched_landmark.empty()) {
                    draw_text_line(hdc, font_small_, RECT{pin_rc.right + 12, pin_rc.top, dr, pin_rc.bottom},
                        tr(L"Nearest landmark: ", L"Naechster Ort: ", L"最近地标：") + utf8_to_wide(m.matched_landmark),
                        kColMuted);
                }
            } else {
                draw_text_line(hdc, font_small_, RECT{dl, detail_panel.bottom - 34, dr, detail_panel.bottom - 10},
                    tr(L"Follow the region and story steps above to reach this mount.",
                       L"Folge den Schritten und Regionshinweisen oben fuer dieses Reittier.",
                       L"按上方步骤与地区指引前往即可解锁此坐骑。"),
                    kColDim);
            }
        }
    } else {
        // Tab 8: Settings & Hotkeys
        RECT left_card{kPad, body_y, kPad + 440, body_y + body_h};
        RECT right_card{left_card.right + 12, body_y, kWinWidth - kPad, body_y + body_h};
        draw_round_box(hdc, left_card, kColPanel, kColBorder, 6);
        draw_round_box(hdc, right_card, kColPanel, kColBorder, 6);

        int y = left_card.top + 10;
        draw_text_line(hdc, font_section_, RECT{left_card.left + 14, y, left_card.right - 14, y + 20},
            tr(L"General & Native Map Pins", L"Allgemein & Karten-Pins", L"常规与原生地图标记"), kColText);
        y += 22;

        struct ToggleDef { int id; const wchar_t* en; const wchar_t* de; const wchar_t* zh; bool val; };
        ToggleDef toggles[14] = {
            {0, L"Use Native Trace Waypoint (Compass + Map)", L"Nativen Kompass-Wegpunkt nutzen (Karte + Kompass)", L"使用原生追踪路径点（罗盘 + 地图）", cfg_copy.pin_use_trace_waypoint},
            {1, L"Replace Previous Mod Pin Automatically", L"Vorherigen Mod-Pin automatisch ersetzen", L"自动替换上一个模组标记", cfg_copy.replace_previous_mod_pin},
            {6, L"Hide Learned Memories on Vanilla Map & Minimap", L"Gelernte Erinnerungen auf Karte ausblenden", L"在世界地图与小地图隐藏已学习记忆碎片", cfg_copy.hide_learned_memories_on_map},
            {7, L"Show Missing Teleporters on Map (Blue vs Grey)", L"Fehlende Teleporter auf Karte (Blau vs Grau)", L"在地图显示未激活传送点（蓝/灰区分）", cfg_copy.reveal_teleporters_on_map},
            {16, L"Reveal Undiscovered '?' Icons (Merchants, POIs, Facilities)", L"Unentdeckte '?'-Symbole aufdecken (Haendler, Orte, Anlagen)", L"用灰色分类图标替代未发现问号（商人、地标、设施）", cfg_copy.reveal_unknown_merchants_on_map},
            {8, L"Mirror Minimap Icons on World Map (with Tooltips)", L"Minikarten-Symbole auf Weltkarte (mit Tooltip)", L"在世界地图同步显示小地图图标（带悬停提示）", cfg_copy.show_minimap_icons_on_world_map},
            {15, L"Bring Carried Outlaw / NPC When Teleporting", L"Getragene Geaechtete / NPCs beim Teleport mitnehmen", L"传送时携带肩上的通缉犯 / NPC", cfg_copy.keep_carried_actor_on_teleport},
            {17, L"Windows 11 Acrylic Backdrop (Fluent Glass)", L"Windows-11-Acryl-Hintergrund (Fluent Glass)", L"Windows 11 亚克力毛玻璃背景", cfg_copy.use_acrylic_backdrop},
            {18, L"Auto-Dock Sidebar When World Map Opens", L"Seitenleiste bei Weltkarte automatisch andocken", L"打开世界地图时自动停靠侧边栏", cfg_copy.world_map_auto_dock},
            {19, L"Center World Map Camera on Selected / Pinned Target", L"Weltkarten-Kamera auf Ziel / Pin zentrieren", L"点击或标记目标时自动居中世界地图视角", cfg_copy.world_map_center_on_pin},
            {5, L"Include Unaccepted World Quests in Main List", L"Nicht angenommene Welt-Quests in Hauptliste", L"在主列表中包含未接取的世界任务", cfg_copy.show_world_encounters},
            {2, L"Include World Challenges & Mini-Games", L"Herausforderungen & Minispiele anzeigen", L"显示世界挑战与小游戏", cfg_copy.show_challenges},
            {3, L"Show Completed Steps in Quest Chain", L"Abgeschlossene Schritte in Kette anzeigen", L"在任务流程中显示已完成步骤", cfg_copy.show_completed_steps},
            {4, L"Audio Feedback Chimes", L"Akustisches Feedback", L"操作提示音", cfg_copy.audio_feedback},
        };
        for (const auto& t : toggles) {
            RECT rrc{left_card.left + 14, y, left_card.right - 14, y + 21};
            const bool hov = is_hovered(rrc);
            draw_round_box(hdc, rrc, kColCard, kColBorder, 5, hov);
            draw_text_line(hdc, font_small_, RECT{rrc.left + 10, rrc.top, rrc.right - 48, rrc.bottom},
                tr(t.en, t.de, t.zh), kColText);
            renderer_.draw_toggle_switch(RECT{rrc.right - 44, rrc.top, rrc.right - 6, rrc.bottom}, t.val, hov);
            add_hit(rrc, kHitToggleSetting, t.id);
            y += 23;
        }

        y += 6;
        draw_text_line(hdc, font_section_, RECT{left_card.left + 14, y, left_card.right - 14, y + 20},
            tr(L"Nearby Resource Scan Radius", L"Scan-Radius fuer Ressourcen", L"附近资源扫描半径"), kColText);
        y += 22;

        static constexpr float kRadii[5] = {100.0f, 200.0f, 300.0f, 500.0f, 1000.0f};
        static constexpr const wchar_t* kRadLabels[5] = {L"100m", L"200m", L"300m", L"500m", L"1000m"};
        int rx = left_card.left + 14;
        for (int i = 0; i < 5; ++i) {
            RECT rrc{rx, y, rx + 76, y + 26};
            const bool sel = (std::fabs(cfg_copy.resource_scan_radius_meters - kRadii[i]) < 5.0f);
            draw_round_box(hdc, rrc, sel ? kColBtnAccent : kColCard, sel ? kColBorderAcc : kColBorder, 5);
            draw_text_line(hdc, font_small_, rrc, kRadLabels[i], sel ? kColText : kColMuted, DT_CENTER);
            add_hit(rrc, kHitRadiusPreset, i);
            rx += 82;
        }
        y += 34;

        draw_text_line(hdc, font_section_, RECT{left_card.left + 14, y, left_card.right - 14, y + 20},
            tr(L"Map Pin Color Index (0..7)", L"Karten-Pin Farbindex (0..7)", L"地图标记颜色索引 (0..7)"), kColText);
        y += 22;
        int col_x = left_card.left + 14;
        for (int i = 0; i < 8; ++i) {
            RECT crc{col_x, y, col_x + 44, y + 26};
            const bool sel = (cfg_copy.pin_color_index == static_cast<uint8_t>(i));
            draw_round_box(hdc, crc, sel ? kColBtnAccent : kColCard, sel ? kColGold : kColBorder, 4);
            draw_text_line(hdc, font_small_, crc, std::to_wstring(i), sel ? kColText : kColMuted, DT_CENTER);
            add_hit(crc, kHitColorPreset, i);
            col_x += 50;
        }

        // Right card: Hotkeys, UI Scale, and World Map Quest Location Toggles
        int hy = right_card.top + 10;
        draw_text_line(hdc, font_section_, RECT{right_card.left + 14, hy, right_card.right - 14, hy + 20},
            tr(L"Hotkeys (Click to Rebind)", L"Tastenkuerzel (Klicken zum Aendern)", L"快捷键（点击重新绑定）"), kColText);
        hy += 22;

        struct HkDef { int id; const wchar_t* en; const wchar_t* de; const wchar_t* zh; uint32_t vk; };
        HkDef hks[4] = {
            {0, L"Toggle QuestHelper Menu", L"QuestHelper Menue umschalten", L"打开/关闭 QuestHelper 界面", cfg_copy.hotkey_menu},
            {1, L"Refresh Quests & Nearby Scan", L"Quests & Naehe aktualisieren", L"刷新任务与附近扫描", cfg_copy.hotkey_refresh},
            {2, L"Pin Selected Quest Objective", L"Ausgewaehltes Ziel markieren", L"标记已选任务目标", cfg_copy.hotkey_pin_best},
            {3, L"Clear Active Mod Pin", L"Aktiven Mod-Pin loeschen", L"清除当前模组标记", cfg_copy.hotkey_clear_pin},
        };
        for (const auto& hk : hks) {
            RECT hrc{right_card.left + 14, hy, right_card.right - 14, hy + 30};
            const bool cap = (capturing_hotkey_idx_ == hk.id);
            draw_round_box(hdc, hrc, cap ? kColCardSel : kColCard, cap ? kColGold : kColBorder, 5);
            draw_text_line(hdc, font_small_, RECT{hrc.left + 12, hrc.top, hrc.right - 126, hrc.bottom},
                tr(hk.en, hk.de, hk.zh), kColText);
            RECT kbox{hrc.right - 118, hrc.top + 4, hrc.right - 10, hrc.bottom - 4};
            draw_round_box(hdc, kbox, cap ? kColBtnAccent : kColInputBg, cap ? kColGold : kColBorder, 4);
            const uint32_t live_mods = cap ? nax::hk::current_sync_modifiers() : 0u;
            std::wstring kval = cap
                ? (live_mods != 0u
                    ? (nax::hk::format_modifier_prefix_w(live_mods) + L"...")
                    : tr(L"Press key...", L"Taste druecken...", L"请按键..."))
                : hotkey_name_w(hk.vk);
            draw_text_line(hdc, font_bold_, kbox, kval, cap ? kColGold : kColText, DT_CENTER);
            add_hit(hrc, kHitHotkeyRow, hk.id);
            hy += 34;
        }

        hy += 4;
        const std::wstring scale_hdr = tr(L"UI & Font Scale (", L"UI- & Schriftgroesse (", L"界面与字体缩放 (") +
                                       std::to_wstring(cfg_copy.ui_scale_percent) + L"%)";
        draw_text_line(hdc, font_section_, RECT{right_card.left + 14, hy, right_card.right - 14, hy + 20},
            scale_hdr, kColText);
        hy += 22;

        static constexpr uint16_t kScalePresets[6] = {100, 115, 125, 150, 175, 200};
        static constexpr const wchar_t* kScaleLabels[6] = {L"100%", L"115%", L"125%", L"150%", L"175%", L"200%"};
        int sx = right_card.left + 14;
        for (int i = 0; i < 6; ++i) {
            RECT src{sx, hy, sx + 66, hy + 24};
            const bool sel = (cfg_copy.ui_scale_percent == kScalePresets[i]);
            draw_round_box(hdc, src, sel ? kColBtnAccent : kColCard, sel ? kColGold : kColBorder, 5);
            draw_text_line(hdc, font_small_, src, kScaleLabels[i], sel ? kColText : kColMuted, DT_CENTER);
            add_hit(src, kHitUiScalePreset, i);
            sx += 73;
        }
        hy += 32;

        draw_text_line(hdc, font_section_, RECT{right_card.left + 14, hy, right_card.right - 14, hy + 20},
            tr(L"World Map Quest Locations (Exact Coords)", L"Weltkarte: Quest-Orte (Exakte Koordinaten)", L"世界地图任务位置（精确坐标）"), kColText);
        hy += 22;

        ToggleDef quest_map_toggles[6] = {
            {9,  L"Show Quest Locations on World Map", L"Quest-Orte auf Weltkarte anzeigen", L"在世界地图显示任务位置", cfg_copy.show_quests_on_map},
            {10, L"Not Started / Available Quests (!)", L"Nicht gestartete / Offene Quests (!)", L"未开始 / 可接取任务 (!)", cfg_copy.map_show_not_started_quests},
            {11, L"In-Progress Quests (Target Icon)", L"Quests in Arbeit (Ziel-Symbol)", L"进行中任务（目标图标）", cfg_copy.map_show_in_progress_quests},
            {12, L"Completed Quests (Checkmark Icon)", L"Abgeschlossene Quests (Haken-Symbol)", L"已完成任务（勾选图标）", cfg_copy.map_show_completed_quests},
            {13, L"Nearby Quests Only (Use Scan Radius)", L"Nur nahe Quests (Scan-Radius nutzen)", L"仅显示附近任务（使用扫描半径）", cfg_copy.map_quests_nearby_only},
            {14, L"Include Challenges on World Map", L"Herausforderungen auf Weltkarte", L"在世界地图包含世界挑战", cfg_copy.map_show_challenge_quests},
        };
        for (const auto& qt : quest_map_toggles) {
            RECT qrc{right_card.left + 14, hy, right_card.right - 14, hy + 24};
            const bool hov = is_hovered(qrc);
            draw_round_box(hdc, qrc, kColCard, kColBorder, 5, hov);
            draw_text_line(hdc, font_small_, RECT{qrc.left + 12, qrc.top, qrc.right - 48, qrc.bottom},
                tr(qt.en, qt.de, qt.zh), cfg_copy.show_quests_on_map || qt.id == 9 ? kColText : kColDim);
            renderer_.draw_toggle_switch(RECT{qrc.right - 44, qrc.top, qrc.right - 6, qrc.bottom}, qt.val, hov);
            add_hit(qrc, kHitToggleSetting, qt.id);
            hy += 27;
        }

        hy += 6;
        draw_text_wrapped(hdc, font_small_, RECT{right_card.left + 14, hy, right_card.right - 14, right_card.bottom - 8},
            tr(L"Tip: Esc cancels rebind, Del unbinds optional hotkeys. Mouse 3/4/5 supported. Settings save atomically to NaxQuestHelper.ini.",
               L"Tipp: Esc bricht ab, Entf loescht optionale Tasten. Maus 3/4/5 unterstuetzt. Aenderungen speichern atomar in NaxQuestHelper.ini.",
               L"提示：Esc 取消，Del 清除可选键，支持鼠标侧键。设置自动原子保存到 NaxQuestHelper.ini。"),
            kColMuted);
    }

    // Restore full-window origin before painting floating scrollbars and outer glass rim.
    content_ox = 0;
    renderer_.set_offset(0.0f, 0.0f);

    // Paint thin modern Fluent floating scrollbars above list row cards.
    for (const auto& psb : pending_scrollbars) {
        const int track_h = static_cast<int>(psb.track_rc.bottom - psb.track_rc.top);
        const int total_span = std::max(1, psb.visible_span + psb.max_scroll);
        const int thumb_h = std::clamp(
            static_cast<int>(static_cast<float>(track_h) * static_cast<float>(psb.visible_span) / static_cast<float>(total_span)),
            24, track_h);
        const int travel = std::max(0, track_h - thumb_h);
        const int thumb_top = psb.track_rc.top + (travel > 0
            ? static_cast<int>(static_cast<float>(travel) * static_cast<float>(std::clamp(psb.scroll_pos, 0, psb.max_scroll)) / static_cast<float>(psb.max_scroll))
            : 0);
        const bool active_drag = (dragging_scrollbar_id_ == psb.scroll_id);
        RECT hit_rc{psb.track_rc.left - 4, psb.track_rc.top, psb.track_rc.right + 4, psb.track_rc.bottom};
        const bool sb_hov = active_drag || is_hovered(hit_rc);
        RECT thumb_rc{psb.track_rc.left + (sb_hov ? 1 : 2), thumb_top + 1, psb.track_rc.right - 1, thumb_top + thumb_h - 1};
        renderer_.draw_floating_scrollbar(thumb_rc, sb_hov);
        scrollbars_.push_back(ScrollbarState{psb.track_rc, psb.max_scroll, psb.scroll_id});
        add_hit(hit_rc, kHitScrollbar, psb.scroll_id);
    }

    renderer_.draw_window_frame(kFullWinWidth, kWinHeight, kColBorder);
    renderer_.end_frame();
    EndPaint(hwnd, &ps);
}

} // namespace nax::qh

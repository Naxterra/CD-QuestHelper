#include "qh_config.h"

#include "../common/hotkey_chord.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <locale>
#include <sstream>
#include <vector>

namespace nax::qh {

namespace {

std::string trim(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) {
        ++b;
    }
    size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) {
        --e;
    }
    return std::string(sv.substr(b, e - b));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool parse_bool(std::string_view sv, bool& out) noexcept {
    const std::string low = to_lower_ascii(trim(sv));
    if (low == "1" || low == "true" || low == "yes" || low == "on") {
        out = true;
        return true;
    }
    if (low == "0" || low == "false" || low == "no" || low == "off") {
        out = false;
        return true;
    }
    return false;
}

// Strict unsigned integer parser: rejects negatives and octal surprises; accepts decimal or 0x hex.
bool parse_u32(std::string_view sv, uint32_t& out) noexcept {
    const std::string t = trim(sv);
    if (t.empty() || t[0] == '-' || t[0] == '+') {
        return false;
    }
    int base = 10;
    std::string_view digits = t;
    if (digits.size() >= 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) {
        base = 16;
        digits.remove_prefix(2);
    }
    if (digits.empty()) {
        return false;
    }
    uint32_t v = 0;
    const auto res = std::from_chars(digits.data(), digits.data() + digits.size(), v, base);
    if (res.ec != std::errc{} || res.ptr != digits.data() + digits.size()) {
        return false;
    }
    out = v;
    return true;
}

// Locale-independent float parser using std::from_chars (accepts both '.' and ',' decimal separators).
bool parse_float_clocale(std::string_view sv, float& out) noexcept {
    std::string t = trim(sv);
    if (t.empty()) {
        return false;
    }
    for (char& c : t) {
        if (c == ',') {
            c = '.';
        }
    }
    float v = 0.0f;
    const auto res = std::from_chars(t.data(), t.data() + t.size(), v);
    if (res.ec != std::errc{} || res.ptr != t.data() + t.size() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

std::string format_float_clocale(float value) {
    char buf[32]{};
    const auto res = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed, 1);
    if (res.ec == std::errc{}) {
        return std::string(buf, res.ptr);
    }
    return "300.0";
}

struct HotkeyAlias {
    uint32_t vk;
    const char* canonical;
    const char* alias;
};

constexpr HotkeyAlias kHotkeyTable[] = {
    {0x00, "None", "unbound"},
    {0x04, "Mouse3", "mbutton"},
    {0x05, "Mouse4", "xbutton1"},
    {0x06, "Mouse5", "xbutton2"},
    {0x09, "Tab", nullptr},
    {0x13, "Pause", nullptr},
    {0x21, "PageUp", "pgup"},
    {0x22, "PageDown", "pgdn"},
    {0x23, "End", nullptr},
    {0x24, "Home", nullptr},
    {0x2D, "Insert", "ins"},
    {0x2E, "Delete", "del"},
    {0x30, "D0", "0key"},
    {0x31, "D1", "1key"},
    {0x32, "D2", "2key"},
    {0x33, "D3", "3key"},
    {0x34, "D4", "4key"},
    {0x35, "D5", "5key"},
    {0x36, "D6", "6key"},
    {0x37, "D7", "7key"},
    {0x38, "D8", "8key"},
    {0x39, "D9", "9key"},
    {0x60, "Num0", "numpad0"},
    {0x61, "Num1", "numpad1"},
    {0x62, "Num2", "numpad2"},
    {0x63, "Num3", "numpad3"},
    {0x64, "Num4", "numpad4"},
    {0x65, "Num5", "numpad5"},
    {0x66, "Num6", "numpad6"},
    {0x67, "Num7", "numpad7"},
    {0x68, "Num8", "numpad8"},
    {0x69, "Num9", "numpad9"},
    {0x6A, "NumMul", "multiply"},
    {0x6B, "NumAdd", "add"},
    {0x6D, "NumSub", "subtract"},
    {0x6E, "NumDot", "decimal"},
    {0x6F, "NumDiv", "divide"},
    {0x70, "F1", nullptr},
    {0x71, "F2", nullptr},
    {0x72, "F3", nullptr},
    {0x73, "F4", nullptr},
    {0x74, "F5", nullptr},
    {0x75, "F6", nullptr},
    {0x76, "F7", nullptr},
    {0x77, "F8", nullptr},
    {0x78, "F9", nullptr},
    {0x79, "F10", nullptr},
    {0x7A, "F11", nullptr},
    {0x7B, "F12", nullptr},
    {0x91, "ScrollLock", "scroll"},
    {0xBA, "Semicolon", ";"},
    {0xBB, "Equals", "="},
    {0xBC, "Comma", ","},
    {0xBD, "Minus", "-"},
    {0xBE, "Period", "."},
    {0xBF, "Slash", "/"},
    {0xC0, "Backquote", "`"},
    {0xDB, "LBracket", "["},
    {0xDC, "Backslash", "\\"},
    {0xDD, "RBracket", "]"},
    {0xDE, "Quote", "'"},
};

bool write_all_win32(HANDLE h, const char* data, size_t len) noexcept {
    size_t written_total = 0;
    while (written_total < len) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - written_total, 64u * 1024u));
        DWORD written = 0;
        if (!WriteFile(h, data + written_total, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        written_total += written;
    }
    return FlushFileBuffers(h) != FALSE;
}

bool read_file_safe_win32(const std::wstring& path, std::string& out_content) {
    out_content.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER sz1{};
    if (!GetFileSizeEx(h, &sz1) || sz1.QuadPart <= 0 || sz1.QuadPart > 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    std::string buf(static_cast<size_t>(sz1.QuadPart), '\0');
    size_t total = 0;
    while (total < buf.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(buf.size() - total, 64u * 1024u));
        DWORD nread = 0;
        if (!ReadFile(h, buf.data() + total, chunk, &nread, nullptr)) {
            CloseHandle(h);
            return false;
        }
        if (nread == 0) {
            break;
        }
        total += nread;
    }
    LARGE_INTEGER sz2{};
    const bool size_ok = GetFileSizeEx(h, &sz2) && sz2.QuadPart == sz1.QuadPart && total == buf.size();
    CloseHandle(h);
    if (!size_ok) {
        return false;
    }
    out_content = std::move(buf);
    return true;
}

} // namespace

QuestHelperConfig default_config() noexcept {
    return QuestHelperConfig{};
}

bool is_safe_hotkey_vk(uint32_t chord) noexcept {
    return nax::hk::is_safe_hotkey_chord(chord);
}

std::string hotkey_name(uint32_t chord) {
    const uint32_t vk = nax::hk::chord_vk(chord);
    if (vk == 0) {
        return "None";
    }
    const std::string prefix = nax::hk::format_modifier_prefix(nax::hk::chord_mods(chord));
    if (vk >= '0' && vk <= '9') {
        // Use D0..D9 so top-row '0' (0x30) never collides with "0" (unbound/None).
        return prefix + "D" + static_cast<char>(vk);
    }
    for (const auto& entry : kHotkeyTable) {
        if (entry.vk == vk) {
            return prefix + entry.canonical;
        }
    }
    return nax::hk::format_hotkey_chord(chord);
}

std::wstring hotkey_name_w(uint32_t vk) {
    const std::string s = hotkey_name(vk);
    return std::wstring(s.begin(), s.end());
}

bool parse_hotkey_value(std::string_view raw, uint32_t& out_vk) noexcept {
    if (nax::hk::parse_hotkey_chord(raw, out_vk)) {
        return true;
    }
    // Preserve any extra QuestHelper kHotkeyTable aliases (with optional modifier prefixes).
    const std::string low_full = to_lower_ascii(trim(raw));
    if (low_full.empty()) {
        return false;
    }
    uint32_t mods = 0u;
    std::string rem = low_full;
    for (;;) {
        const size_t sep = rem.find_first_of("+ \t-");
        if (sep == std::string::npos) {
            break;
        }
        const std::string head = to_lower_ascii(trim(rem.substr(0, sep)));
        uint32_t mod_bit = 0u;
        if (!nax::hk::parse_modifier_token(head, mod_bit)) {
            break;
        }
        mods |= mod_bit;
        size_t next = sep + 1;
        while (next < rem.size() &&
               (rem[next] == '+' || rem[next] == '-' || std::isspace(static_cast<unsigned char>(rem[next])))) {
            ++next;
        }
        rem = rem.substr(next);
    }
    for (const auto& entry : kHotkeyTable) {
        if (entry.vk == 0u) {
            continue;
        }
        if (to_lower_ascii(entry.canonical) == rem ||
            (entry.alias && to_lower_ascii(entry.alias) == rem)) {
            const uint32_t chord = nax::hk::make_chord(entry.vk, mods);
            if (is_safe_hotkey_vk(chord)) {
                out_vk = chord;
                return true;
            }
        }
    }
    return false;
}

const char* language_code(UiLanguage lang) noexcept {
    switch (lang) {
        case UiLanguage::German:  return "de";
        case UiLanguage::Chinese: return "zh";
        case UiLanguage::English:
        default:                  return "en";
    }
}

bool parse_language_value(std::string_view raw, UiLanguage& out_lang) noexcept {
    const std::string low = to_lower_ascii(trim(raw));
    if (low == "en" || low == "eng" || low == "english") {
        out_lang = UiLanguage::English;
        return true;
    }
    if (low == "de" || low == "deu" || low == "ger" || low == "german" || low == "deutsch") {
        out_lang = UiLanguage::German;
        return true;
    }
    if (low == "zh" || low == "zh-cn" || low == "zh_cn" || low == "zh-hans" || low == "zh_hans" ||
        low == "cn" || low == "chs" || low == "zho" || low == "chinese" ||
        low == "\xE4\xB8\xAD\xE6\x96\x87" || low == "\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87") {
        out_lang = UiLanguage::Chinese;
        return true;
    }
    return false;
}

void clamp_config(QuestHelperConfig& cfg) noexcept {
    if (cfg.pin_icon_type > kMaxNormalPinIcon) {
        cfg.pin_icon_type = 0;
    }
    if (cfg.pin_color_index > kMaxPinColorIndex) {
        cfg.pin_color_index = 0;
    }
    if (!std::isfinite(cfg.resource_scan_radius_meters)) {
        cfg.resource_scan_radius_meters = 300.0f;
    }
    cfg.resource_scan_radius_meters = std::clamp(
        cfg.resource_scan_radius_meters, kMinScanRadiusMeters, kMaxScanRadiusMeters);
    cfg.overlay_opacity = std::clamp(cfg.overlay_opacity, kMinOverlayOpacity, kMaxOverlayOpacity);
    cfg.ui_scale_percent = std::clamp(cfg.ui_scale_percent, kMinUiScalePercent, kMaxUiScalePercent);

    if (cfg.hotkey_menu == 0 || !is_safe_hotkey_vk(cfg.hotkey_menu)) {
        cfg.hotkey_menu = kDefaultHotkeyMenu;
    }
    if (!is_safe_hotkey_vk(cfg.hotkey_refresh)) {
        cfg.hotkey_refresh = kDefaultHotkeyRefresh;
    }
    if (!is_safe_hotkey_vk(cfg.hotkey_pin_best)) {
        cfg.hotkey_pin_best = kDefaultHotkeyPinBest;
    }
    if (!is_safe_hotkey_vk(cfg.hotkey_clear_pin)) {
        cfg.hotkey_clear_pin = kDefaultHotkeyClearPin;
    }

    uint32_t* ordered[4] = {
        &cfg.hotkey_menu,
        &cfg.hotkey_refresh,
        &cfg.hotkey_pin_best,
        &cfg.hotkey_clear_pin,
    };
    for (size_t i = 1; i < 4; ++i) {
        if (*ordered[i] == 0) {
            continue;
        }
        for (size_t j = 0; j < i; ++j) {
            if (*ordered[i] == *ordered[j]) {
                *ordered[i] = 0;
                break;
            }
        }
    }
}

void parse_config_string(std::string_view content, QuestHelperConfig& cfg) {
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.remove_prefix(3);
    }

    std::string section;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t eol = content.find('\n', pos);
        if (eol == std::string_view::npos) {
            eol = content.size();
        }
        std::string line = trim(content.substr(pos, eol - pos));
        pos = (eol < content.size()) ? (eol + 1) : content.size();

        if (line.empty() || line[0] == ';' || line[0] == '#') {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            section = to_lower_ascii(trim(std::string_view(line).substr(1, line.size() - 2)));
            continue;
        }

        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = to_lower_ascii(trim(std::string_view(line).substr(0, eq)));
        std::string val = trim(std::string_view(line).substr(eq + 1));
        for (size_t si = 0; si < val.size(); ++si) {
            if (val[si] == ';' && si > 0 && (val[si - 1] == ' ' || val[si - 1] == '\t')) {
                val = trim(std::string_view(val).substr(0, si));
                break;
            }
        }

        if (section == "general" || section.empty()) {
            if (key == "language") {
                UiLanguage lang{};
                if (parse_language_value(val, lang)) cfg.language = lang;
            } else if (key == "showworldencounters") {
                parse_bool(val, cfg.show_world_encounters);
            } else if (key == "showchallenges") {
                parse_bool(val, cfg.show_challenges);
            } else if (key == "showcompletedsteps") {
                parse_bool(val, cfg.show_completed_steps);
            } else if (key == "hidelearnedmemoriesonmap") {
                parse_bool(val, cfg.hide_learned_memories_on_map);
            } else if (key == "revealteleportersonmap") {
                parse_bool(val, cfg.reveal_teleporters_on_map);
            } else if (key == "revealunknownmerchantsonmap") {
                parse_bool(val, cfg.reveal_unknown_merchants_on_map);
            } else if (key == "showminimapiconsonworldmap") {
                parse_bool(val, cfg.show_minimap_icons_on_world_map);
            } else if (key == "keepcarriedactoronteleport") {
                parse_bool(val, cfg.keep_carried_actor_on_teleport);
            } else if (key == "showquestsonmap") {
                parse_bool(val, cfg.show_quests_on_map);
            } else if (key == "mapshownotstartedquests") {
                parse_bool(val, cfg.map_show_not_started_quests);
            } else if (key == "mapshowinprogressquests") {
                parse_bool(val, cfg.map_show_in_progress_quests);
            } else if (key == "mapshowcompletedquests") {
                parse_bool(val, cfg.map_show_completed_quests);
            } else if (key == "mapquestsnearbyonly") {
                parse_bool(val, cfg.map_quests_nearby_only);
            } else if (key == "mapshowchallengequests") {
                parse_bool(val, cfg.map_show_challenge_quests);
            } else if (key == "resourcescanradiusmeters") {
                parse_float_clocale(val, cfg.resource_scan_radius_meters);
            } else if (key == "audiofeedback") {
                parse_bool(val, cfg.audio_feedback);
            } else if (key == "overlayopacity") {
                uint32_t v = 0;
                if (parse_u32(val, v)) {
                    cfg.overlay_opacity = static_cast<uint8_t>(std::clamp<uint32_t>(v, kMinOverlayOpacity, kMaxOverlayOpacity));
                }
            } else if (key == "uiscalepercent" || key == "fontscalepercent") {
                uint32_t v = 0;
                if (parse_u32(val, v)) {
                    cfg.ui_scale_percent = static_cast<uint16_t>(std::clamp<uint32_t>(v, kMinUiScalePercent, kMaxUiScalePercent));
                }
            } else if (key == "useacrylicbackdrop") {
                parse_bool(val, cfg.use_acrylic_backdrop);
            } else if (key == "worldmapautodock") {
                parse_bool(val, cfg.world_map_auto_dock);
            } else if (key == "worldmapcenteronpin") {
                parse_bool(val, cfg.world_map_center_on_pin);
            }
        } else if (section == "mappin") {
            if (key == "pinusetracewaypoint") {
                parse_bool(val, cfg.pin_use_trace_waypoint);
            } else if (key == "pinicontype") {
                uint32_t v = 0;
                if (parse_u32(val, v) && v <= kMaxNormalPinIcon) {
                    cfg.pin_icon_type = static_cast<uint8_t>(v);
                }
            } else if (key == "pincolorindex") {
                uint32_t v = 0;
                if (parse_u32(val, v) && v <= kMaxPinColorIndex) {
                    cfg.pin_color_index = static_cast<uint8_t>(v);
                }
            } else if (key == "replacepreviousmodpin") {
                parse_bool(val, cfg.replace_previous_mod_pin);
            }
        } else if (section == "hotkeys") {
            uint32_t vk = 0;
            if (key == "togglemenu" && parse_hotkey_value(val, vk)) {
                cfg.hotkey_menu = vk;
            } else if (key == "refresh" && parse_hotkey_value(val, vk)) {
                cfg.hotkey_refresh = vk;
            } else if (key == "pinselected" && parse_hotkey_value(val, vk)) {
                cfg.hotkey_pin_best = vk;
            } else if (key == "clearpin" && parse_hotkey_value(val, vk)) {
                cfg.hotkey_clear_pin = vk;
            }
        }
    }

    clamp_config(cfg);
}

std::string serialize_config(const QuestHelperConfig& in_cfg) {
    QuestHelperConfig cfg = in_cfg;
    clamp_config(cfg);

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "; Nax-QuestHelper configuration for Crimson Desert\n"
        << "; Changes hot-reload automatically while playing.\n\n"
        << "[General]\n"
        << "Language=" << language_code(cfg.language) << "\n"
        << "ShowWorldEncounters=" << (cfg.show_world_encounters ? 1 : 0) << "\n"
        << "ShowChallenges=" << (cfg.show_challenges ? 1 : 0) << "\n"
        << "ShowCompletedSteps=" << (cfg.show_completed_steps ? 1 : 0) << "\n"
        << "HideLearnedMemoriesOnMap=" << (cfg.hide_learned_memories_on_map ? 1 : 0) << "\n"
        << "RevealTeleportersOnMap=" << (cfg.reveal_teleporters_on_map ? 1 : 0) << "\n"
        << "RevealUnknownMerchantsOnMap=" << (cfg.reveal_unknown_merchants_on_map ? 1 : 0) << "\n"
        << "ShowMinimapIconsOnWorldMap=" << (cfg.show_minimap_icons_on_world_map ? 1 : 0) << "\n"
        << "KeepCarriedActorOnTeleport=" << (cfg.keep_carried_actor_on_teleport ? 1 : 0) << "\n"
        << "ShowQuestsOnMap=" << (cfg.show_quests_on_map ? 1 : 0) << "\n"
        << "MapShowNotStartedQuests=" << (cfg.map_show_not_started_quests ? 1 : 0) << "\n"
        << "MapShowInProgressQuests=" << (cfg.map_show_in_progress_quests ? 1 : 0) << "\n"
        << "MapShowCompletedQuests=" << (cfg.map_show_completed_quests ? 1 : 0) << "\n"
        << "MapQuestsNearbyOnly=" << (cfg.map_quests_nearby_only ? 1 : 0) << "\n"
        << "MapShowChallengeQuests=" << (cfg.map_show_challenge_quests ? 1 : 0) << "\n"
        << "ResourceScanRadiusMeters=" << format_float_clocale(cfg.resource_scan_radius_meters) << "\n"
        << "AudioFeedback=" << (cfg.audio_feedback ? 1 : 0) << "\n"
        << "OverlayOpacity=" << static_cast<unsigned>(cfg.overlay_opacity) << "\n"
        << "UiScalePercent=" << static_cast<unsigned>(cfg.ui_scale_percent) << "\n"
        << "UseAcrylicBackdrop=" << (cfg.use_acrylic_backdrop ? 1 : 0) << "\n"
        << "WorldMapAutoDock=" << (cfg.world_map_auto_dock ? 1 : 0) << "\n"
        << "WorldMapCenterOnPin=" << (cfg.world_map_center_on_pin ? 1 : 0) << "\n\n"
        << "[MapPin]\n"
        << "PinUseTraceWaypoint=" << (cfg.pin_use_trace_waypoint ? 1 : 0) << "\n"
        << "PinIconType=" << static_cast<unsigned>(cfg.pin_icon_type) << "\n"
        << "PinColorIndex=" << static_cast<unsigned>(cfg.pin_color_index) << "\n"
        << "ReplacePreviousModPin=" << (cfg.replace_previous_mod_pin ? 1 : 0) << "\n\n"
        << "[Hotkeys]\n"
        << "; Key names: F1-F12, Insert, Home, End, PageUp, PageDown, A-Z, D0-D9, Mouse3, Mouse4, Mouse5, None\n"
        << "ToggleMenu=" << hotkey_name(cfg.hotkey_menu) << "\n"
        << "Refresh=" << hotkey_name(cfg.hotkey_refresh) << "\n"
        << "PinSelected=" << hotkey_name(cfg.hotkey_pin_best) << "\n"
        << "ClearPin=" << hotkey_name(cfg.hotkey_clear_pin) << "\n";
    return oss.str();
}

bool save_config_file_atomic(const std::wstring& path, const QuestHelperConfig& cfg) {
    const std::string data = serialize_config(cfg);
    const std::wstring tmp_path = path + L".tmp";
    HANDLE h = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    const bool ok = write_all_win32(h, data.data(), data.size());
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    if (!MoveFileExW(tmp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    return true;
}

bool reload_config_file(const std::wstring& path, QuestHelperConfig& out_cfg) {
    std::string content;
    if (!read_file_safe_win32(path, content) || content.empty()) {
        return false;
    }
    QuestHelperConfig parsed = default_config();
    parse_config_string(content, parsed);
    out_cfg = parsed;
    return true;
}

ConfigLoadStatus load_or_create_config_file(const std::wstring& path, QuestHelperConfig& out_cfg) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            out_cfg = default_config();
            return ConfigLoadStatus::IoError;
        }
        if (reload_config_file(path, out_cfg)) {
            return ConfigLoadStatus::Loaded;
        }
        out_cfg = default_config();
        return ConfigLoadStatus::IoError;
    }

    // Only create a new default INI when the file genuinely does not exist; never overwrite an inaccessible user file.
    if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        out_cfg = default_config();
        return ConfigLoadStatus::IoError;
    }

    out_cfg = default_config();
    const std::string data = serialize_config(out_cfg);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_EXISTS && reload_config_file(path, out_cfg)) {
            return ConfigLoadStatus::Loaded;
        }
        return ConfigLoadStatus::IoError;
    }
    const bool ok = write_all_win32(h, data.data(), data.size());
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(path.c_str());
        return ConfigLoadStatus::IoError;
    }
    return ConfigLoadStatus::Created;
}

} // namespace nax::qh

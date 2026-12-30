#include "qh_config.h"
#include "qh_model.h"
#include "qh_vtable_chain.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void check_cond(bool cond, const char* expr, int line) {
    if (!cond) {
        throw std::string("Assertion failed at line ") + std::to_string(line) + ": " + expr;
    }
}

#define CHECK(expr) check_cond((expr), #expr, __LINE__)

void run_test(const char* name, void (*fn)()) {
    try {
        fn();
        ++g_passed;
        std::cout << "[PASS] tests/test_questhelper.cpp::" << name << "\n";
    } catch (const std::string& msg) {
        ++g_failed;
        std::cout << "[FAIL] tests/test_questhelper.cpp::" << name << " -> " << msg << "\n";
    } catch (const std::exception& ex) {
        ++g_failed;
        std::cout << "[FAIL] tests/test_questhelper.cpp::" << name << " -> " << ex.what() << "\n";
    }
}

void config_defaults_avoid_autoloot_hotkey_collisions() {
    const auto cfg = nax::qh::default_config();
    CHECK(cfg.hotkey_menu == 0x75);     // F6 (Nax-AutoLoot uses Insert + F7..F11)
    CHECK(cfg.hotkey_refresh == 0x74);  // F5
    CHECK(cfg.hotkey_pin_best == 0);
    CHECK(cfg.hotkey_clear_pin == 0);
    CHECK(cfg.pin_use_trace_waypoint == true);
    CHECK(cfg.replace_previous_mod_pin == true);
    CHECK(cfg.show_challenges == false);
    CHECK(cfg.language == nax::qh::UiLanguage::English);
}

void config_parses_utf8_bom_locale_floats_and_clamps_out_of_range() {
    const std::string ini =
        "\xEF\xBB\xBF"
        "[General]\n"
        "Language=Deutsch\n"
        "ShowChallenges=true\n"
        "ShowCompletedSteps=0\n"
        "ResourceScanRadiusMeters=450,5\n"
        "OverlayOpacity=40\n"
        "[MapPin]\n"
        "PinUseTraceWaypoint=0\n"
        "PinIconType=99\n"
        "PinColorIndex=99\n"
        "ReplacePreviousModPin=false\n"
        "[Hotkeys]\n"
        "ToggleMenu=Mouse4\n"
        "Refresh=F4\n"
        "PinSelected=F4\n" // duplicate of Refresh -> should deduplicate to None
        "ClearPin=End\n";

    auto cfg = nax::qh::default_config();
    nax::qh::parse_config_string(ini, cfg);

    CHECK(cfg.language == nax::qh::UiLanguage::German);
    CHECK(cfg.show_challenges == true);
    CHECK(cfg.show_completed_steps == false);
    CHECK(std::fabs(cfg.resource_scan_radius_meters - 450.5f) < 0.01f);
    CHECK(cfg.overlay_opacity == nax::qh::kMinOverlayOpacity);
    CHECK(cfg.pin_use_trace_waypoint == false);
    CHECK(cfg.pin_icon_type == 0);
    CHECK(cfg.pin_color_index == 0);
    CHECK(cfg.replace_previous_mod_pin == false);
    CHECK(cfg.hotkey_menu == VK_XBUTTON1);
    CHECK(cfg.hotkey_refresh == VK_F4);
    CHECK(cfg.hotkey_pin_best == 0);
    CHECK(cfg.hotkey_clear_pin == VK_END);
}

void config_rejects_unsafe_hotkeys_and_never_unbinds_menu() {
    const std::string ini =
        "[Hotkeys]\n"
        "ToggleMenu=None\n"
        "Refresh=0x01\n"   // VK_LBUTTON -> unsafe
        "PinSelected=0x1B\n" // VK_ESCAPE -> unsafe
        "ClearPin=F3\n";

    auto cfg = nax::qh::default_config();
    nax::qh::parse_config_string(ini, cfg);

    CHECK(cfg.hotkey_menu == nax::qh::kDefaultHotkeyMenu);
    CHECK(cfg.hotkey_refresh == nax::qh::kDefaultHotkeyRefresh);
    CHECK(cfg.hotkey_pin_best == nax::qh::kDefaultHotkeyPinBest);
    CHECK(cfg.hotkey_clear_pin == VK_F3);
    CHECK(!nax::qh::is_safe_hotkey_vk(VK_LBUTTON));
    CHECK(!nax::qh::is_safe_hotkey_vk(VK_ESCAPE));
    CHECK(nax::qh::is_safe_hotkey_vk(VK_XBUTTON2));
}

void config_atomic_save_and_reload_round_trip() {
    namespace fs = std::filesystem;
    const fs::path temp_file = fs::temp_directory_path() / L"nax_qh_unit_test_config.ini";
    std::error_code ec;
    fs::remove(temp_file, ec);

    auto orig = nax::qh::default_config();
    orig.language = nax::qh::UiLanguage::German;
    orig.resource_scan_radius_meters = 500.0f;
    orig.pin_color_index = 4;
    orig.hotkey_pin_best = VK_HOME;
    orig.hotkey_clear_pin = VK_XBUTTON2;

    CHECK(nax::qh::save_config_file_atomic(temp_file.wstring(), orig));

    nax::qh::QuestHelperConfig loaded{};
    CHECK(nax::qh::reload_config_file(temp_file.wstring(), loaded));
    CHECK(loaded.language == orig.language);
    CHECK(std::fabs(loaded.resource_scan_radius_meters - 500.0f) < 0.01f);
    CHECK(loaded.pin_color_index == 4);
    CHECK(loaded.hotkey_pin_best == VK_HOME);
    CHECK(loaded.hotkey_clear_pin == VK_XBUTTON2);

    fs::remove(temp_file, ec);
}

void coordinate_validation_and_compass_bearing_match_hernand_geometry() {
    CHECK(!nax::qh::is_coord_nonzero(0.0f, 0.0f, 0.0f));
    CHECK(!nax::qh::is_coord_nonzero(std::numeric_limits<float>::quiet_NaN(), 10.0f, 20.0f));
    CHECK(!nax::qh::is_coord_nonzero(9999999.0f, 0.0f, 0.0f));
    CHECK(nax::qh::is_coord_nonzero(-10347.0f, 537.0f, -3983.0f));

    // Verified live Hernand Castle coordinates: Turnali smithy (-10633, -3839) -> Fine Timber (-10347, -3983)
    const float dist = nax::qh::horizontal_distance(-10633.3f, -3839.2f, -10347.0f, -3983.0f);
    CHECK(dist > 315.0f && dist < 325.0f);
    const float brg = nax::qh::compute_bearing_deg(-10633.3f, -3839.2f, -10347.0f, -3983.0f);
    CHECK(brg > 110.0f && brg < 125.0f); // East-Southeast
    CHECK(std::string(nax::qh::bearing_to_compass(brg)) == "SE");

    CHECK(std::string(nax::qh::bearing_to_compass(0.0f)) == "N");
    CHECK(std::string(nax::qh::bearing_to_compass(90.0f)) == "E");
    CHECK(std::string(nax::qh::bearing_to_compass(180.0f)) == "S");
    CHECK(std::string(nax::qh::bearing_to_compass(270.0f)) == "W");
    CHECK(nax::qh::format_distance(320.4f) == "320 m");
    CHECK(nax::qh::format_distance(1450.0f) == "1.45 km");
}

void resolve_best_objective_prefers_active_then_upcoming_step_coord() {
    nax::qh::QuestEntry q{};
    q.title = "Turnali's Request";
    q.active_step_index = 0;

    nax::qh::QuestStepInfo s0{};
    s0.objective_text = "Talk";
    s0.status = nax::qh::StepStatus::Active;
    // Simulate step 0 having no static coordinate
    s0.coord.valid = false;

    nax::qh::QuestStepInfo s1{};
    s1.objective_text = "Get fine timber";
    s1.status = nax::qh::StepStatus::Upcoming;
    s1.coord.valid = true;
    s1.coord.x = -10347.0f;
    s1.coord.y = 537.0f;
    s1.coord.z = -3983.0f;
    s1.coord.radius_m = 40.0f;
    s1.coord.source = nax::qh::CoordSource::DirectMission;

    q.steps.push_back(s0);
    q.steps.push_back(s1);

    nax::qh::resolve_best_objective(q, -10626.4f, -3813.3f);
    CHECK(q.best_coord.valid);
    CHECK(q.best_coord_step_index == 1);
    CHECK(q.best_coord_is_upcoming == true);
    CHECK(q.distance_m > 320.0f && q.distance_m < 335.0f);

    // Now give step 0 a valid coordinate: active step must take precedence.
    q.steps[0].coord.valid = true;
    q.steps[0].coord.x = -10633.3f;
    q.steps[0].coord.y = 613.6f;
    q.steps[0].coord.z = -3839.2f;
    nax::qh::resolve_best_objective(q, -10626.4f, -3813.3f);
    CHECK(q.best_coord_step_index == 0);
    CHECK(q.best_coord_is_upcoming == false);
    CHECK(q.distance_m > 24.0f && q.distance_m < 30.0f);
}

void filter_and_sort_hides_challenges_matches_required_items_and_ranks_recent_first() {
    std::vector<nax::qh::QuestEntry> list;

    nax::qh::QuestEntry ch{};
    ch.title = "Sanctum of Penitence";
    ch.internal_name = "ShadowTemple_0001";
    ch.category = nax::qh::classify_quest_category(ch.internal_name, "");
    ch.accept_timestamp = 0x18D;
    ch.is_active_journal_quest = false;
    list.push_back(ch);

    nax::qh::QuestEntry turnali{};
    turnali.title = "Turnali's Request";
    turnali.internal_name = "Mission_HernandCastle_Turnuli";
    turnali.category = nax::qh::classify_quest_category(turnali.internal_name, "Quest_Node_Her_HernandCastle_MerchantStory");
    turnali.accept_timestamp = 0x71641;
    turnali.is_active_journal_quest = true;
    nax::qh::QuestStepInfo st{};
    st.objective_text = "Hand over 3 pieces of fine timber";
    nax::qh::RequiredItemInfo req{};
    req.internal_name = "Fine_Wood";
    req.display_name = "Fine Timber";
    req.required_count = 3;
    st.required_items.push_back(req);
    turnali.steps.push_back(st);
    list.push_back(turnali);

    nax::qh::QuestEntry newer{};
    newer.title = "Actions Speak Volumes";
    newer.internal_name = "Mission_MeetAlustain_Alchemist_Cleaning";
    newer.category = nax::qh::classify_quest_category(newer.internal_name, "Quest_MeetAlustain_Test", 0);
    newer.accept_timestamp = 0x72A4D;
    newer.is_active_journal_quest = true;
    list.push_back(newer);
    CHECK(newer.category == nax::qh::QuestCategory::Main);

    // Default filter hides Challenge and unaccepted world quests, ranking newer active quest first.
    const auto def = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::All, false, false, "");
    CHECK(def.size() == 2);
    CHECK(list[def[0]].title == "Actions Speak Volumes");
    CHECK(list[def[1]].title == "Turnali's Request");

    // Search by required item name finds Turnali's Request.
    const auto by_item = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::All, false, false, "fine timber");
    CHECK(by_item.size() == 1);
    CHECK(list[by_item[0]].title == "Turnali's Request");

    // Explicit Challenge category shows Challenge even when show_challenges is false.
    const auto only_ch = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::Challenge, false, false, "");
    CHECK(only_ch.size() == 1);
    CHECK(list[only_ch[0]].title == "Sanctum of Penitence");
}

void identifier_tokenizer_splits_snake_and_camel_case_and_drops_noise() {
    const auto t1 = nax::qh::tokenize_identifier("Mission_HernandCastle_Turnuli");
    CHECK(t1.size() == 3);
    CHECK(t1[0] == "hernand");
    CHECK(t1[1] == "castle");
    CHECK(t1[2] == "turnuli");

    const auto t2 = nax::qh::tokenize_identifier("IronStone");
    CHECK(t2.size() == 2);
    CHECK(t2[0] == "iron");
    CHECK(t2[1] == "stone");
}

void filter_and_sort_strict_weak_ordering_handles_close_distances_and_nan() {
    std::vector<nax::qh::QuestEntry> list;

    auto make_q = [](uint32_t key, const char* title, float dist) {
        nax::qh::QuestEntry q{};
        q.mission_key = key;
        q.title = title;
        q.category = nax::qh::QuestCategory::Side;
        q.accept_timestamp = 1000;
        q.is_active_journal_quest = true;
        q.best_coord.valid = true;
        q.distance_m = dist;
        return q;
    };

    // Distances 10.0, 10.6, 11.2 would violate strict weak ordering under a fuzzy |da-db|>1 comparator.
    list.push_back(make_q(30, "Quest C", 11.2f));
    list.push_back(make_q(10, "Quest A", 10.0f));
    list.push_back(make_q(20, "Quest B", 10.6f));
    list.push_back(make_q(40, "Quest NaN", std::numeric_limits<float>::quiet_NaN()));
    list.push_back(make_q(50, "Quest Neg", -5.0f));
    list.push_back(make_q(15, "Quest A2", 10.0f));

    const auto sorted = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::All, false, false, "");
    CHECK(sorted.size() == 6);
    // Finite non-negative distances sort ascending by rounded meter bucket, then mission_key, then invalid/NaN last.
    CHECK(list[sorted[0]].mission_key == 10);
    CHECK(list[sorted[1]].mission_key == 15);
    CHECK(list[sorted[2]].mission_key == 20);
    CHECK(list[sorted[3]].mission_key == 30);
    CHECK(list[sorted[4]].mission_key == 40);
    CHECK(list[sorted[5]].mission_key == 50);
}

void config_digit_hotkeys_round_trip_and_negative_u32_rejected() {
    auto cfg = nax::qh::default_config();
    cfg.hotkey_menu = static_cast<uint32_t>('0');     // VK 0x30 -> must serialize as "D0", not "0" (None)
    cfg.hotkey_refresh = static_cast<uint32_t>('9');  // VK 0x39 -> "D9"
    cfg.resource_scan_radius_meters = 325.5f;

    CHECK(nax::qh::hotkey_name(cfg.hotkey_menu) == "D0");
    CHECK(nax::qh::hotkey_name(cfg.hotkey_refresh) == "D9");

    const std::string serialized = nax::qh::serialize_config(cfg);
    CHECK(serialized.find("ToggleMenu=D0") != std::string::npos);
    CHECK(serialized.find("Refresh=D9") != std::string::npos);
    CHECK(serialized.find("ResourceScanRadiusMeters=325.5") != std::string::npos);

    nax::qh::QuestHelperConfig reparsed{};
    nax::qh::parse_config_string(serialized, reparsed);
    CHECK(reparsed.hotkey_menu == static_cast<uint32_t>('0'));
    CHECK(reparsed.hotkey_refresh == static_cast<uint32_t>('9'));
    CHECK(std::fabs(reparsed.resource_scan_radius_meters - 325.5f) < 0.01f);

    uint32_t alt_f6 = 0;
    uint32_t bad_alt_f4 = 0;
    CHECK(nax::qh::parse_hotkey_value("Alt+F6", alt_f6));
    CHECK(nax::qh::hotkey_name(alt_f6) == "Alt+F6");
    CHECK(!nax::qh::parse_hotkey_value("Alt+F4", bad_alt_f4));

    // Negative integers and malformed tokens must be rejected cleanly without unsigned wraparound.
    nax::qh::QuestHelperConfig neg_test = nax::qh::default_config();
    neg_test.overlay_opacity = 220;
    neg_test.pin_color_index = 3;
    const std::string bad_ini =
        "[General]\n"
        "OverlayOpacity=-5\n"
        "[MapPin]\n"
        "PinColorIndex=-1\n"
        "PinIconType=010\n";
    nax::qh::parse_config_string(bad_ini, neg_test);
    CHECK(neg_test.overlay_opacity == 220);
    CHECK(neg_test.pin_color_index == 3);
    CHECK(neg_test.pin_icon_type == 10); // Base-10 parse, not octal 8.
}

void config_reload_rejects_empty_file_and_preserves_existing_settings() {
    namespace fs = std::filesystem;
    const fs::path temp_file = fs::temp_directory_path() / L"nax_qh_unit_test_empty.ini";
    std::error_code ec;
    fs::remove(temp_file, ec);

    {
        std::ofstream out(temp_file, std::ios::binary | std::ios::trunc);
        CHECK(out.is_open());
    }

    auto existing = nax::qh::default_config();
    existing.language = nax::qh::UiLanguage::German;
    existing.pin_color_index = 5;
    existing.resource_scan_radius_meters = 750.0f;

    CHECK(!nax::qh::reload_config_file(temp_file.wstring(), existing));
    CHECK(existing.language == nax::qh::UiLanguage::German);
    CHECK(existing.pin_color_index == 5);
    CHECK(std::fabs(existing.resource_scan_radius_meters - 750.0f) < 0.01f);

    fs::remove(temp_file, ec);
}

void config_semicolon_hotkey_and_zero_based_pin_uid_sentinel() {
    auto cfg = nax::qh::default_config();
    const std::string ini =
        "[Hotkeys]\n"
        "Refresh=; ; inline comment after whitespace\n"
        "PinSelected=Semicolon ; comment\n";
    nax::qh::parse_config_string(ini, cfg);
    CHECK(cfg.hotkey_refresh == 0xBA); // VK_OEM_1 (Semicolon)
    CHECK(cfg.hotkey_pin_best == 0);   // Deduplicated against Refresh

    // Native Crimson Desert pin UIDs are 0-based (0 is valid); kInvalidPinUid must be UINT64_MAX.
    nax::qh::ActivePinStatus pin{};
    CHECK(!pin.has_mod_pin);
    CHECK(pin.pin_uid == nax::qh::kInvalidPinUid);
    CHECK(pin.pin_uid != 0ULL);
}

void filter_and_sort_shows_only_active_journal_quests_by_default_and_ranks_them_first() {
    std::vector<nax::qh::QuestEntry> list;

    // 200 unaccepted world encounter quests (like roadside triggers with 0x0002 subs)
    for (uint32_t i = 0; i < 200; ++i) {
        nax::qh::QuestEntry w{};
        w.mission_key = 1000 + i;
        w.title = "World Event " + std::to_string(i);
        w.category = nax::qh::QuestCategory::Side;
        w.accept_timestamp = 0x999999; // Even higher timestamp must NOT beat active journal quests
        w.is_active_journal_quest = false;
        w.best_coord.valid = true;
        w.distance_m = static_cast<float>(500 - i);
        list.push_back(w);
    }

    nax::qh::QuestEntry active1{};
    active1.mission_key = 1;
    active1.title = "Turnali's Request";
    active1.category = nax::qh::QuestCategory::Faction;
    active1.accept_timestamp = 0x71641;
    active1.is_active_journal_quest = true;
    active1.best_coord.valid = true;
    active1.distance_m = 320.0f;
    list.push_back(active1);

    nax::qh::QuestEntry active2{};
    active2.mission_key = 2;
    active2.title = "Actions Speak Volumes";
    active2.category = nax::qh::QuestCategory::Main;
    active2.accept_timestamp = 0x72A4D;
    active2.is_active_journal_quest = true;
    list.push_back(active2);

    // Default Active view: ONLY the 2 active journal quests, never the 200 world encounters.
    const auto active_only = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::All, false, false, "");
    CHECK(active_only.size() == 2);
    CHECK(list[active_only[0]].mission_key == 2);
    CHECK(list[active_only[1]].mission_key == 1);

    // World tab: shows the 200 unaccepted world encounters sorted closest-first.
    const auto world_tab = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::World, false, false, "");
    CHECK(world_tab.size() == 200);
    CHECK(list[world_tab[0]].mission_key == 1199); // distance 301m (closest)

    // When show_world_encounters is explicitly enabled, active journal quests STILL sort strictly first.
    const auto combined = nax::qh::filter_and_sort_quests(list, nax::qh::QuestCategory::All, true, false, "");
    CHECK(combined.size() == 202);
    CHECK(list[combined[0]].is_active_journal_quest == true);
    CHECK(list[combined[1]].is_active_journal_quest == true);
    CHECK(list[combined[2]].is_active_journal_quest == false);
}

void elevation_delta_formats_up_down_and_same_floor_cleanly() {
    CHECK(nax::qh::format_elevation_delta(649.5f, 650.8f).empty());
    CHECK(nax::qh::format_elevation_delta(649.5f, 647.2f).empty());
    CHECK(nax::qh::format_elevation_delta(649.5f, 653.5f) == " \xE2\x86\x91""4m");
    CHECK(nax::qh::format_elevation_delta(649.5f, 643.0f) == " \xE2\x86\x93""6m" ||
          nax::qh::format_elevation_delta(649.5f, 643.0f) == " \xE2\x86\x93""7m");
    CHECK(nax::qh::format_elevation_delta(std::numeric_limits<float>::quiet_NaN(), 650.0f).empty());
}

void memory_fragment_region_classification_and_learned_filtering_work() {
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Her_Recall") == nax::qh::WorldRegion::Hernand);
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Pai_Trace") == nax::qh::WorldRegion::Pailune);
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Dem_Town") == nax::qh::WorldRegion::Demeniss);
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Del_Nature") == nax::qh::WorldRegion::Delesyia);
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Crim_History") == nax::qh::WorldRegion::CrimsonDesert);
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Abyss_HideWay") == nax::qh::WorldRegion::Abyss);
    CHECK(nax::qh::classify_region_from_identifier("KnowledgeGroup_VisioneReadMemory_Alustin_Journal_History") == nax::qh::WorldRegion::Archive);

    std::vector<nax::qh::MemoryFragmentEntry> list;
    {
        nax::qh::MemoryFragmentEntry a{};
        a.knowledge_key = 1001;
        a.title = "Hidden Treasure";
        a.region = nax::qh::WorldRegion::Hernand;
        a.is_learned = true;
        a.distance_m = 50.0f;
        list.push_back(a);
    }
    {
        nax::qh::MemoryFragmentEntry b{};
        b.knowledge_key = 1002;
        b.title = "Old Grave";
        b.region = nax::qh::WorldRegion::Hernand;
        b.is_learned = false;
        b.distance_m = 420.0f;
        list.push_back(b);
    }
    {
        nax::qh::MemoryFragmentEntry c{};
        c.knowledge_key = 1003;
        c.title = "Mossy Generator";
        c.region = nax::qh::WorldRegion::Delesyia;
        c.is_learned = false;
        c.distance_m = 180.0f;
        list.push_back(c);
    }

    // Default (show_learned = false) hides learned fragments and sorts nearest unlearned first.
    const auto unlearned = nax::qh::filter_and_sort_memory_fragments(list, nax::qh::WorldRegion::All, false, "");
    CHECK(unlearned.size() == 2);
    CHECK(list[unlearned[0]].knowledge_key == 1003);
    CHECK(list[unlearned[1]].knowledge_key == 1002);

    // Region filter narrows to Hernand only.
    const auto her_only = nax::qh::filter_and_sort_memory_fragments(list, nax::qh::WorldRegion::Hernand, false, "");
    CHECK(her_only.size() == 1);
    CHECK(list[her_only[0]].knowledge_key == 1002);

    // When show_learned = true, unlearned fragments still sort strictly ahead of learned ones.
    const auto all_mems = nax::qh::filter_and_sort_memory_fragments(list, nax::qh::WorldRegion::All, true, "");
    CHECK(all_mems.size() == 3);
    CHECK(list[all_mems[0]].is_learned == false);
    CHECK(list[all_mems[1]].is_learned == false);
    CHECK(list[all_mems[2]].is_learned == true);
}

void bounty_filtering_and_status_ranking_prioritize_active_then_nearest_open() {
    CHECK(nax::qh::classify_region_from_identifier("Quest_Node_Her_HernandCastle_Wanted") == nax::qh::WorldRegion::Hernand);
    CHECK(nax::qh::classify_region_from_identifier("Quest_Node_Kwe_Pailune_Wanted") == nax::qh::WorldRegion::Pailune);
    CHECK(nax::qh::classify_region_from_identifier("Quest_Faction_Demeniss_Wanted") == nax::qh::WorldRegion::Demeniss);
    CHECK(nax::qh::classify_region_from_identifier("Quest_Node_Del_DelesyiaCastle_Wanted") == nax::qh::WorldRegion::Delesyia);
    CHECK(nax::qh::classify_region_from_identifier("Quest_Node_Crim_Tashkalp_Wanted") == nax::qh::WorldRegion::CrimsonDesert);

    std::vector<nax::qh::BountyEntry> list;
    {
        nax::qh::BountyEntry done{};
        done.mission_key = 2001;
        done.title = "Bounty Notice - Jeffrey";
        done.region = nax::qh::WorldRegion::Hernand;
        done.status = nax::qh::BountyStatus::Completed;
        done.outlaw_coord.valid = true;
        done.distance_m = 40.0f;
        list.push_back(done);
    }
    {
        nax::qh::BountyEntry open_far{};
        open_far.mission_key = 2002;
        open_far.title = "Bounty Notice - Simon de Montfort";
        open_far.region = nax::qh::WorldRegion::Hernand;
        open_far.status = nax::qh::BountyStatus::NotAccepted;
        open_far.outlaw_coord.valid = true;
        open_far.distance_m = 900.0f;
        list.push_back(open_far);
    }
    {
        nax::qh::BountyEntry active{};
        active.mission_key = 2003;
        active.title = "Bounty Notice - Haldin";
        active.region = nax::qh::WorldRegion::Hernand;
        active.status = nax::qh::BountyStatus::Active;
        active.outlaw_coord.valid = true;
        active.distance_m = 1500.0f;
        list.push_back(active);
    }
    {
        nax::qh::BountyEntry open_near{};
        open_near.mission_key = 2004;
        open_near.title = "Bounty Notice - Torfinn";
        open_near.region = nax::qh::WorldRegion::Pailune;
        open_near.status = nax::qh::BountyStatus::NotAccepted;
        open_near.outlaw_coord.valid = true;
        open_near.distance_m = 300.0f;
        list.push_back(open_near);
    }

    // Default (show_completed = false) hides Completed, ranks Active first, then nearest NotAccepted.
    const auto open = nax::qh::filter_and_sort_bounties(list, nax::qh::WorldRegion::All, false, "");
    CHECK(open.size() == 3);
    CHECK(list[open[0]].mission_key == 2003); // Active
    CHECK(list[open[1]].mission_key == 2004); // NotAccepted 300m
    CHECK(list[open[2]].mission_key == 2002); // NotAccepted 900m

    // Search query matches outlaw name case-insensitively.
    const auto search = nax::qh::filter_and_sort_bounties(list, nax::qh::WorldRegion::All, true, "montfort");
    CHECK(search.size() == 1);
    CHECK(list[search[0]].mission_key == 2002);
}

void config_hide_learned_memories_on_map_defaults_true_and_round_trips() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.hide_learned_memories_on_map);

    const std::string def_ini = nax::qh::serialize_config(cfg);
    CHECK(def_ini.find("HideLearnedMemoriesOnMap=1") != std::string::npos);

    cfg.hide_learned_memories_on_map = false;
    const std::string off_ini = nax::qh::serialize_config(cfg);
    CHECK(off_ini.find("HideLearnedMemoriesOnMap=0") != std::string::npos);

    auto reparsed_off = nax::qh::default_config();
    nax::qh::parse_config_string(off_ini, reparsed_off);
    CHECK(!reparsed_off.hide_learned_memories_on_map);

    auto reparsed_on = reparsed_off;
    nax::qh::parse_config_string(def_ini, reparsed_on);
    CHECK(reparsed_on.hide_learned_memories_on_map);
}

void config_reveal_teleporters_on_map_defaults_true_and_round_trips() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.reveal_teleporters_on_map);

    const std::string def_ini = nax::qh::serialize_config(cfg);
    CHECK(def_ini.find("RevealTeleportersOnMap=1") != std::string::npos);

    cfg.reveal_teleporters_on_map = false;
    const std::string off_ini = nax::qh::serialize_config(cfg);
    CHECK(off_ini.find("RevealTeleportersOnMap=0") != std::string::npos);

    auto reparsed_off = nax::qh::default_config();
    nax::qh::parse_config_string(off_ini, reparsed_off);
    CHECK(!reparsed_off.reveal_teleporters_on_map);

    auto reparsed_on = reparsed_off;
    nax::qh::parse_config_string(def_ini, reparsed_on);
    CHECK(reparsed_on.reveal_teleporters_on_map);
}

void config_keep_carried_actor_on_teleport_defaults_true_and_round_trips() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.keep_carried_actor_on_teleport);

    const std::string def_ini = nax::qh::serialize_config(cfg);
    CHECK(def_ini.find("KeepCarriedActorOnTeleport=1") != std::string::npos);

    cfg.keep_carried_actor_on_teleport = false;
    const std::string off_ini = nax::qh::serialize_config(cfg);
    CHECK(off_ini.find("KeepCarriedActorOnTeleport=0") != std::string::npos);

    auto reparsed_off = nax::qh::default_config();
    nax::qh::parse_config_string(off_ini, reparsed_off);
    CHECK(!reparsed_off.keep_carried_actor_on_teleport);

    auto reparsed_on = reparsed_off;
    nax::qh::parse_config_string(def_ini, reparsed_on);
    CHECK(reparsed_on.keep_carried_actor_on_teleport);
}

void teleporter_map_icon_decision_splits_enabled_blue_and_missing_grey() {
    // Enabled Field pad stays Blue (0x0100), allows fast travel, keeps caller template, and clears any stale Disabled icon (0x0103).
    const auto en_field = nax::qh::decide_teleporter_map_icon(nax::qh::kTexAbyssRuinsEnabled, true, true);
    CHECK(en_field.should_show);
    CHECK(en_field.allow_fast_travel);
    CHECK(en_field.target_texture_id == nax::qh::kTexAbyssRuinsEnabled);
    CHECK(en_field.remove_opposite_texture_id == nax::qh::kTexAbyssRuinsDisabled);
    CHECK(en_field.target_template_name == nullptr);

    // Enabled Sky Island pad stays Blue Sky (0x0101) and allows fast travel even when reveal is OFF.
    const auto en_sky = nax::qh::decide_teleporter_map_icon(nax::qh::kTexAbyssRuinsSkyEnabled, true, false);
    CHECK(en_sky.should_show);
    CHECK(en_sky.allow_fast_travel);
    CHECK(en_sky.target_texture_id == nax::qh::kTexAbyssRuinsSkyEnabled);
    CHECK(en_sky.remove_opposite_texture_id == nax::qh::kTexAbyssRuinsSkyDisabled);
    CHECK(en_sky.target_template_name == nullptr);

    // Missing Field pad with reveal ON becomes native Grey/Disabled (0x0103) with matching MapIcon_Abyss_Ruins_Disabled template, blocks fast travel, and avoids '?' 0x0120.
    const auto mis_field = nax::qh::decide_teleporter_map_icon(nax::qh::kTexAbyssRuinsEnabled, false, true);
    CHECK(mis_field.should_show);
    CHECK(!mis_field.allow_fast_travel);
    CHECK(mis_field.target_texture_id == nax::qh::kTexAbyssRuinsDisabled);
    CHECK(mis_field.target_texture_id != 0x0100u);
    CHECK(mis_field.target_texture_id != 0x0120u);
    CHECK(mis_field.remove_opposite_texture_id == nax::qh::kTexAbyssRuinsEnabled);
    CHECK(mis_field.target_template_name != nullptr);
    CHECK(std::strcmp(mis_field.target_template_name, nax::qh::kMapIconTemplateMissingField) == 0);

    // Missing Sky Island pad with reveal ON becomes native Grey/Disabled Sky (0x0104) with matching MapIcon_Abyss_Ruins_Disabled template, blocks fast travel, and avoids '?' 0x0121.
    const auto mis_sky = nax::qh::decide_teleporter_map_icon(nax::qh::kTexAbyssRuinsSkyEnabled, false, true);
    CHECK(mis_sky.should_show);
    CHECK(!mis_sky.allow_fast_travel);
    CHECK(mis_sky.target_texture_id == nax::qh::kTexAbyssRuinsSkyDisabled);
    CHECK(mis_sky.target_texture_id != 0x0101u);
    CHECK(mis_sky.target_texture_id != 0x0121u);
    CHECK(mis_sky.remove_opposite_texture_id == nax::qh::kTexAbyssRuinsSkyEnabled);
    CHECK(mis_sky.target_template_name != nullptr);
    CHECK(std::strcmp(mis_sky.target_template_name, nax::qh::kMapIconTemplateMissingSky) == 0);

    // Missing pad with reveal OFF is hidden, blocks fast travel, and removes any previously shown missing icon.
    const auto mis_hidden = nax::qh::decide_teleporter_map_icon(nax::qh::kTexAbyssRuinsEnabled, false, false);
    CHECK(!mis_hidden.should_show);
    CHECK(!mis_hidden.allow_fast_travel);
    CHECK(mis_hidden.remove_opposite_texture_id == nax::qh::kTexAbyssRuinsDisabled);
    CHECK(mis_hidden.target_template_name == nullptr);

    // Unrelated map icons pass through untouched.
    const auto other = nax::qh::decide_teleporter_map_icon(0x0042u, false, true);
    CHECK(other.should_show);
    CHECK(other.allow_fast_travel);
    CHECK(other.target_texture_id == 0x0042u);
    CHECK(other.remove_opposite_texture_id == 0xFFFFu);
    CHECK(other.target_template_name == nullptr);
}

void teleporter_region_classification_and_missing_first_sorting_work() {
    CHECK(nax::qh::classify_region_from_identifier("Knowledge_AbyssRuins_Her_0021") == nax::qh::WorldRegion::Hernand);
    CHECK(nax::qh::classify_region_from_identifier("Knowledge_AbyssRuins_CD_0001") == nax::qh::WorldRegion::CrimsonDesert);
    CHECK(nax::qh::classify_region_from_identifier("Knowledge_AbyssRuins_AbyssIsland_0001") == nax::qh::WorldRegion::Abyss);

    std::vector<nax::qh::TeleporterEntry> list;
    {
        nax::qh::TeleporterEntry a{};
        a.knowledge_key = 3001;
        a.title = "Hernand Castle";
        a.region = nax::qh::WorldRegion::Hernand;
        a.is_unlocked = true;
        a.distance_m = 50.0f;
        list.push_back(a);
    }
    {
        nax::qh::TeleporterEntry b{};
        b.knowledge_key = 3002;
        b.title = "Perwin Gate";
        b.region = nax::qh::WorldRegion::Hernand;
        b.is_unlocked = false;
        b.distance_m = 420.0f;
        list.push_back(b);
    }
    {
        nax::qh::TeleporterEntry c{};
        c.knowledge_key = 3003;
        c.title = "Sky Island Nexus #03";
        c.kind = nax::qh::TeleporterKind::SkyIsland;
        c.region = nax::qh::WorldRegion::Abyss;
        c.is_unlocked = false;
        c.distance_m = 180.0f;
        list.push_back(c);
    }

    // Missing-only hides acquired pads and sorts nearest missing first.
    const auto missing = nax::qh::filter_and_sort_teleporters(list, nax::qh::WorldRegion::All, false, "");
    CHECK(missing.size() == 2);
    CHECK(list[missing[0]].knowledge_key == 3003);
    CHECK(list[missing[1]].knowledge_key == 3002);

    // Show-all ranks missing pads ahead of acquired pads.
    const auto all = nax::qh::filter_and_sort_teleporters(list, nax::qh::WorldRegion::All, true, "");
    CHECK(all.size() == 3);
    CHECK(list[all[0]].knowledge_key == 3003);
    CHECK(list[all[1]].knowledge_key == 3002);
    CHECK(list[all[2]].knowledge_key == 3001);

    // Region filter + search match cleanly.
    const auto her = nax::qh::filter_and_sort_teleporters(list, nax::qh::WorldRegion::Hernand, true, "perwin");
    CHECK(her.size() == 1);
    CHECK(list[her[0]].knowledge_key == 3002);
}

void config_show_minimap_icons_on_world_map_defaults_true_and_round_trips() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.show_minimap_icons_on_world_map);

    const std::string def_ini = nax::qh::serialize_config(cfg);
    CHECK(def_ini.find("ShowMinimapIconsOnWorldMap=1") != std::string::npos);

    cfg.show_minimap_icons_on_world_map = false;
    const std::string off_ini = nax::qh::serialize_config(cfg);
    CHECK(off_ini.find("ShowMinimapIconsOnWorldMap=0") != std::string::npos);

    auto reparsed_off = nax::qh::default_config();
    nax::qh::parse_config_string(off_ini, reparsed_off);
    CHECK(!reparsed_off.show_minimap_icons_on_world_map);

    auto reparsed_on = reparsed_off;
    nax::qh::parse_config_string(def_ini, reparsed_on);
    CHECK(reparsed_on.show_minimap_icons_on_world_map);
}

void minimap_mirror_whitelist_accepts_useful_icons_and_rejects_worldmap_duplicates() {
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexDropItem));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexTreasureBox));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexDialogIcon));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexDialogInteraction));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexDeadBodyLootable));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexDeadBodyLootableSub));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexOceanDropBox));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexSomethingItem00));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexAbyssTreasureBox));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexAbyssTreasureBoxOpened));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexPositionFishingSpot));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexGimmickItemBackPack));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexMapSignUnknown));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexMapSignExclamation));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexGimmickMapEgg));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexKnowledgeBoardpaper));
    CHECK(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexKnowledgeBoardpaper) != nullptr);
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexKnowledgeBoardpaper, nax::qh::UiLanguage::English)) == "Knowledge / Book");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexKnowledgeBoardpaper, nax::qh::UiLanguage::German)) == "Wissen / Buch");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexKnowledgeBoardpaper, nax::qh::UiLanguage::Chinese)) == "知识 / 书籍");
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexRequestBoard));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexNpcPatrigio));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexNpcWanderingMerchant));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexNpcSmuggler));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexNpcLegendary));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexNpcSecret));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexNpcRare));

    // Native World Map icons (teleporters, chests, campfires, generic dots, standard town shops, native-tooltip icons) must never be mirrored.
    CHECK(!nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexAbyssRuinsEnabled));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexAbyssRuinsDisabled));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x0000u));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x002Du));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x00F8u));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x0122u));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x019Du));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x01A0u));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0x07E9u));
    CHECK(!nax::qh::is_mirrorable_minimap_texture(0xFFFFu));

    // Every whitelisted Minimap-only texture must have a verified WorldmapIcon fallback template.
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexDropItem)) ==
          "MapIcon_Gimmick_Facility(LevelTreasureBox)");
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexAbyssTreasureBoxOpened)) ==
          "MapIcon_Gimmick_Facility(LevelTreasureBoxOpened)");
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexDialogInteraction)) ==
          "MapIcon_UnknownShopIcon");
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexMapSignExclamation)) ==
          "MapIcon_Gimmick(SignExclamation)");
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexNpcWanderingMerchant)) ==
          "MapIcon_QuestShopIcon");
    CHECK(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexAbyssRuinsEnabled) == nullptr);

    // Puzzle / power-source Minimap-only icons (e.g. GimmickKuKuBattery 0x0149) must be whitelisted with fallback templates and labels.
    CHECK(nax::qh::is_puzzle_gimmick_minimap_texture(nax::qh::kTexGimmickKuKuBattery));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexGimmickKuKuBattery));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexGimmickBattery00));
    CHECK(nax::qh::is_mirrorable_minimap_texture(nax::qh::kTexGimmickTokamakBattery));
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(nax::qh::kTexGimmickKuKuBattery)) ==
          "MapIcon_Mission_StandStone");
    CHECK(std::string(nax::qh::world_map_fallback_template_for_minimap_texture(0x00E6u)) ==
          "MapIcon_Gimmick_Object(Bell_00)");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexGimmickKuKuBattery, nax::qh::UiLanguage::English)) ==
          "Power Source / Battery");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexGimmickKuKuBattery, nax::qh::UiLanguage::German)) ==
          "Energiequelle / Batterie");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexGimmickKuKuBattery, nax::qh::UiLanguage::Chinese)) ==
          "能源 / 电池");

    // Puzzle gimmick classification and synonym expansion for repair/kiln/power/fuel quests.
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("Gimmick_KuKu_Battery_01", "KuKu Battery"));
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("GimmickAbyssBattery00", ""));
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("GimmickStoneGate00", ""));
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("GimmickAbyssArtifactCube01", ""));
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("Gimmick_kusunsla_lamp_core", ""));
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("Gimmick_kusunsla_lamp_parts", ""));
    CHECK(nax::qh::is_puzzle_or_quest_gimmick("Gimmick_Tesla_Coil_Fusion", ""));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_kusunsla_lamp_core"));
    CHECK(!nax::qh::is_puzzle_or_quest_gimmick("Collection_Prop_Bottle_0037", "Bottle"));
    std::vector<std::string> kiln_toks;
    nax::qh::expand_search_synonyms("Repair the broken kiln", kiln_toks);
    CHECK(std::find(kiln_toks.begin(), kiln_toks.end(), "battery") != kiln_toks.end());
    CHECK(std::find(kiln_toks.begin(), kiln_toks.end(), "kuku") != kiln_toks.end());
    CHECK(std::find(kiln_toks.begin(), kiln_toks.end(), "part") == kiln_toks.end());
    const auto puzzle_dec = nax::qh::classify_nearby_all_resources(
        true, false, false, false, "GimmickKuKuBattery_01", "KuKu Battery", {}, nax::qh::UiLanguage::English);
    CHECK(puzzle_dec.matched);
    CHECK(puzzle_dec.kind == nax::qh::NearbyTargetKind::Gatherable);
}

void minimap_tooltip_description_includes_localized_category_distance_and_elevation() {
    const std::string en = nax::qh::build_minimap_tooltip_description(
        nax::qh::kTexDropItem, nax::qh::UiLanguage::English, 100.0f, 50.0f, 100.0f, 100.0f, 44.0f, 110.0f);
    CHECK(en.find("Dropped Item") != std::string::npos);
    CHECK(en.find("10 m") != std::string::npos);
    CHECK(en.find("6m") != std::string::npos);

    const std::string de = nax::qh::build_minimap_tooltip_description(
        nax::qh::kTexDialogInteraction, nax::qh::UiLanguage::German, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(de == "Interaktion / Gespraech");

    const std::string zh = nax::qh::build_minimap_tooltip_description(
        nax::qh::kTexDropItem, nax::qh::UiLanguage::Chinese, 100.0f, 50.0f, 100.0f, 100.0f, 44.0f, 110.0f);
    CHECK(zh.find("掉落物品") != std::string::npos);
    CHECK(zh.find("10 m") != std::string::npos);

    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexTreasureBox, nax::qh::UiLanguage::English)) == "Treasure Chest");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexTreasureBox, nax::qh::UiLanguage::German)) == "Schatztruhe");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexTreasureBox, nax::qh::UiLanguage::Chinese)) == "宝箱");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexNpcWanderingMerchant, nax::qh::UiLanguage::English)) == "Wandering Merchant");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexRequestBoard, nax::qh::UiLanguage::German)) == "Auftragsbrett");
    CHECK(std::string(nax::qh::minimap_icon_category_label(nax::qh::kTexRequestBoard, nax::qh::UiLanguage::Chinese)) == "委托板");
}

void nearby_clutter_prop_filter_and_friendly_gimmick_name_formatter_clean_raw_ids() {
    // Decorative props from Lioncrest Manor must be filtered out of automatic Nearby scans.
    CHECK(nax::qh::is_decorative_clutter_prop("Collection_Prop_Bottle_0037"));
    CHECK(nax::qh::is_decorative_clutter_prop("Collection_Prop_Cup_0002"));
    CHECK(nax::qh::is_decorative_clutter_prop("gimmick_collection_prop_Ceramic_0024"));
    CHECK(nax::qh::is_decorative_clutter_prop("Door_Wooden_01"));
    CHECK(nax::qh::is_decorative_clutter_prop(""));

    // Genuine gatherables, mines, herbs, and treasure chests (including ambiguous substrings) must never be filtered out.
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Collect_Iron_Ore_0012"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Herb_Silverleaf_03"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_LevelTreasureBox_01"));
    CHECK(!nax::qh::is_decorative_clutter_prop("DropItem_Pouch_01"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Collectable_Herb_01"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Vegetable_Carrot_02"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Herb_Bed_01"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Ore_Bed_02"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Swallow_Nest_01"));

    // Friendly formatter strips technical prefixes and trailing numeric IDs.
    CHECK(nax::qh::format_friendly_gimmick_name("Gimmick_Collect_Iron_Ore_0012") == "Iron Ore");
    CHECK(nax::qh::format_friendly_gimmick_name("gimmick_collection_prop_Ceramic_0024") == "Ceramic");
    CHECK(nax::qh::format_friendly_gimmick_name("Gimmick_Herb_Silverleaf_03") == "Herb Silverleaf");
}

void nearby_all_resources_classifies_crops_wildlife_drops_and_excludes_housing_and_villagers() {
    // Non-housing gimmick with a Barley drop table is matched as Gatherable even if internal name is opaque.
    const auto crop = nax::qh::classify_nearby_all_resources(
        true, false, false, false, "Gimmick_FieldProp_042", "Field Prop", {"Barley"}, nax::qh::UiLanguage::English);
    CHECK(crop.matched);
    CHECK(crop.kind == nax::qh::NearbyTargetKind::Gatherable);
    CHECK(crop.matched_for == "Drops: Barley");

    // Housing furniture gimmick with a drop table must not flood Scan All Resources.
    const auto housing = nax::qh::classify_nearby_all_resources(
        true, false, true, false, "Gimmick_House_Chair_01", "Chair", {"Wooden Chair"}, nax::qh::UiLanguage::English);
    CHECK(!housing.matched);

    // Huntable wild boar dropping Tough Meat is classified as Wildlife with drop summary.
    const auto boar = nax::qh::classify_nearby_all_resources(
        false, false, false, false, "ANI_WildBoar_01", "Wild Boar", {"Tough Meat", "Boar Hide"}, nax::qh::UiLanguage::English);
    CHECK(boar.matched);
    CHECK(boar.kind == nax::qh::NearbyTargetKind::Wildlife);
    CHECK(boar.matched_for == "Drops: Tough Meat, Boar Hide");

    // Catchable critter is classified as Wildlife even without keyword match.
    const auto critter = nax::qh::classify_nearby_all_resources(
        false, false, false, true, "CRI_Ambient_07", "Golden Flutter", {"Golden Flutter"}, nax::qh::UiLanguage::German);
    CHECK(critter.matched);
    CHECK(critter.kind == nax::qh::NearbyTargetKind::Wildlife);
    CHECK(critter.matched_for == "Beute: Golden Flutter");

    // Ordinary villager NPC without Unique_ or Merchant role is excluded from Scan All Resources.
    const auto villager = nax::qh::classify_nearby_all_resources(
        false, false, false, false, "NPC_Hernand_Villager_12", "Townsman", {}, nax::qh::UiLanguage::English);
    CHECK(!villager.matched);

    // Merchant NPC is included cleanly.
    const auto merchant = nax::qh::classify_nearby_all_resources(
        false, false, false, false, "NPC_Hernand_Blacksmith_01", "Blacksmith", {}, nax::qh::UiLanguage::English);
    CHECK(merchant.matched);
    CHECK(merchant.kind == nax::qh::NearbyTargetKind::Npc);
    CHECK(merchant.matched_for == "Merchant");
}

void nearby_search_synonyms_expand_barley_and_meat_queries_for_crops_and_wildlife() {
    auto has_tok = [](const std::vector<std::string>& toks, std::string_view needle) {
        for (const auto& t : toks) {
            if (t == needle) return true;
        }
        return false;
    };

    std::vector<std::string> meat_toks = nax::qh::tokenize_identifier("Tough Meat");
    nax::qh::expand_search_synonyms("Tough Meat", meat_toks);
    CHECK(has_tok(meat_toks, "boar"));
    CHECK(has_tok(meat_toks, "deer"));
    CHECK(has_tok(meat_toks, "wolf"));

    std::vector<std::string> barley_toks = nax::qh::tokenize_identifier("Barley");
    nax::qh::expand_search_synonyms("Barley", barley_toks);
    CHECK(has_tok(barley_toks, "wheat"));
    CHECK(has_tok(barley_toks, "crop"));
    CHECK(has_tok(barley_toks, "grain"));

    // Protected clutter list never drops barley or wheat fields.
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Barley_Bed_01"));
    CHECK(!nax::qh::is_decorative_clutter_prop("Gimmick_Wheat_Field_Table_02"));
}

void nearby_word_boundaries_reject_substring_false_positives_and_housing_chests() {
    // Substring collisions must NOT misclassify ordinary NPCs, props, or quest queries.
    CHECK(!nax::qh::is_wildlife_actor("NPC_Crowd_01", "Crowd Member"));
    CHECK(!nax::qh::is_wildlife_actor("NPC_Crown_Guard", "Crown Guard"));
    CHECK(!nax::qh::is_wildlife_actor("NPC_Hostage_01", "Stage Performer"));
    CHECK(nax::qh::is_wildlife_actor("MON_WildBoar_01", "Wild Boar"));
    CHECK(nax::qh::is_wildlife_actor("Ani_ForestStag_02", "Forest Stag"));

    CHECK(!nax::qh::is_merchant_npc("NPC_Constable_01", "Constable"));
    CHECK(!nax::qh::is_merchant_npc("NPC_Bishop_01", "Bishop Aldric"));
    CHECK(!nax::qh::is_merchant_npc("Gimmick_Workshop_01", "Workshop"));
    CHECK(nax::qh::is_merchant_npc("NPC_StableMaster_01", "Stable Master"));
    CHECK(nax::qh::is_merchant_npc("NPC_Shopkeeper_01", "Item Shop"));

    CHECK(!nax::qh::is_crop_or_gather_resource("Gimmick_Store_Sign", "Shore Rock"));
    CHECK(!nax::qh::is_crop_or_gather_resource("Gimmick_Spear_Rack", "Spear Rack"));
    CHECK(!nax::qh::is_crop_or_gather_resource("Gimmick_Kerze_01", "Kerze"));
    CHECK(nax::qh::is_crop_or_gather_resource("Gimmick_IronOre_01", "Iron Ore"));
    CHECK(nax::qh::is_crop_or_gather_resource("Gimmick_Pear_Tree", "Pear"));

    std::vector<std::string> forest_toks;
    nax::qh::expand_search_synonyms("Forest Hideout Furnace", forest_toks);
    CHECK(forest_toks.empty());

    // Housing chests/boxes must be excluded in Scan All Resources.
    const auto housing_chest = nax::qh::classify_nearby_all_resources(
        true, false, true, false, "Gimmick_Housing_Chest_01", "Storage Chest", {}, nax::qh::UiLanguage::English);
    CHECK(!housing_chest.matched);

    const auto world_chest = nax::qh::classify_nearby_all_resources(
        true, false, false, false, "Gimmick_Treasure_Chest_01", "Treasure Chest", {}, nax::qh::UiLanguage::English);
    CHECK(world_chest.matched);
    CHECK(world_chest.kind == nax::qh::NearbyTargetKind::Loot);
}

void config_ui_scale_percent_defaults_clamps_and_round_trips() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.ui_scale_percent == nax::qh::kDefaultUiScalePercent);
    CHECK(cfg.ui_scale_percent == 100);

    // Out-of-range values clamp cleanly to [80, 200].
    nax::qh::parse_config_string("[General]\nUiScalePercent=20\n", cfg);
    CHECK(cfg.ui_scale_percent == nax::qh::kMinUiScalePercent);

    nax::qh::parse_config_string("[General]\nUiScalePercent=999\n", cfg);
    CHECK(cfg.ui_scale_percent == nax::qh::kMaxUiScalePercent);

    // Negative and malformed values are rejected without altering the current value.
    cfg.ui_scale_percent = 125;
    nax::qh::parse_config_string("[General]\nUiScalePercent=-50\n", cfg);
    CHECK(cfg.ui_scale_percent == 125);
    nax::qh::parse_config_string("[General]\nUiScalePercent=abc\n", cfg);
    CHECK(cfg.ui_scale_percent == 125);

    // Alias FontScalePercent also parses cleanly.
    nax::qh::parse_config_string("[General]\nFontScalePercent=150\n", cfg);
    CHECK(cfg.ui_scale_percent == 150);

    // Serialization and re-parse round-trip.
    const std::string serialized = nax::qh::serialize_config(cfg);
    CHECK(serialized.find("UiScalePercent=150") != std::string::npos);
    auto reparsed = nax::qh::default_config();
    nax::qh::parse_config_string(serialized, reparsed);
    CHECK(reparsed.ui_scale_percent == 150);
}

} // namespace

void dynamic_quest_landmark_fallback_matches_step_quest_desc_and_stage_safely() {
    using namespace nax::qh;
    std::vector<NamedLandmarkEntry> landmarks;
    landmarks.push_back(NamedLandmarkEntry{-10200.0f, 610.0f, -4100.0f, "Axiom Archive", "Node_Her_AxiomArchive", WorldRegion::Hernand});
    landmarks.push_back(NamedLandmarkEntry{-9800.0f, 590.0f, -3900.0f, "Hills", "Node_Her_Hills", WorldRegion::Hernand});
    landmarks.push_back(NamedLandmarkEntry{-9500.0f, 650.0f, -3500.0f, "Hills of No Return", "Node_Her_HillsOfNoReturn", WorldRegion::Hernand});
    landmarks.push_back(NamedLandmarkEntry{-11200.0f, 520.0f, -4900.0f, "Hellwood", "Node_Her_Hellwood", WorldRegion::Hernand});
    landmarks.push_back(NamedLandmarkEntry{-10600.0f, 580.0f, -4200.0f, "Scholastone Institute", "Node_Her_ScholastoneInstitute", WorldRegion::Hernand});
    landmarks.push_back(NamedLandmarkEntry{-10900.0f, 540.0f, -4500.0f, "Lioncrest Manor", "Node_Her_LioncrestManor", WorldRegion::Hernand});
    landmarks.push_back(NamedLandmarkEntry{-10000.0f, 600.0f, -4000.0f, "Art", "Node_Her_Art", WorldRegion::Hernand});

    // Tier 1: step title match ("Go to the Axiom Archive" -> Axiom Archive)
    ObjectiveCoord c1{};
    c1.stage_name = "Library_Alustain_Message";
    CHECK(match_dynamic_quest_landmark(landmarks, "Go to the Axiom Archive", "The Words of Alustin", "", "Head down to Hernand.", c1.stage_name, c1));
    CHECK(c1.valid && c1.source == CoordSource::LandmarkFallback && std::fabs(c1.x - (-10200.0f)) < 0.1f);
    CHECK(c1.stage_name == "Landmark: Axiom Archive");

    // Tier 2: quest title match prefers longest name ("Hills of No Return" beats "Hills")
    ObjectiveCoord c2{};
    c2.stage_name = "Graymane_GreyWolf_BeforeScout_Lv4_04";
    CHECK(match_dynamic_quest_landmark(landmarks, "Look into the rumor", "A Rumor at Hills of No Return", "", "", c2.stage_name, c2));
    CHECK(c2.valid && std::fabs(c2.x - (-9500.0f)) < 0.1f && c2.stage_name == "Landmark: Hills of No Return");

    // Tier 4: dynamic stage CamelCase segment matches (HellwoodSlaveCamp, ScholastoneInstitute, LioncrestManor)
    ObjectiveCoord c3{};
    c3.stage_name = "HellwoodSlaveCamp_Block_CapturedSlave";
    CHECK(match_dynamic_quest_landmark(landmarks, "Rescue the captured slaves", "Remaining Chains", "", "", c3.stage_name, c3));
    CHECK(c3.valid && std::fabs(c3.x - (-11200.0f)) < 0.1f && c3.stage_name == "Landmark: Hellwood");

    ObjectiveCoord c3b{};
    c3b.stage_name = "ScholastoneInstitute_WeightOfKnowledge_Normal_Find_I";
    CHECK(match_dynamic_quest_landmark(landmarks, "Talk to Amaris", "The Missing Forbidden Book", "", "", c3b.stage_name, c3b));
    CHECK(c3b.valid && std::fabs(c3b.x - (-10600.0f)) < 0.1f && c3b.stage_name == "Landmark: Scholastone Institute");

    ObjectiveCoord c3c{};
    c3c.stage_name = "LioncrestManor_Alfonso_Normal_BindedGraham";
    CHECK(match_dynamic_quest_landmark(landmarks, "Find Graham Alfonso", "Graham Alfonso", "", "", c3c.stage_name, c3c));
    CHECK(c3c.valid && std::fabs(c3c.x - (-10900.0f)) < 0.1f && c3c.stage_name == "Landmark: Lioncrest Manor");

    // Short (<5 chars) or unrelated names must not false-positive
    ObjectiveCoord c4{};
    CHECK(!match_dynamic_quest_landmark(landmarks, "Find the Heart of Gold", "Unrelated Quest", "", "", "", c4));
    CHECK(!c4.valid);
}

void uimap_vtable_probe_counts_full_table_when_sibling_mod_patches_arbitrary_slot() {
    using namespace nax::qh;
    constexpr uintptr_t kExeBase = 0x140000000ULL;
    constexpr uintptr_t kExeEnd = 0x148000000ULL;
    constexpr uintptr_t kModHookAddr = 0x7FF912340000ULL;
    constexpr uintptr_t kRdataColAddr = 0x149000000ULL;

    std::vector<uintptr_t> vt(kUiMapMinVtableSlots + 4, 0);
    for (size_t i = 0; i < kUiMapMinVtableSlots; ++i) {
        vt[i] = kExeBase + 0x1000ULL + i * 0x10ULL;
    }
    // Simulate a sibling ASI mod patching arbitrary .rdata slots (e.g. slot 75 at +0x258)
    // plus slot 173 (findIcon) and slot 36 (update), followed by a non-executable RTTI COL* pointer.
    vt[75] = kModHookAddr + 0x100ULL;
    vt[kUiMapVtableSlotFindIcon] = kModHookAddr + 0x200ULL;
    vt[kUiMapVtableSlotUpdate] = kModHookAddr + 0x300ULL;
    vt[kUiMapMinVtableSlots] = kRdataColAddr;

    size_t exe_slots = 0;
    const size_t count = count_ui_map_vtable_slots(
        vt.data(), vt.size(),
        [&](uintptr_t p) noexcept { return p >= kExeBase && p < kExeEnd; },
        [&](uintptr_t p) noexcept { return p >= kModHookAddr && p < kModHookAddr + 0x10000ULL; },
        exe_slots);
    CHECK(count == kUiMapMinVtableSlots);
    CHECK(exe_slots == kUiMapMinVtableSlots - 3);
}

void uimap_vtable_sync_mirrors_later_rdata_patches_without_clobbering_our_hooks() {
    using namespace nax::qh;
    constexpr uintptr_t kExeBase = 0x140000000ULL;
    constexpr uintptr_t kOurUpd = 0x7FF800010000ULL;
    constexpr uintptr_t kOurAdd = 0x7FF800020000ULL;
    constexpr uintptr_t kOurRem = 0x7FF800030000ULL;
    constexpr uintptr_t kSiblingSlot75 = 0x7FF922220000ULL;
    constexpr uintptr_t kSiblingFind = 0x7FF922230000ULL;
    constexpr uintptr_t kSiblingUpd = 0x7FF922240000ULL;

    std::vector<uintptr_t> orig_vt(kUiMapMinVtableSlots, 0);
    for (size_t i = 0; i < kUiMapMinVtableSlots; ++i) {
        orig_vt[i] = kExeBase + 0x2000ULL + i * 0x10ULL;
    }
    std::vector<uintptr_t> our_vt = orig_vt;
    our_vt[kUiMapVtableSlotUpdate] = kOurUpd;
    our_vt[kUiMapVtableSlotAddIcon] = kOurAdd;
    our_vt[kUiMapVtableSlotRemoveIcon] = kOurRem;

    // Sibling mod loads later and patches .rdata slot 75 (+0x258), slot 173 (findIcon), and slot 36 (update).
    orig_vt[75] = kSiblingSlot75;
    orig_vt[kUiMapVtableSlotFindIcon] = kSiblingFind;
    orig_vt[kUiMapVtableSlotUpdate] = kSiblingUpd;
    // Also verify null or self-hook pointers in non-hooked slots are ignored safely.
    orig_vt[10] = 0;
    orig_vt[11] = kOurAdd;

    const size_t updated = sync_non_hooked_ui_map_vtable_slots(
        orig_vt.data(), our_vt.data(), kUiMapMinVtableSlots,
        kOurUpd, kOurAdd, kOurRem);
    CHECK(updated == 2);
    CHECK(our_vt[75] == kSiblingSlot75);
    CHECK(our_vt[kUiMapVtableSlotFindIcon] == kSiblingFind);
    CHECK(our_vt[kUiMapVtableSlotUpdate] == kOurUpd);
    CHECK(our_vt[kUiMapVtableSlotAddIcon] == kOurAdd);
    CHECK(our_vt[kUiMapVtableSlotRemoveIcon] == kOurRem);
    CHECK(our_vt[10] == kExeBase + 0x2000ULL + 10 * 0x10ULL);
    CHECK(our_vt[11] == kExeBase + 0x2000ULL + 11 * 0x10ULL);
}

void uimap_vtable_chain_detection_recognizes_sibling_heap_clone_containing_our_hooks() {
    using namespace nax::qh;
    constexpr uintptr_t kExeBase = 0x140000000ULL;
    constexpr uintptr_t kOurWmUpd = 0x7FF800010000ULL;
    constexpr uintptr_t kOurMmUpd = 0x7FF800015000ULL;
    constexpr uintptr_t kOurAdd = 0x7FF800020000ULL;
    constexpr uintptr_t kOurRem = 0x7FF800030000ULL;

    std::vector<uintptr_t> vt(kUiMapMinVtableSlots, kExeBase + 0x1000ULL);
    CHECK(!ui_map_vtable_contains_our_hooks(
        vt.data(), vt.size(), kOurWmUpd, kOurMmUpd, kOurAdd, kOurRem));

    // Sibling mod clones our heap vtable and replaces slot 75, leaving our hooks in slots 36/174/175.
    vt[kUiMapVtableSlotUpdate] = kOurWmUpd;
    vt[kUiMapVtableSlotAddIcon] = kOurAdd;
    vt[kUiMapVtableSlotRemoveIcon] = kOurRem;
    vt[75] = 0x7FF933330000ULL;
    CHECK(ui_map_vtable_contains_our_hooks(
        vt.data(), vt.size(), kOurWmUpd, kOurMmUpd, kOurAdd, kOurRem));

    // Even if sibling replaces update (slot 36) to wrap our update hook, our add/remove hooks still identify the chain.
    vt[kUiMapVtableSlotUpdate] = 0x7FF944440000ULL;
    CHECK(ui_map_vtable_contains_our_hooks(
        vt.data(), vt.size(), kOurWmUpd, kOurMmUpd, kOurAdd, kOurRem));
}

void non_map_ui_frame_candidate_rejects_worldmap_and_minimap_objects_and_vtables() {
    using namespace nax::qh;
    int wm_obj = 1, mm_obj = 2, other_obj = 3;
    uintptr_t wm_vt[2] = {0x1401, 0x1402};
    uintptr_t mm_vt[2] = {0x1403, 0x1404};
    uintptr_t other_vt[2] = {0x1405, 0x1406};

    CHECK(!is_non_map_ui_frame_candidate(&wm_obj, wm_vt, &wm_obj, wm_vt, &mm_obj, mm_vt));
    CHECK(!is_non_map_ui_frame_candidate(&mm_obj, mm_vt, &wm_obj, wm_vt, &mm_obj, mm_vt));
    // Even a different instance sharing WorldMap or MiniMap's vtable must be rejected.
    CHECK(!is_non_map_ui_frame_candidate(&other_obj, wm_vt, &wm_obj, wm_vt, &mm_obj, mm_vt));
    CHECK(!is_non_map_ui_frame_candidate(&other_obj, mm_vt, &wm_obj, wm_vt, &mm_obj, mm_vt));
    CHECK(!is_non_map_ui_frame_candidate(nullptr, other_vt, &wm_obj, wm_vt, &mm_obj, mm_vt));
    CHECK(!is_non_map_ui_frame_candidate(&other_obj, nullptr, &wm_obj, wm_vt, &mm_obj, mm_vt));
    // Distinct non-map UI control with distinct vtable is accepted.
    CHECK(is_non_map_ui_frame_candidate(&other_obj, other_vt, &wm_obj, wm_vt, &mm_obj, mm_vt));

    // RTTI class guard unconditionally rejects WorldMap, MiniMap, UIMapManager, and empty names
    // even if MiniMap was not yet discovered in g_ui_map_managers.
    CHECK(is_forbidden_map_rtti_name(nullptr));
    CHECK(is_forbidden_map_rtti_name(""));
    CHECK(is_forbidden_map_rtti_name(".?AVUIGamePlayControlRootWorldMap@uiCommonScript@pa@@"));
    CHECK(is_forbidden_map_rtti_name(".?AVUIGamePlayControlRootMiniMap@uiCommonScript@pa@@"));
    CHECK(is_forbidden_map_rtti_name(".?AVUIMapManager@uiCommonScript@pa@@"));
    CHECK(!is_forbidden_map_rtti_name(".?AVUIGamePlayControlCommonRoot@uiCommonScript@pa@@"));
    CHECK(!is_forbidden_map_rtti_name(".?AVUIGamePlayControlRootAlertSystem@uiCommonScript@pa@@"));
}

void single_slot_vtable_sync_mirrors_non_hooked_slots_and_preserves_update_hook() {
    using namespace nax::qh;
    constexpr uintptr_t kExeBase = 0x140000000ULL;
    constexpr uintptr_t kOurHook = 0x7FF800050000ULL;
    constexpr uintptr_t kSiblingSlot10 = 0x7FF955550000ULL;
    constexpr uintptr_t kSiblingSlot36 = 0x7FF966660000ULL;

    std::vector<uintptr_t> orig_vt(64, 0);
    for (size_t i = 0; i < orig_vt.size(); ++i) {
        orig_vt[i] = kExeBase + 0x3000ULL + i * 0x10ULL;
    }
    std::vector<uintptr_t> our_vt = orig_vt;
    our_vt[kUiMapVtableSlotUpdate] = kOurHook;

    orig_vt[10] = kSiblingSlot10;
    orig_vt[kUiMapVtableSlotUpdate] = kSiblingSlot36;
    orig_vt[12] = 0;
    orig_vt[13] = kOurHook;

    const size_t updated = sync_single_hooked_vtable_slots(
        orig_vt.data(), our_vt.data(), orig_vt.size(), kUiMapVtableSlotUpdate, kOurHook);
    CHECK(updated == 1);
    CHECK(our_vt[10] == kSiblingSlot10);
    CHECK(our_vt[kUiMapVtableSlotUpdate] == kOurHook);
    CHECK(our_vt[12] == kExeBase + 0x3000ULL + 12 * 0x10ULL);
    CHECK(our_vt[13] == kExeBase + 0x3000ULL + 13 * 0x10ULL);
}

void hide_learned_memories_filter_excludes_boss_rematch_memory_fragments() {
    CHECK(nax::qh::is_hideable_learned_memory_level_gimmick("Visione_Chip"));
    CHECK(nax::qh::is_hideable_learned_memory_level_gimmick("Visione_Chip_Sector"));
    CHECK(!nax::qh::is_hideable_learned_memory_level_gimmick("Visione_Chip_Boss"));
    CHECK(!nax::qh::is_hideable_learned_memory_level_gimmick("AbyssRuins_Field"));
    CHECK(!nax::qh::is_hideable_learned_memory_level_gimmick(""));
}

void chinese_language_config_labels_and_search_synonyms_work() {
    nax::qh::UiLanguage lang{};
    CHECK(nax::qh::parse_language_value("zh", lang) && lang == nax::qh::UiLanguage::Chinese);
    CHECK(nax::qh::parse_language_value("zh-CN", lang) && lang == nax::qh::UiLanguage::Chinese);
    CHECK(nax::qh::parse_language_value("chinese", lang) && lang == nax::qh::UiLanguage::Chinese);
    CHECK(nax::qh::parse_language_value("中文", lang) && lang == nax::qh::UiLanguage::Chinese);
    CHECK(std::string(nax::qh::language_code(nax::qh::UiLanguage::Chinese)) == "zh");

    auto cfg = nax::qh::default_config();
    nax::qh::parse_config_string("[General]\nLanguage=zh-CN\n", cfg);
    CHECK(cfg.language == nax::qh::UiLanguage::Chinese);
    const std::string ini = nax::qh::serialize_config(cfg);
    CHECK(ini.find("Language=zh\n") != std::string::npos);

    CHECK(std::string(nax::qh::region_display_name(nax::qh::WorldRegion::All, nax::qh::UiLanguage::Chinese)) == "全部");
    CHECK(std::string(nax::qh::region_display_name(nax::qh::WorldRegion::CrimsonDesert, nax::qh::UiLanguage::Chinese)) == "红色沙漠");
    CHECK(std::string(nax::qh::teleporter_kind_display_name(nax::qh::TeleporterKind::SkyIsland, nax::qh::UiLanguage::Chinese)) == "浮空岛");
    CHECK(nax::qh::format_drop_summary({"大麦"}, nax::qh::UiLanguage::Chinese) == "掉落: 大麦");

    const auto zh_merchant = nax::qh::classify_nearby_all_resources(
        false, false, false, false, "NPC_Hernand_Blacksmith_01", "铁匠", {}, nax::qh::UiLanguage::Chinese);
    CHECK(zh_merchant.matched);
    CHECK(zh_merchant.matched_for == "商人");

    std::vector<std::string> zh_toks;
    nax::qh::expand_search_synonyms("大麦", zh_toks);
    CHECK(std::find(zh_toks.begin(), zh_toks.end(), "barley") != zh_toks.end());
    std::vector<std::string> zh_bat;
    nax::qh::expand_search_synonyms("电池", zh_bat);
    CHECK(std::find(zh_bat.begin(), zh_bat.end(), "battery") != zh_bat.end());
}

void quest_map_icon_decision_uses_distinct_icons_rejects_approximate_coords_and_honors_toggles() {
    using namespace nax::qh;

    // Exact vs approximate coordinate source guard: LandmarkFallback must never produce a World Map icon.
    CHECK(is_exact_coord_source(CoordSource::DirectMission));
    CHECK(is_exact_coord_source(CoordSource::StageStatic));
    CHECK(is_exact_coord_source(CoordSource::LiveWorldActor));
    CHECK(is_exact_coord_source(CoordSource::NpcSchedule));
    CHECK(!is_exact_coord_source(CoordSource::LandmarkFallback));
    CHECK(!is_exact_coord_source(CoordSource::None));

    const auto approx = decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Side, false,
        true, true, true, true, false, false, 100.0f, 300.0f);
    CHECK(!approx.should_show);

    // Distinct icons for NotStarted (!), InProgress (target), and Completed (checkmark).
    const auto ns = decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Side, true,
        true, true, true, true, false, false, 150.0f, 300.0f);
    const auto ip = decide_quest_map_icon(
        QuestLifecycleStatus::InProgress, QuestCategory::Main, true,
        true, true, true, true, false, false, 150.0f, 300.0f);
    const auto cp = decide_quest_map_icon(
        QuestLifecycleStatus::Completed, QuestCategory::Side, true,
        true, true, true, true, false, false, 150.0f, 300.0f);
    CHECK(ns.should_show && ns.texture_id == kTexQuestNotStarted);
    CHECK(ip.should_show && ip.texture_id == kTexQuestInProgress);
    CHECK(cp.should_show && cp.texture_id == kTexQuestCompleted);
    CHECK(ns.texture_id != ip.texture_id && ip.texture_id != cp.texture_id && ns.texture_id != cp.texture_id);

    // Master toggle off hides everything.
    CHECK(!decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Side, true,
        false, true, true, true, true, false, 50.0f, 300.0f).should_show);

    // Individual status and Challenge toggles are respected.
    CHECK(!decide_quest_map_icon(
        QuestLifecycleStatus::Completed, QuestCategory::Side, true,
        true, true, true, false, false, false, 50.0f, 300.0f).should_show);
    CHECK(!decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Challenge, true,
        true, true, true, true, false, false, 50.0f, 300.0f).should_show);
    CHECK(decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Challenge, true,
        true, true, true, true, true, false, 50.0f, 300.0f).should_show);

    // Nearby-only filter respects scan radius.
    CHECK(decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Side, true,
        true, true, true, true, false, true, 250.0f, 300.0f).should_show);
    CHECK(!decide_quest_map_icon(
        QuestLifecycleStatus::NotStarted, QuestCategory::Side, true,
        true, true, true, true, false, true, 350.0f, 300.0f).should_show);

    // Localized tooltip description includes lifecycle, category, and distance.
    const std::string tt_en = build_quest_map_tooltip_description(
        QuestLifecycleStatus::NotStarted, QuestCategory::Side, UiLanguage::English,
        100.0f, 100.0f, 100.0f, 100.0f, 110.0f, 300.0f);
    CHECK(tt_en.find("Not Started") != std::string::npos);
    CHECK(tt_en.find("Side Quest") != std::string::npos);
    CHECK(tt_en.find("200 m N") != std::string::npos);
}

void config_quest_map_toggles_default_and_round_trip() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.show_quests_on_map);
    CHECK(cfg.map_show_not_started_quests);
    CHECK(cfg.map_show_in_progress_quests);
    CHECK(!cfg.map_show_completed_quests);
    CHECK(!cfg.map_quests_nearby_only);
    CHECK(!cfg.map_show_challenge_quests);

    cfg.show_quests_on_map = false;
    cfg.map_show_not_started_quests = false;
    cfg.map_show_in_progress_quests = false;
    cfg.map_show_completed_quests = true;
    cfg.map_quests_nearby_only = true;
    cfg.map_show_challenge_quests = true;

    const std::string ini = nax::qh::serialize_config(cfg);
    CHECK(ini.find("ShowQuestsOnMap=0\n") != std::string::npos);
    CHECK(ini.find("MapShowNotStartedQuests=0\n") != std::string::npos);
    CHECK(ini.find("MapShowInProgressQuests=0\n") != std::string::npos);
    CHECK(ini.find("MapShowCompletedQuests=1\n") != std::string::npos);
    CHECK(ini.find("MapQuestsNearbyOnly=1\n") != std::string::npos);
    CHECK(ini.find("MapShowChallengeQuests=1\n") != std::string::npos);

    auto reparsed = nax::qh::default_config();
    nax::qh::parse_config_string(ini, reparsed);
    CHECK(!reparsed.show_quests_on_map);
    CHECK(!reparsed.map_show_not_started_quests);
    CHECK(!reparsed.map_show_in_progress_quests);
    CHECK(reparsed.map_show_completed_quests);
    CHECK(reparsed.map_quests_nearby_only);
    CHECK(reparsed.map_show_challenge_quests);
}

void filter_and_sort_separates_available_completed_and_active_quests_and_prefers_exact_coords() {
    using namespace nax::qh;

    QuestEntry q_active{};
    q_active.mission_key = 10;
    q_active.title = "Active Side Quest";
    q_active.category = QuestCategory::Side;
    q_active.lifecycle = QuestLifecycleStatus::InProgress;
    q_active.is_active_journal_quest = true;

    QuestEntry q_avail{};
    q_avail.mission_key = 20;
    q_avail.title = "A Hearty Meal";
    q_avail.category = QuestCategory::Side;
    q_avail.lifecycle = QuestLifecycleStatus::NotStarted;
    q_avail.is_available_quest = true;
    QuestStepInfo s_approx{};
    s_approx.coord = ObjectiveCoord{true, 100.0f, 0.0f, 100.0f, 0.0f, CoordSource::LandmarkFallback, "Landmark: Varnia"};
    QuestStepInfo s_exact{};
    s_exact.coord = ObjectiveCoord{true, 250.0f, 0.0f, 250.0f, 0.0f, CoordSource::NpcSchedule, ""};
    q_avail.steps.push_back(s_approx);
    q_avail.steps.push_back(s_exact);
    resolve_best_objective(q_avail, 0.0f, 0.0f);
    CHECK(q_avail.best_coord.valid && q_avail.best_coord.source == CoordSource::NpcSchedule);

    QuestEntry q_done{};
    q_done.mission_key = 30;
    q_done.title = "Finished Tale";
    q_done.category = QuestCategory::Side;
    q_done.lifecycle = QuestLifecycleStatus::Completed;

    std::vector<QuestEntry> list = {q_active, q_avail, q_done};

    const auto active_ids = filter_and_sort_quests(list, QuestCategory::All, false, false, "");
    CHECK(active_ids.size() == 1 && list[active_ids[0]].mission_key == 10);

    const auto avail_ids = filter_and_sort_quests(list, QuestCategory::Available, false, false, "");
    CHECK(avail_ids.size() == 1 && list[avail_ids[0]].mission_key == 20);

    const auto done_ids = filter_and_sort_quests(list, QuestCategory::Completed, false, false, "");
    CHECK(done_ids.size() == 1 && list[done_ids[0]].mission_key == 30);
}

void main_quest_classification_and_sort_modes_distance_name_recent_work() {
    using namespace nax::qh;

    // Chapter story arcs (e.g. Demeniss Bound / Hernand in Chaos) classify as Main.
    CHECK(classify_quest_category("Mission_PlaceOutOfLight_01", "Quest_BloodCoronation_PlaceOutOfLight", 1) == QuestCategory::Main);
    CHECK(classify_quest_category("Mission_ThiefCave_01", "Quest_SplitHorn_Boss_ThiefCave", 1) == QuestCategory::Main);
    CHECK(classify_quest_category("Graymane_BaseCamp_Pailune_Start", "Quest_Graymane_BaseCamp_Pailune", 1) == QuestCategory::Main);

    QuestEntry q1{};
    q1.mission_key = 101;
    q1.title = "Zebra Quest";
    q1.category = QuestCategory::Main;
    q1.lifecycle = QuestLifecycleStatus::NotStarted;
    q1.is_available_quest = true;
    q1.accept_timestamp = 10;
    q1.best_coord = ObjectiveCoord{true, 100.0f, 0.0f, 100.0f, 0.0f, CoordSource::StageStatic, ""};
    q1.distance_m = 50.0f;

    QuestEntry q2{};
    q2.mission_key = 102;
    q2.title = "Alpha Quest";
    q2.category = QuestCategory::Main;
    q2.lifecycle = QuestLifecycleStatus::InProgress;
    q2.is_active_journal_quest = true;
    q2.accept_timestamp = 200;
    q2.best_coord = ObjectiveCoord{true, 500.0f, 0.0f, 500.0f, 0.0f, CoordSource::StageStatic, ""};
    q2.distance_m = 400.0f;

    std::vector<QuestEntry> qs = {q1, q2};

    // Main tab includes both active journal quests and unlocked Available Main quests.
    const auto by_dist = filter_and_sort_quests(qs, QuestCategory::Main, false, false, "", QuestSortMode::Distance);
    CHECK(by_dist.size() == 2 && qs[by_dist[0]].mission_key == 101 && qs[by_dist[1]].mission_key == 102);

    const auto by_name = filter_and_sort_quests(qs, QuestCategory::Main, false, false, "", QuestSortMode::Name);
    CHECK(by_name.size() == 2 && qs[by_name[0]].mission_key == 102 && qs[by_name[1]].mission_key == 101);

    const auto by_recent = filter_and_sort_quests(qs, QuestCategory::Main, false, false, "", QuestSortMode::Recent);
    CHECK(by_recent.size() == 2 && qs[by_recent[0]].mission_key == 102 && qs[by_recent[1]].mission_key == 101);
}

void unknown_merchant_category_labels_tooltips_and_config_round_trip() {
    auto cfg = nax::qh::default_config();
    CHECK(cfg.reveal_unknown_merchants_on_map);
    cfg.reveal_unknown_merchants_on_map = false;
    const std::string ini = nax::qh::serialize_config(cfg);
    CHECK(ini.find("RevealUnknownMerchantsOnMap=0") != std::string::npos);
    auto parsed = nax::qh::default_config();
    nax::qh::parse_config_string(ini, parsed);
    CHECK(!parsed.reveal_unknown_merchants_on_map);

    CHECK(nax::qh::format_merchant_category_label("Actor_Npc_Blacksmith", nax::qh::UiLanguage::English) == "Blacksmith");
    CHECK(nax::qh::format_merchant_category_label("Actor_Npc_Blacksmith", nax::qh::UiLanguage::German) == "Schmied");
    CHECK(nax::qh::format_merchant_category_label("MapIcon_Shop_Potion", nax::qh::UiLanguage::English) == "Alchemist / Apothecary");
    CHECK(nax::qh::format_merchant_category_label("MapIcon_Shop_Stable", nax::qh::UiLanguage::English) == "Stable Keeper");
    CHECK(nax::qh::format_merchant_category_label("UnknownCustomShop", nax::qh::UiLanguage::English) == "Merchant");

    const std::string desc = nax::qh::build_undiscovered_merchant_tooltip_description(
        "Actor_Npc_WeaponShop", nax::qh::UiLanguage::English, 100.0f, 10.0f, 100.0f, 200.0f, 10.0f, 100.0f);
    CHECK(desc.find("Weapon Merchant (Undiscovered)") != std::string::npos);
    CHECK(desc.find("100 m E") != std::string::npos);

    CHECK(nax::qh::classify_merchant_category("Shop_Pailune_Blacksmith") == nax::qh::MerchantCategory::Blacksmith);
    CHECK(nax::qh::classify_merchant_category("Schmied") == nax::qh::MerchantCategory::Blacksmith);
    CHECK(nax::qh::classify_merchant_category("Shop_Apothecary_Herb") == nax::qh::MerchantCategory::Apothecary);
    CHECK(nax::qh::classify_merchant_category("Npc_StableKeeper") == nax::qh::MerchantCategory::Stable);
    CHECK(nax::qh::classify_merchant_category("Quest_UnknownShopIcon") == nax::qh::MerchantCategory::Unknown);

    std::string tt_title;
    std::string tt_desc;
    nax::qh::build_undiscovered_merchant_tooltip(
        "Blacksmith", "Gideon", "Quest_UnknownShopIcon", nax::qh::UiLanguage::English,
        100.0f, 10.0f, 100.0f, 200.0f, 10.0f, 100.0f, tt_title, tt_desc);
    CHECK(tt_title == "Blacksmith");
    CHECK(tt_desc.find("Undiscovered - Gideon") != std::string::npos);
    CHECK(tt_desc.find("100 m E") != std::string::npos);

    nax::qh::build_undiscovered_merchant_tooltip(
        "", "", "Shop_Weapon_Pailune", nax::qh::UiLanguage::German,
        100.0f, 10.0f, 100.0f, 100.0f, 10.0f, 200.0f, tt_title, tt_desc);
    CHECK(tt_title == "Waffenhaendler");
    CHECK(tt_desc.find("Unentdeckt") != std::string::npos);
    CHECK(tt_desc.find("100 m N") != std::string::npos);
}

void undiscovered_poi_tooltip_formats_localized_title_distance_and_desc() {
    std::string title;
    std::string desc;
    nax::qh::build_undiscovered_poi_tooltip(
        "Kilnden Watchtower", "Old stone tower overlooking Hernand.", "MapIcon_Landmark_Tower",
        nax::qh::UiLanguage::English, 100.0f, 20.0f, 100.0f, 250.0f, 20.0f, 100.0f, title, desc);
    CHECK(title == "Kilnden Watchtower");
    CHECK(desc.find("Undiscovered") != std::string::npos);
    CHECK(desc.find("150 m E") != std::string::npos);
    CHECK(desc.find("Old stone tower overlooking Hernand.") != std::string::npos);

    nax::qh::build_undiscovered_poi_tooltip(
        "???", "???", "MapIcon_Facility_Forge_01",
        nax::qh::UiLanguage::German, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, title, desc);
    CHECK(title.find("Facility") != std::string::npos && title.find("Forge") != std::string::npos);
    CHECK(desc == "Unentdeckt");
}

void region_completion_summaries_aggregate_all_categories_and_percentages() {
    nax::qh::QuestWorldSnapshot snap{};
    nax::qh::QuestEntry q1{};
    q1.mission_key = 10;
    q1.region = nax::qh::WorldRegion::Hernand;
    q1.category = nax::qh::QuestCategory::Side;
    q1.lifecycle = nax::qh::QuestLifecycleStatus::Completed;
    snap.quests.push_back(q1);

    nax::qh::QuestEntry q2{};
    q2.mission_key = 11;
    q2.region = nax::qh::WorldRegion::Hernand;
    q2.category = nax::qh::QuestCategory::Side;
    q2.lifecycle = nax::qh::QuestLifecycleStatus::InProgress;
    snap.quests.push_back(q2);

    nax::qh::MemoryFragmentEntry m1{};
    m1.knowledge_key = 100;
    m1.region = nax::qh::WorldRegion::Hernand;
    m1.is_learned = true;
    snap.memory_fragments.push_back(m1);

    nax::qh::TeleporterEntry tp1{};
    tp1.knowledge_key = 200;
    tp1.region = nax::qh::WorldRegion::Pailune;
    tp1.is_unlocked = false;
    snap.teleporters.push_back(tp1);

    nax::qh::CompletionPoiEntry p1{};
    p1.unique_id = 300;
    p1.kind = nax::qh::CompletionPoiKind::MountTaming;
    p1.region = nax::qh::WorldRegion::Pailune;
    p1.is_completed = true;
    snap.completion_pois.push_back(p1);

    const auto sums = nax::qh::compute_region_completion_summaries(snap);
    CHECK(sums.size() == 8u);
    CHECK(sums[0].region == nax::qh::WorldRegion::All);
    CHECK(sums[0].overall().done == 3u);
    CHECK(sums[0].overall().total == 5u);
    CHECK(sums[1].region == nax::qh::WorldRegion::Hernand);
    CHECK(sums[1].quests.done == 1u && sums[1].quests.total == 2u);
    CHECK(sums[1].memories.done == 1u && sums[1].memories.total == 1u);
    CHECK(sums[2].region == nax::qh::WorldRegion::Pailune);
    CHECK(sums[2].teleporters.done == 0u && sums[2].teleporters.total == 1u);
    CHECK(sums[2].mounts.done == 1u && sums[2].mounts.total == 1u);
}

void cleanup_route_selects_nearest_missing_skips_excluded_and_detects_completion() {
    nax::qh::QuestWorldSnapshot snap{};
    snap.player_x = 100.0f;
    snap.player_y = 10.0f;
    snap.player_z = 100.0f;

    nax::qh::MemoryFragmentEntry m_near{};
    m_near.knowledge_key = 501;
    m_near.region = nax::qh::WorldRegion::Hernand;
    m_near.title = "Near Memory";
    m_near.is_learned = false;
    m_near.x = 140.0f; m_near.y = 10.0f; m_near.z = 100.0f;
    snap.memory_fragments.push_back(m_near);

    nax::qh::TeleporterEntry tp_far{};
    tp_far.knowledge_key = 601;
    tp_far.region = nax::qh::WorldRegion::Hernand;
    tp_far.title = "Far Nexus";
    tp_far.is_unlocked = false;
    tp_far.x = 400.0f; tp_far.y = 10.0f; tp_far.z = 100.0f;
    snap.teleporters.push_back(tp_far);

    nax::qh::CleanupRouteTarget target{};
    uint32_t rem = 0;
    CHECK(nax::qh::select_nearest_cleanup_target(
        snap, nax::qh::WorldRegion::Hernand, nax::qh::kCleanupMaskAll, {}, target, rem));
    CHECK(rem == 2u);
    CHECK(target.kind == nax::qh::CleanupTargetKind::Memory);
    CHECK(target.unique_id == 501u);
    CHECK(!nax::qh::is_cleanup_target_completed(snap, target.kind, target.unique_id));

    // Skipping the nearest target must select the next nearest (Far Nexus).
    std::vector<uint64_t> skipped = {target.route_key()};
    CHECK(nax::qh::select_nearest_cleanup_target(
        snap, nax::qh::WorldRegion::Hernand, nax::qh::kCleanupMaskAll, skipped, target, rem));
    CHECK(rem == 1u);
    CHECK(target.kind == nax::qh::CleanupTargetKind::Teleporter);
    CHECK(target.unique_id == 601u);

    // Marking the memory learned must be detected live.
    snap.memory_fragments[0].is_learned = true;
    CHECK(nax::qh::is_cleanup_target_completed(snap, nax::qh::CleanupTargetKind::Memory, 501u));
}

void completion_poi_classification_and_missing_only_filter_work() {
    CHECK(nax::qh::classify_completion_poi_kind("Knowledge_Mount_WildHorse_01", "Mounts") == nax::qh::CompletionPoiKind::MountTaming);
    CHECK(nax::qh::classify_completion_poi_kind("Knowledge_Faction_Greymane", "Factions") == nax::qh::CompletionPoiKind::Faction);
    CHECK(nax::qh::classify_completion_poi_kind("Knowledge_Book_OldChronicle", "Lore") == nax::qh::CompletionPoiKind::KnowledgeBook);
    CHECK(nax::qh::classify_completion_poi_kind("Knowledge_Puzzle_Tokamak_01", "World") == nax::qh::CompletionPoiKind::WorldPuzzleChest);
    CHECK(nax::qh::classify_completion_poi_kind("Knowledge_Node_Hernand_Castle", "Region") == nax::qh::CompletionPoiKind::LandmarkPoi);

    std::vector<nax::qh::CompletionPoiEntry> pois(2);
    pois[0].unique_id = 1; pois[0].title = "Done Book"; pois[0].kind = nax::qh::CompletionPoiKind::KnowledgeBook; pois[0].is_completed = true;
    pois[1].unique_id = 2; pois[1].title = "Missing Book"; pois[1].kind = nax::qh::CompletionPoiKind::KnowledgeBook; pois[1].is_completed = false;
    const auto missing = nax::qh::filter_and_sort_completion_pois(
        pois, nax::qh::WorldRegion::All, nax::qh::CompletionPoiKind::KnowledgeBook, false, "");
    CHECK(missing.size() == 1u && missing[0] == 1u);
}

void vendor_offer_search_filters_by_item_merchant_region_and_buyable() {
    std::vector<nax::qh::VendorItemOffer> offers(3);
    offers[0].item_name = "Iron Arrow"; offers[0].merchant_name = "Gideon"; offers[0].merchant_role = "Blacksmith";
    offers[0].region = nax::qh::WorldRegion::Hernand; offers[0].is_buyable = true; offers[0].has_coord = true; offers[0].distance_m = 120.0f;
    offers[1].item_name = "Iron Ingot"; offers[1].merchant_name = "Marta"; offers[1].merchant_role = "Material Merchant";
    offers[1].region = nax::qh::WorldRegion::Pailune; offers[1].is_buyable = true; offers[1].has_coord = true; offers[1].distance_m = 50.0f;
    offers[2].item_name = "Iron Scrap"; offers[2].merchant_name = "Gideon"; offers[2].merchant_role = "Blacksmith";
    offers[2].region = nax::qh::WorldRegion::Hernand; offers[2].is_buyable = false; offers[2].is_sellable = true; offers[2].has_coord = true; offers[2].distance_m = 120.0f;

    const auto buy_iron = nax::qh::filter_and_sort_vendor_offers(offers, nax::qh::WorldRegion::All, true, "iron");
    CHECK(buy_iron.size() == 2u);
    CHECK(buy_iron[0] == 1u); // closer (50m < 120m)
    CHECK(buy_iron[1] == 0u);

    const auto hernand_all = nax::qh::filter_and_sort_vendor_offers(offers, nax::qh::WorldRegion::Hernand, false, "Gideon");
    CHECK(hernand_all.size() == 2u);
}

void vendor_directory_groups_nearest_first_and_item_search_ranks_nearest_available() {
    using namespace nax::qh;
    std::vector<VendorItemOffer> offers(4);
    offers[0].npc_sched_idx = 100; offers[0].merchant_name = "Far Smith"; offers[0].merchant_role = "Blacksmith";
    offers[0].item_name = "Iron Arrow"; offers[0].region = WorldRegion::Hernand;
    offers[0].is_buyable = true; offers[0].has_coord = true; offers[0].distance_m = 400.0f;

    offers[1].npc_sched_idx = 200; offers[1].merchant_name = "Near Apothecary"; offers[1].merchant_role = "Apothecary";
    offers[1].item_name = "Iron Arrow"; offers[1].region = WorldRegion::Pailune;
    offers[1].is_buyable = true; offers[1].has_coord = true; offers[1].distance_m = 35.0f;

    offers[2].npc_sched_idx = 200; offers[2].merchant_name = "Near Apothecary"; offers[2].merchant_role = "Apothecary";
    offers[2].item_name = "Healing Potion"; offers[2].region = WorldRegion::Pailune;
    offers[2].is_buyable = true; offers[2].has_coord = true; offers[2].distance_m = 35.0f;

    offers[3].npc_sched_idx = 300; offers[3].merchant_name = "Sell Only Guy"; offers[3].merchant_role = "General Goods";
    offers[3].item_name = "Iron Arrow"; offers[3].region = WorldRegion::Pailune;
    offers[3].is_buyable = false; offers[3].is_sellable = true; offers[3].has_coord = true; offers[3].distance_m = 10.0f;

    const auto dir = build_vendor_directory(offers, WorldRegion::All, true);
    CHECK(dir.size() == 2u);
    CHECK(dir[0].npc_sched_idx == 200u); // nearest vendor first (35m < 400m)
    CHECK(dir[0].buyable_count == 2u);
    CHECK(dir[1].npc_sched_idx == 100u);

    // Category classification and per-vendor filtering
    CHECK(classify_vendor_item_category("", "Iron Arrow", "Apothecary") == VendorItemCategory::ConsumablesFood);
    CHECK(classify_vendor_item_category("", "Bolton Plate Armor", "Contribution") == VendorItemCategory::WeaponsGear);
    CHECK(classify_vendor_item_category("", "Berkei Barding", "Stable") == VendorItemCategory::MountsTransport);
    CHECK(classify_vendor_item_category("Item_Strongbox_Permit", "Personal Strongbox Permit", "Bank") == VendorItemCategory::SpecialMisc);

    // Search with Buy+Sell still puts buyable nearest vendor (35m) ahead of sell-only (10m) and far buyable (400m)
    const auto search = filter_and_sort_vendor_offers(offers, WorldRegion::All, false, "arrow");
    CHECK(search.size() == 3u);
    CHECK(search[0] == 1u); // buyable, 35m
    CHECK(search[1] == 0u); // buyable, 400m
    CHECK(search[2] == 3u); // sell-only, 10m
}

void progression_guide_orders_active_questlines_unlocked_steps_and_locked_prerequisites() {
    using namespace nax::qh;
    QuestWorldSnapshot snap{};
    snap.player_x = -9800.0f; snap.player_y = 650.0f; snap.player_z = 170.0f;

    // Questline 77 with 2 missions: M1 is Active, M2 is NotStarted -> M2 must be Locked behind M1.
    QuestEntry q1{};
    q1.mission_idx = 10; q1.mission_key = 1001; q1.parent_quest_idx = 77; q1.parent_quest_title = "Pailune Chain";
    q1.title = "Step One"; q1.region = WorldRegion::Pailune; q1.category = QuestCategory::Main;
    q1.lifecycle = QuestLifecycleStatus::InProgress; q1.is_active_journal_quest = true;
    q1.best_coord.valid = true; q1.best_coord.x = -9810.0f; q1.best_coord.y = 650.0f; q1.best_coord.z = 170.0f;

    QuestEntry q2{};
    q2.mission_idx = 11; q2.mission_key = 1002; q2.parent_quest_idx = 77; q2.parent_quest_title = "Pailune Chain";
    q2.title = "Step Two"; q2.region = WorldRegion::Pailune; q2.category = QuestCategory::Main;
    q2.lifecycle = QuestLifecycleStatus::NotStarted;
    q2.best_coord.valid = true; q2.best_coord.x = -9820.0f; q2.best_coord.y = 650.0f; q2.best_coord.z = 170.0f;

    // Standalone unlocked side quest
    QuestEntry q3{};
    q3.mission_idx = 20; q3.mission_key = 1003; q3.parent_quest_idx = 0xFFFFu;
    q3.title = "Leonard's Request"; q3.region = WorldRegion::Pailune; q3.category = QuestCategory::Side;
    q3.lifecycle = QuestLifecycleStatus::NotStarted;
    q3.best_coord.valid = true; q3.best_coord.x = -9850.0f; q3.best_coord.y = 650.0f; q3.best_coord.z = 170.0f;

    snap.quests = {q1, q2, q3};

    // Sky/Abyss teleporter
    TeleporterEntry tp{};
    tp.knowledge_key = 5001; tp.title = "Tree of Slumber Nexus"; tp.region = WorldRegion::Abyss;
    tp.kind = TeleporterKind::SkyIsland; tp.is_unlocked = false;
    tp.x = -9788.0f; tp.y = 1810.0f; tp.z = 228.0f; tp.distance_m = 60.0f;
    snap.teleporters = {tp};

    const auto guide = build_progression_guide(snap, WorldRegion::Pailune, UiLanguage::English);
    CHECK(guide.size() == 3u);
    CHECK(guide[0].tier == ProgressionTier::ActiveQuestline && guide[0].title == "Step One");
    CHECK(guide[0].unlock_explanation.find("Step Two") != std::string::npos);
    CHECK(guide[1].tier == ProgressionTier::UnlockedNextStep && guide[1].title == "Leonard's Request");
    CHECK(guide[1].unlock_explanation.find("Trust") != std::string::npos);
    CHECK(guide[2].tier == ProgressionTier::LockedPrerequisite && guide[2].title == "Step Two");
    CHECK(guide[2].unlock_explanation.find("Step One") != std::string::npos);

    const auto abyss_guide = build_progression_guide(snap, WorldRegion::Abyss, UiLanguage::English);
    CHECK(abyss_guide.size() == 1u);
    CHECK(abyss_guide[0].is_sky_layer);
    CHECK(abyss_guide[0].unlock_explanation.find("Abyss") != std::string::npos);

    // Category mask filtering: toggling off Quests leaves only Teleporters/Memories/POIs in the progression guide.
    const auto tp_only = build_progression_guide(snap, WorldRegion::All, UiLanguage::English, kCleanupMaskTeleporters);
    CHECK(tp_only.size() == 1u && tp_only[0].kind == CleanupTargetKind::Teleporter);

    const std::string abyss_hint = build_region_progression_hint(snap, WorldRegion::Abyss, UiLanguage::English);
    CHECK(abyss_hint.find("0/1") != std::string::npos);

    // filter_and_sort_quests in Distance mode must rank unlocked/in-progress quests ahead of chain-locked later steps even when the locked step is closer.
    snap.quests[0].distance_m = 500.0f; // Step One (Active, 500m)
    snap.quests[1].distance_m = 20.0f;  // Step Two (Chain-locked behind Step One, 20m)
    snap.quests[1].is_available_quest = true;
    snap.quests[2].distance_m = 100.0f; // Leonard's Request (Unlocked standalone, 100m)
    snap.quests[2].is_available_quest = true;
    const auto sorted_all = filter_and_sort_quests(snap.quests, QuestCategory::All, true, false, "", QuestSortMode::Distance);
    CHECK(sorted_all.size() == 3u);
    CHECK(sorted_all[2] == 1u); // Chain-locked Step Two is pushed to the bottom despite being closest (20m)
}

void puzzle_and_abyss_guide_classifies_puzzles_and_attaches_solutions() {
    using namespace nax::qh;
    QuestWorldSnapshot snap{};
    snap.player_x = -9800.0f; snap.player_y = 650.0f; snap.player_z = 170.0f;

    TeleporterEntry tp{};
    tp.knowledge_key = 6001; tp.title = "Spire of Dawn"; tp.region = WorldRegion::Abyss;
    tp.kind = TeleporterKind::SkyIsland; tp.is_unlocked = false;
    tp.x = -9788.0f; tp.y = 1810.0f; tp.z = 228.0f; tp.distance_m = 60.0f;
    snap.teleporters = {tp};

    CompletionPoiEntry p1{};
    p1.unique_id = 7001; p1.kind = CompletionPoiKind::WorldPuzzleChest; p1.region = WorldRegion::Hernand;
    p1.title = "Sunrise Plains Statue Ruins"; p1.internal_name = "Puzzle_Statue_Sunrise";
    p1.has_coord = true; p1.x = -9700.0f; p1.y = 640.0f; p1.z = 200.0f; p1.distance_m = 105.0f;

    CompletionPoiEntry p2{};
    p2.unique_id = 7002; p2.kind = CompletionPoiKind::WorldPuzzleChest; p2.region = WorldRegion::Abyss;
    p2.title = "Tree of Slumber Braziers"; p2.internal_name = "Abyss_Brazier_Slumber";
    p2.has_coord = true; p2.x = -9788.0f; p2.y = 1810.0f; p2.z = 228.0f; p2.distance_m = 80.0f;

    snap.completion_pois = {p1, p2};

    const auto all_puz = build_puzzle_and_abyss_guide(snap, WorldRegion::All, PuzzleGuideCategory::All, false, UiLanguage::English);
    CHECK(all_puz.size() == 3u);
    CHECK(all_puz[0].category == PuzzleGuideCategory::AbyssUnlock);
    CHECK(all_puz[0].solution_text.find("Axiom Force") != std::string::npos);

    const auto statues = build_puzzle_and_abyss_guide(snap, WorldRegion::All, PuzzleGuideCategory::StatueRuin, false, UiLanguage::English);
    CHECK(statues.size() == 1u);
    CHECK(statues[0].solution_text.find("inward") != std::string::npos);

    const auto braziers = build_puzzle_and_abyss_guide(snap, WorldRegion::All, PuzzleGuideCategory::BrazierElemental, false, UiLanguage::English);
    CHECK(braziers.size() == 1u);
    CHECK(braziers[0].solution_text.find("Ignite") != std::string::npos);
}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-default-ini") == 0) {
        const std::string out_utf8 = argv[2];
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, out_utf8.c_str(), -1, nullptr, 0);
        std::wstring out_w(static_cast<size_t>(wlen > 0 ? wlen - 1 : 0), L'\0');
        if (wlen > 1) {
            MultiByteToWideChar(CP_UTF8, 0, out_utf8.c_str(), -1, out_w.data(), wlen - 1);
        }
        if (!nax::qh::save_config_file_atomic(out_w, nax::qh::default_config())) {
            std::cerr << "Failed to write default NaxQuestHelper.ini\n";
            return 1;
        }
        return 0;
    }

    run_test("config_defaults_avoid_autoloot_hotkey_collisions", config_defaults_avoid_autoloot_hotkey_collisions);
    run_test("config_parses_utf8_bom_locale_floats_and_clamps_out_of_range", config_parses_utf8_bom_locale_floats_and_clamps_out_of_range);
    run_test("config_rejects_unsafe_hotkeys_and_never_unbinds_menu", config_rejects_unsafe_hotkeys_and_never_unbinds_menu);
    run_test("config_atomic_save_and_reload_round_trip", config_atomic_save_and_reload_round_trip);
    run_test("coordinate_validation_and_compass_bearing_match_hernand_geometry", coordinate_validation_and_compass_bearing_match_hernand_geometry);
    run_test("resolve_best_objective_prefers_active_then_upcoming_step_coord", resolve_best_objective_prefers_active_then_upcoming_step_coord);
    run_test("filter_and_sort_hides_challenges_matches_required_items_and_ranks_recent_first", filter_and_sort_hides_challenges_matches_required_items_and_ranks_recent_first);
    run_test("identifier_tokenizer_splits_snake_and_camel_case_and_drops_noise", identifier_tokenizer_splits_snake_and_camel_case_and_drops_noise);
    run_test("filter_and_sort_strict_weak_ordering_handles_close_distances_and_nan", filter_and_sort_strict_weak_ordering_handles_close_distances_and_nan);
    run_test("config_digit_hotkeys_round_trip_and_negative_u32_rejected", config_digit_hotkeys_round_trip_and_negative_u32_rejected);
    run_test("config_reload_rejects_empty_file_and_preserves_existing_settings", config_reload_rejects_empty_file_and_preserves_existing_settings);
    run_test("config_semicolon_hotkey_and_zero_based_pin_uid_sentinel", config_semicolon_hotkey_and_zero_based_pin_uid_sentinel);
    run_test("filter_and_sort_shows_only_active_journal_quests_by_default_and_ranks_them_first", filter_and_sort_shows_only_active_journal_quests_by_default_and_ranks_them_first);
    run_test("elevation_delta_formats_up_down_and_same_floor_cleanly", elevation_delta_formats_up_down_and_same_floor_cleanly);
    run_test("memory_fragment_region_classification_and_learned_filtering_work", memory_fragment_region_classification_and_learned_filtering_work);
    run_test("bounty_filtering_and_status_ranking_prioritize_active_then_nearest_open", bounty_filtering_and_status_ranking_prioritize_active_then_nearest_open);
    run_test("config_hide_learned_memories_on_map_defaults_true_and_round_trips", config_hide_learned_memories_on_map_defaults_true_and_round_trips);
    run_test("config_reveal_teleporters_on_map_defaults_true_and_round_trips", config_reveal_teleporters_on_map_defaults_true_and_round_trips);
    run_test("config_keep_carried_actor_on_teleport_defaults_true_and_round_trips", config_keep_carried_actor_on_teleport_defaults_true_and_round_trips);
    run_test("teleporter_map_icon_decision_splits_enabled_blue_and_missing_grey", teleporter_map_icon_decision_splits_enabled_blue_and_missing_grey);
    run_test("teleporter_region_classification_and_missing_first_sorting_work", teleporter_region_classification_and_missing_first_sorting_work);
    run_test("config_show_minimap_icons_on_world_map_defaults_true_and_round_trips", config_show_minimap_icons_on_world_map_defaults_true_and_round_trips);
    run_test("minimap_mirror_whitelist_accepts_useful_icons_and_rejects_worldmap_duplicates", minimap_mirror_whitelist_accepts_useful_icons_and_rejects_worldmap_duplicates);
    run_test("minimap_tooltip_description_includes_localized_category_distance_and_elevation", minimap_tooltip_description_includes_localized_category_distance_and_elevation);
    run_test("nearby_clutter_prop_filter_and_friendly_gimmick_name_formatter_clean_raw_ids", nearby_clutter_prop_filter_and_friendly_gimmick_name_formatter_clean_raw_ids);
    run_test("nearby_all_resources_classifies_crops_wildlife_drops_and_excludes_housing_and_villagers", nearby_all_resources_classifies_crops_wildlife_drops_and_excludes_housing_and_villagers);
    run_test("nearby_search_synonyms_expand_barley_and_meat_queries_for_crops_and_wildlife", nearby_search_synonyms_expand_barley_and_meat_queries_for_crops_and_wildlife);
    run_test("nearby_word_boundaries_reject_substring_false_positives_and_housing_chests", nearby_word_boundaries_reject_substring_false_positives_and_housing_chests);
    run_test("config_ui_scale_percent_defaults_clamps_and_round_trips", config_ui_scale_percent_defaults_clamps_and_round_trips);
    run_test("dynamic_quest_landmark_fallback_matches_step_quest_desc_and_stage_safely", dynamic_quest_landmark_fallback_matches_step_quest_desc_and_stage_safely);
    run_test("uimap_vtable_probe_counts_full_table_when_sibling_mod_patches_arbitrary_slot", uimap_vtable_probe_counts_full_table_when_sibling_mod_patches_arbitrary_slot);
    run_test("uimap_vtable_sync_mirrors_later_rdata_patches_without_clobbering_our_hooks", uimap_vtable_sync_mirrors_later_rdata_patches_without_clobbering_our_hooks);
    run_test("uimap_vtable_chain_detection_recognizes_sibling_heap_clone_containing_our_hooks", uimap_vtable_chain_detection_recognizes_sibling_heap_clone_containing_our_hooks);
    run_test("non_map_ui_frame_candidate_rejects_worldmap_and_minimap_objects_and_vtables", non_map_ui_frame_candidate_rejects_worldmap_and_minimap_objects_and_vtables);
    run_test("single_slot_vtable_sync_mirrors_non_hooked_slots_and_preserves_update_hook", single_slot_vtable_sync_mirrors_non_hooked_slots_and_preserves_update_hook);
    run_test("hide_learned_memories_filter_excludes_boss_rematch_memory_fragments", hide_learned_memories_filter_excludes_boss_rematch_memory_fragments);
    run_test("chinese_language_config_labels_and_search_synonyms_work", chinese_language_config_labels_and_search_synonyms_work);
    run_test("quest_map_icon_decision_uses_distinct_icons_rejects_approximate_coords_and_honors_toggles", quest_map_icon_decision_uses_distinct_icons_rejects_approximate_coords_and_honors_toggles);
    run_test("config_quest_map_toggles_default_and_round_trip", config_quest_map_toggles_default_and_round_trip);
    run_test("filter_and_sort_separates_available_completed_and_active_quests_and_prefers_exact_coords", filter_and_sort_separates_available_completed_and_active_quests_and_prefers_exact_coords);
    run_test("main_quest_classification_and_sort_modes_distance_name_recent_work", main_quest_classification_and_sort_modes_distance_name_recent_work);
    run_test("unknown_merchant_category_labels_tooltips_and_config_round_trip", unknown_merchant_category_labels_tooltips_and_config_round_trip);
    run_test("undiscovered_poi_tooltip_formats_localized_title_distance_and_desc", undiscovered_poi_tooltip_formats_localized_title_distance_and_desc);
    run_test("region_completion_summaries_aggregate_all_categories_and_percentages", region_completion_summaries_aggregate_all_categories_and_percentages);
    run_test("cleanup_route_selects_nearest_missing_skips_excluded_and_detects_completion", cleanup_route_selects_nearest_missing_skips_excluded_and_detects_completion);
    run_test("completion_poi_classification_and_missing_only_filter_work", completion_poi_classification_and_missing_only_filter_work);
    run_test("vendor_offer_search_filters_by_item_merchant_region_and_buyable", vendor_offer_search_filters_by_item_merchant_region_and_buyable);
    run_test("vendor_directory_groups_nearest_first_and_item_search_ranks_nearest_available", vendor_directory_groups_nearest_first_and_item_search_ranks_nearest_available);
    run_test("progression_guide_orders_active_questlines_unlocked_steps_and_locked_prerequisites", progression_guide_orders_active_questlines_unlocked_steps_and_locked_prerequisites);
    run_test("puzzle_and_abyss_guide_classifies_puzzles_and_attaches_solutions", puzzle_and_abyss_guide_classifies_puzzles_and_attaches_solutions);
    run_test("config_fluent_ui_and_world_map_dock_options_default_and_round_trip", []() {
        auto cfg = nax::qh::default_config();
        CHECK(cfg.use_acrylic_backdrop == true);
        CHECK(cfg.world_map_auto_dock == false);
        CHECK(cfg.world_map_center_on_pin == true);

        cfg.use_acrylic_backdrop = false;
        cfg.world_map_auto_dock = true;
        cfg.world_map_center_on_pin = false;
        const std::string ini = nax::qh::serialize_config(cfg);
        CHECK(ini.find("UseAcrylicBackdrop=0") != std::string::npos);
        CHECK(ini.find("WorldMapAutoDock=1") != std::string::npos);
        CHECK(ini.find("WorldMapCenterOnPin=0") != std::string::npos);

        auto parsed = nax::qh::default_config();
        nax::qh::parse_config_string(ini, parsed);
        CHECK(parsed.use_acrylic_backdrop == false);
        CHECK(parsed.world_map_auto_dock == true);
        CHECK(parsed.world_map_center_on_pin == false);
    });
    run_test("puzzle_guide_returns_specific_walkthroughs_and_excludes_housing_nexus", []() {
        using namespace nax::qh;
        QuestWorldSnapshot snap{};
        snap.player_x = -9800.0f; snap.player_y = 650.0f; snap.player_z = 200.0f;

        TeleporterEntry tp_tree{};
        tp_tree.knowledge_key = 101;
        tp_tree.title = "Sky Island Nexus #31 (Tree of Slumber)";
        tp_tree.near_landmark = "Tree of Slumber";
        tp_tree.region = WorldRegion::Abyss;
        tp_tree.kind = TeleporterKind::SkyIsland;
        tp_tree.x = -9789.0f; tp_tree.y = 1801.0f; tp_tree.z = 162.0f;
        tp_tree.distance_m = 88.0f;

        TeleporterEntry tp_house{};
        tp_house.knowledge_key = 102;
        tp_house.title = "Housing Nexus - Pailunecampsite";
        tp_house.region = WorldRegion::Abyss;
        tp_house.kind = TeleporterKind::Housing;
        tp_house.x = -9850.0f; tp_house.y = 660.0f; tp_house.z = 210.0f;
        tp_house.distance_m = 109.0f;

        CompletionPoiEntry poi_ice{};
        poi_ice.unique_id = 201;
        poi_ice.title = "Ice Cradle";
        poi_ice.region = WorldRegion::Abyss;
        poi_ice.kind = CompletionPoiKind::WorldPuzzleChest;
        poi_ice.has_coord = true;
        poi_ice.x = -9000.0f; poi_ice.y = 1900.0f; poi_ice.z = 500.0f;
        poi_ice.distance_m = 900.0f;

        snap.teleporters = {tp_tree, tp_house};
        snap.completion_pois = {poi_ice};

        const auto items = build_puzzle_and_abyss_guide(
            snap, WorldRegion::All, PuzzleGuideCategory::All, false, UiLanguage::English);
        CHECK(items.size() == 2u);
        CHECK(items[0].title.find("Tree of Slumber") != std::string::npos);
        CHECK(items[0].solution_text.find("Sword-stab") != std::string::npos);
        CHECK(items[1].title == "Ice Cradle");
        CHECK(items[1].solution_text.find("5 -> 1 -> 2 -> 3 -> 4 -> 5 -> 1 -> 1") != std::string::npos);

        // Verify Ancient Ruins puzzles (Hidden Chamber of Wisdom, Screaming Vault, Timberdale Cliff) return exact solutions.
        CompletionPoiEntry poi_wisdom{};
        poi_wisdom.unique_id = 202; poi_wisdom.title = "Hidden Chamber of Wisdom";
        poi_wisdom.region = WorldRegion::Pailune; poi_wisdom.kind = CompletionPoiKind::WorldPuzzleChest;
        poi_wisdom.has_coord = true; poi_wisdom.x = -9500.0f; poi_wisdom.y = 650.0f; poi_wisdom.z = 200.0f; poi_wisdom.distance_m = 300.0f;

        CompletionPoiEntry poi_vault{};
        poi_vault.unique_id = 203; poi_vault.title = "The Screaming Vault";
        poi_vault.region = WorldRegion::Demeniss; poi_vault.kind = CompletionPoiKind::WorldPuzzleChest;
        poi_vault.has_coord = true; poi_vault.x = -5000.0f; poi_vault.y = 500.0f; poi_vault.z = 100.0f; poi_vault.distance_m = 1200.0f;

        CompletionPoiEntry poi_cliff{};
        poi_cliff.unique_id = 204; poi_cliff.title = "Timberdale Cliff Ruins";
        poi_cliff.region = WorldRegion::Delesyia; poi_cliff.kind = CompletionPoiKind::WorldPuzzleChest;
        poi_cliff.has_coord = true; poi_cliff.x = -4000.0f; poi_cliff.y = 500.0f; poi_cliff.z = 100.0f; poi_cliff.distance_m = 1500.0f;

        // Coordinate-less abstract lore entry must be excluded so every row has a location and Pin button.
        CompletionPoiEntry poi_nocoord{};
        poi_nocoord.unique_id = 205; poi_nocoord.title = "Abyss Nexus";
        poi_nocoord.region = WorldRegion::Abyss; poi_nocoord.kind = CompletionPoiKind::WorldPuzzleChest;
        poi_nocoord.has_coord = false;

        // Inline <br/> markup in game descriptions must be stripped cleanly.
        CompletionPoiEntry poi_markup{};
        poi_markup.unique_id = 206; poi_markup.title = "Skypillar Archipelago";
        poi_markup.description = "Line one.<br/>Line two.";
        poi_markup.region = WorldRegion::Abyss; poi_markup.kind = CompletionPoiKind::WorldPuzzleChest;
        poi_markup.has_coord = true; poi_markup.x = -3000.0f; poi_markup.y = 1900.0f; poi_markup.z = 100.0f; poi_markup.distance_m = 2000.0f;

        snap.completion_pois = {poi_wisdom, poi_vault, poi_cliff, poi_nocoord, poi_markup};
        const auto ruins = build_puzzle_and_abyss_guide(
            snap, WorldRegion::All, PuzzleGuideCategory::All, false, UiLanguage::English);
        CHECK(ruins.size() == 5u);
        CHECK(ruins[1].solution_text.find("Wind = Top-Middle") != std::string::npos);
        CHECK(ruins[2].solution_text.find("stick figure with bow") != std::string::npos);
        CHECK(ruins[3].solution_text.find("2nd from right") != std::string::npos);
        CHECK(ruins[4].solution_text.find("<br/>") == std::string::npos);
        CHECK(ruins[4].solution_text.find("Line one. Line two.") != std::string::npos);
    });
    run_test("chinese_completion_tab_progression_guide_formats_final_step_without_crashing", []() {
        using namespace nax::qh;
        QuestWorldSnapshot snap{};
        snap.player_x = -9800.0f; snap.player_y = 650.0f; snap.player_z = 200.0f;

        // Multi-step questline where the final step is active (previously crashed in Chinese due to %s/%zu order mismatch).
        QuestEntry q1{};
        q1.mission_idx = 10; q1.mission_key = 5001; q1.parent_quest_idx = 88; q1.parent_quest_title = "Pailune Chain";
        q1.title = "Step 1"; q1.region = WorldRegion::Pailune; q1.category = QuestCategory::Main;
        q1.lifecycle = QuestLifecycleStatus::Completed;

        QuestEntry q2{};
        q2.mission_idx = 11; q2.mission_key = 5002; q2.parent_quest_idx = 88; q2.parent_quest_title = "Pailune Chain";
        q2.title = "Final Step"; q2.region = WorldRegion::Pailune; q2.category = QuestCategory::Main;
        q2.lifecycle = QuestLifecycleStatus::InProgress; q2.is_active_journal_quest = true;
        q2.best_coord.valid = true; q2.best_coord.x = -9810.0f; q2.best_coord.y = 650.0f; q2.best_coord.z = 200.0f;

        snap.quests = {q1, q2};
        const auto items = build_progression_guide(snap, WorldRegion::All, UiLanguage::Chinese, kCleanupMaskQuests);
        CHECK(items.size() == 1u);
        CHECK(items[0].unlock_explanation.find("2/2") != std::string::npos);
        CHECK(items[0].unlock_explanation.find("Pailune Chain") != std::string::npos);

        // Verify teleporter_unlock_hint returns specific instructions only when known and empty otherwise.
        TeleporterEntry tp_spec{};
        tp_spec.title = "Sky Island Nexus #31 (Tree of Slumber)";
        CHECK(teleporter_unlock_hint(tp_spec, UiLanguage::English).find("Sword-stab") != std::string::npos);
        TeleporterEntry tp_plain{};
        tp_plain.title = "Region Cave";
        CHECK(teleporter_unlock_hint(tp_plain, UiLanguage::English).empty());
    });
    run_test("world_map_marker_tooltips_include_distance_and_explanations", []() {
        using namespace nax::qh;

        // 1. Active Mod Pin tooltip includes label, distance, compass, elevation, and sanitized detail.
        const std::string pin_tt = build_mod_pin_tooltip_description(
            "Tree of Slumber", "Step 1.<br/>Sword-stab the glowing crystal.",
            UiLanguage::English, 100.0f, 50.0f, 100.0f, 100.0f, 80.0f, 250.0f);
        CHECK(pin_tt.find("Tree of Slumber") != std::string::npos);
        CHECK(pin_tt.find("150 m N") != std::string::npos);
        CHECK(pin_tt.find("30m") != std::string::npos);
        CHECK(pin_tt.find("<br/>") == std::string::npos);
        CHECK(pin_tt.find("Sword-stab") != std::string::npos);

        // 2. Quest marker tooltip includes status, category, distance, and objective explanation.
        const std::string quest_tt = build_quest_map_tooltip_description(
            QuestLifecycleStatus::InProgress, QuestCategory::Side, UiLanguage::English,
            100.0f, 50.0f, 100.0f, 100.0f, 50.0f, 300.0f, "Collect 2 Short Hair Hides");
        CHECK(quest_tt.find("In Progress") != std::string::npos);
        CHECK(quest_tt.find("200 m N") != std::string::npos);
        CHECK(quest_tt.find("Collect 2 Short Hair Hides") != std::string::npos);

        // 3. Unactivated Grey Abyss Nexus tooltip includes distance and specific unlock hint or fallback.
        TeleporterEntry tp_sky{};
        tp_sky.title = "Sky Island Nexus #31 (Tree of Slumber)";
        tp_sky.kind = TeleporterKind::SkyIsland;
        tp_sky.x = 100.0f; tp_sky.y = 1150.0f; tp_sky.z = 220.0f;
        const std::string tp_sky_tt = build_teleporter_map_tooltip_description(
            tp_sky, UiLanguage::English, 100.0f, 50.0f, 100.0f);
        CHECK(tp_sky_tt.find("Missing") != std::string::npos);
        CHECK(tp_sky_tt.find("120 m N") != std::string::npos);
        CHECK(tp_sky_tt.find("Sword-stab") != std::string::npos);

        TeleporterEntry tp_field{};
        tp_field.title = "Region Cave";
        tp_field.kind = TeleporterKind::Field;
        tp_field.x = 200.0f; tp_field.y = 50.0f; tp_field.z = 100.0f;
        const std::string tp_field_tt = build_teleporter_map_tooltip_description(
            tp_field, UiLanguage::German, 100.0f, 50.0f, 100.0f);
        CHECK(tp_field_tt.find("Fehlt") != std::string::npos);
        CHECK(tp_field_tt.find("100 m E") != std::string::npos);
        CHECK(tp_field_tt.find("Abyss-Nexus-Pad") != std::string::npos);

        // 4. Puzzle gimmick minimap tooltip includes localized category, distance, and interaction hint.
        const std::string bat_en = build_minimap_tooltip_description(
            kTexGimmickKuKuBattery, UiLanguage::English, 100.0f, 50.0f, 100.0f, 100.0f, 50.0f, 150.0f);
        CHECK(bat_en.find("Power Source / Battery") != std::string::npos);
        CHECK(bat_en.find("50 m N") != std::string::npos);
        CHECK(bat_en.find("battery slot") != std::string::npos);

        const std::string bat_zh = build_minimap_tooltip_description(
            kTexGimmickKuKuBattery, UiLanguage::Chinese, 100.0f, 50.0f, 100.0f, 100.0f, 50.0f, 150.0f);
        CHECK(bat_zh.find("能源 / 电池") != std::string::npos);
        CHECK(bat_zh.find("电池插槽") != std::string::npos);
    });
    run_test("mount_unlock_guide_filters_categories_searches_and_matches_landmarks", []() {
        using namespace nax::qh;
        QuestWorldSnapshot snap{};
        snap.player_x = 0.0f; snap.player_y = 100.0f; snap.player_z = 0.0f;

        CompletionPoiEntry poi{};
        poi.unique_id = 9001;
        poi.title = "Wyvern's Cradle";
        poi.has_coord = true;
        poi.x = 0.0f; poi.y = 150.0f; poi.z = 500.0f;
        snap.completion_pois = {poi};

        const auto all_en = build_mount_unlock_guide(snap, MountGuideCategory::All, "", UiLanguage::English);
        CHECK(all_en.size() == 14u);
        CHECK(all_en[0].name.find("Wyvern") != std::string::npos);
        CHECK(all_en[0].steps.size() == 5u);
        CHECK(all_en[0].steps[2].find("Focused Force Palm") != std::string::npos);
        CHECK(all_en[0].has_coord);
        CHECK(all_en[0].matched_landmark == "Wyvern's Cradle");

        const auto horses = build_mount_unlock_guide(snap, MountGuideCategory::LegendaryHorses, "", UiLanguage::German);
        CHECK(horses.size() == 3u);
        CHECK(horses[0].name.find("Royler") != std::string::npos);

        const auto search_atag = build_mount_unlock_guide(snap, MountGuideCategory::All, "Zargan", UiLanguage::Chinese);
        CHECK(search_atag.size() == 1u);
        CHECK(search_atag[0].name.find("A.T.A.G.") != std::string::npos);
        CHECK(search_atag[0].steps.size() == 4u);
    });

    std::cout << "\nNax-QuestHelper unit tests: " << g_passed << " passed, " << g_failed << " failed.\n";
    return (g_failed == 0) ? 0 : 1;
}

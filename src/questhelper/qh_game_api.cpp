#include "qh_game_api.h"
#include "qh_vtable_chain.h"

#include "../common/aob_scanner.h"
#include "../common/logger.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace nax::qh {

namespace {

constexpr uint16_t kOpcodePickUpItemOnceTimer = 0x080E;
constexpr uint16_t kBagTypeMainInventory = 1;
constexpr uint32_t kMaxInventoryBags = 64;
constexpr uint16_t kMaxSaneInventorySlots = 2000;
constexpr size_t kItemStructSize = 0xC8;
constexpr uint8_t kActorTypeGimmick = 7;
constexpr uint8_t kGimmickFlagActive = 0x01;
constexpr uint8_t kGimmickFlagBlockedMask = 0x02 | 0x04 | 0x20 | 0x80;
constexpr size_t kMaxServerHandlerSize = 0x40;
constexpr size_t kServerHandlerVtableSlots = 8;
constexpr size_t kInfoEntryStride = 0x30;
constexpr size_t kMissionReqEntryStride = 0x38;
constexpr size_t kPinVectorEntryStride = 0x18;
constexpr uint64_t kPostLoadSettleMs = 2000;
constexpr uint64_t kPinInFlightTimeoutMs = 3000;
constexpr uint32_t kMaxMissionRows = 16384;
constexpr uint32_t kMaxLoadedActors = 8192;

// ClientActorManager + 0x118 per-frame tick helper vtable slot (+0x188 / 8 = 49).
constexpr size_t kTickObjOffset = 0x118;
constexpr size_t kTickVtableSlot = 0x188 / sizeof(uintptr_t); // 49
constexpr size_t kMinVtableSlots = kTickVtableSlot + 1;
constexpr size_t kMaxVtableSlots = 512;

// UIMapManager (UIGamePlayControlRootWorldMap / MiniMap) slot constants live in qh_vtable_chain.h.
constexpr size_t kMaxUiMapHooks = 8;
constexpr size_t kMaxTrackedTeleporterPads = 512;
constexpr size_t kMaxMirroredMinimapIcons = 256;
constexpr size_t kMaxQuestMapIcons = 512;
constexpr uint8_t kMapIconTypeLevelGimmick = 0x0Eu;
constexpr size_t kUiMapIconOffsetKey = 0xC8;
constexpr size_t kUiMapIconOffsetNpcSchedIdx = 0xD8; // Verified at 0x141012F34: mov ebx, dword ptr [rsi + 0xD8] -> g_npc_schedule_info_mgr
constexpr size_t kUiMapIconOffsetNodeIdx = 0xDC;     // Verified at 0x141010884: movzx eax, word ptr [r14 + 0xDC] -> g_node_info_mgr
constexpr size_t kUiMapIconOffsetTex = 0xDE;
constexpr size_t kUiMapIconOffsetPos = 0xE0;
constexpr size_t kUiMapIconOffsetDefaultIconElem = 0x118; // Child "DefaultIcon" UIElement* on both WorldMapIcon and MiniMapIcon
constexpr size_t kUiMapIconOffsetUid = 0x1B0;
constexpr size_t kUiMapIconOffsetIsDiscovered = 0x1E6; // Verified at 0x140FE7397: cmp byte ptr [rdi + 0x1E6], 0 (0 = '?' undiscovered, 1 = discovered)
constexpr size_t kUiElemOffsetStyle = 0x20;
constexpr uint8_t kUiStylePropBackgroundImage = 0x26u;
constexpr size_t kWorldMapIconOffsetIsTeleportable = 0x2A6;
constexpr size_t kWorldMapIconOffsetIsLevelGimmick = 0x2A7;
constexpr size_t kWorldMapIconOffsetIsWorldMapVisible = 0x2A8; // Copied from UIMapTextureInfo+0x38 at 0x140FC944D
constexpr size_t kUiMapTexInfoOffsetWorldMapVisible = 0x38;
constexpr size_t kUiMapTexInfoOffsetMinScale = 0x74;
constexpr size_t kUiMapTexInfoOffsetMaxScale = 0x78;
constexpr size_t kUiMapTexInfoOffsetNameLoc = 0xB8; // Verified at 0x140FE5E5C: UIMapTextureInfo+0xB8 ILocString* display name
constexpr size_t kNodeInfoOffsetParentIdx = 0x1A;   // Verified at 0x14192FD4E: parent node_idx (0xFFFF if top-level)
constexpr size_t kNodeInfoOffsetIconStrIdx = 0xC8;  // Verified at 0x1411C36F7: UIStringTable index for node icon artwork
constexpr size_t kNodeInfoOffsetBaseNameLoc = 0x118;// Verified at 0x14192FDCB: ILocString* base name
constexpr size_t kNodeInfoOffsetDiscNameLoc = 0x138;// Verified at 0x14192FD58: ILocString* discovered/sub-node name
constexpr size_t kNodeInfoOffsetBaseDescLoc = 0x158;// Verified at 0x1411C4545: ILocString* base description
constexpr size_t kNodeInfoOffsetDiscDescLoc = 0x178;// Verified at 0x1411C445F: ILocString* discovered description
constexpr float kMirroredIconWorldMapMinScale = 0.65f;
constexpr float kMirroredIconWorldMapMaxScale = 1.0f;
constexpr size_t kUiMapRootOffsetStaticIconCount = 0x15C;      // Live static/gimmick-icon group count in UIMapManager+0x170
constexpr size_t kUiMapRootOffsetStaticIconNodes = 0x170;      // Live static/gimmick-icon group array in UIMapManager
constexpr size_t kUiMapRootOffsetActorIconCount = 0x1BC;       // Live actor-icon node count in UIMapManager+0x1D0
constexpr size_t kUiMapRootOffsetActorIconNodes = 0x1D0;       // Live actor-icon node array in UIMapManager
constexpr size_t kWorldMapOffsetHoveredIcon = 0x5D0;
constexpr size_t kWorldMapOffsetNpcTooltip = 0x5E8; // Verified at 0x14101C283: left-hand NPC/Node detail panel (mode 2 & 3)
constexpr size_t kWorldMapOffsetCharTooltip = 0x5F0;
constexpr size_t kWorldMapOffsetCursorWorldX = 0xAF0; // Verified at 0x140FF4D41: vmovss xmm0, dword ptr [r15 + 0xAF0]
constexpr size_t kWorldMapOffsetCursorWorldZ = 0xAF4; // Verified at 0x140FF4D52: vmovss xmm0, dword ptr [r15 + 0xAF4]
constexpr size_t kWorldMapOffsetZoomScale = 0xB00;    // Verified at 0x140FF4DA3: vmulss xmm6, xmm2, dword ptr [r15 + 0xB00]
constexpr size_t kWorldMapOffsetIsOpen = 0xB39;
constexpr size_t kWorldMapOffsetTooltipMode = 0xB5C; // Verified at 0x14100842C: mov byte ptr [r14+0xB5C], 0x0A
constexpr size_t kNpcTooltipOffsetNpcSchedIdx = 0xD0; // Verified at 0x1411CA684: mov dword ptr [rsi+0xD0], edx
constexpr size_t kNpcTooltipOffsetNodeIdx = 0xD4;     // Verified at 0x1411CA5C0: mov word ptr [rcx+0xD4], ax
constexpr size_t kNpcTooltipOffsetTitleElem = 0x130;  // Verified at 0x1411C72D1: mov rbx, qword ptr [rsi+0x130]
constexpr size_t kNpcTooltipOffsetDescElem = 0x160;   // Verified at 0x1411C5ACB / 0x1411C6AD4: mov rbx, qword ptr [rsi+0x160]
constexpr size_t kCharTooltipOffsetDirty = 0xC8;
constexpr size_t kCharTooltipOffsetNameId = 0xD0;
constexpr size_t kCharTooltipOffsetGimmickId = 0xD2;
constexpr size_t kCharTooltipOffsetTitleElem = 0xE0;
constexpr size_t kCharTooltipOffsetDescElem = 0xE8;
constexpr size_t kCharTooltipOffsetExtraFlag = 0x110;
constexpr uint8_t kWorldMapTooltipModeNone = 0u;
constexpr uint8_t kWorldMapTooltipModeNode = 2u; // Verified at 0x1410108B5: mov dl, 2 (WorldMap+0x5E8 Node detail panel)
constexpr uint8_t kWorldMapTooltipModeNpc = 3u;
constexpr uint8_t kWorldMapTooltipModeChar = 4u;
constexpr uint8_t kWorldMapTooltipModeCleared = 0x0Au; // Verified at 0x14100842C before fn_wm_hide_all_tooltips
constexpr uint8_t kTpDrawnStateUnknown = 0xFFu;
constexpr uint8_t kTpDrawnStatePending = 0xFEu;
constexpr uint8_t kTpDrawnStateFailed = 0xFDu;
constexpr uint8_t kTpDrawnStateHidden = 0u;
constexpr uint8_t kTpDrawnStateEnabled = 1u;
constexpr uint8_t kTpDrawnStateDisabled = 2u;

// Never mark UiMapIconKey alignas(16): engine callers pass 8-byte-aligned stack pointers (such as 0x13FF938)
// and read/write them with unaligned vmovups; over-aligning causes MSVC to emit movaps and #GP-crash.
struct UiMapIconKey {
    uint32_t lg_idx = 0;
    uint32_t scene_idx = 0;
    uint8_t type = 0;
    uint8_t pad[7] = {};
};
static_assert(sizeof(UiMapIconKey) == 16, "UiMapIconKey must be 16 bytes for vmovups xmm0 in removeIcon");
static_assert(alignof(UiMapIconKey) <= 4, "UiMapIconKey must stay <=4-byte aligned so MSVC never emits movaps on engine pointers");

// Exact 40-byte (0x28) Pearl Abyss map-icon parameter table verified from 0x1013C24..0x1013C34,
// 0x107FB34..0x107FB44, 0x063C290 (40-byte swap into IUIAsyncLoadData+0x50), and 0x0423DB0 (dtor).
struct UiMapAddParamList {
    uint32_t field_00 = 0;      // +0x00
    uint32_t count = 0;         // +0x04
    uint32_t bucket_cap = 0;    // +0x08
    uint32_t field_0c = 0;      // +0x0C
    void* entries = nullptr;    // +0x10
    void* allocator = nullptr;  // +0x18
    void* buckets = nullptr;    // +0x20
};
static_assert(sizeof(UiMapAddParamList) == 0x28, "UiMapAddParamList must be 40 bytes (0x28) for 0x063C290 swap");

struct UiRichTextParserCfg {
    const char* key_guide = "KeyGuide";
    const char* key_guide_parser = "KeyGuideButtonSmallParser";
    const char* currency = "Currency";
    const char* currency_parser = "RightRowCoin3";
    uint8_t pad[8] = {};
};

using FnUiMapUpdate = void(__fastcall*)(void* self, float dt);

using FnUiMapFindIcon = void*(__fastcall*)(
    void* self,
    const uint16_t* texture_id,
    const UiMapIconKey* key,
    const uint32_t* uid);

using FnUiMapAddIcon = void(__fastcall*)(
    void* self,
    const uint16_t* texture_id,
    const UiMapIconKey* key,
    const uint32_t* uid,
    void* a5,
    void* a6,
    void* a7,
    const char* template_name,
    uint8_t a9,
    void* a10,
    uint8_t a11);

using FnUiMapRemoveIcon = void(__fastcall*)(
    void* self,
    uint16_t texture_id,
    const UiMapIconKey* key,
    uint32_t uid);

using FnUpdateLevelGimmickMapIcon = void(__fastcall*)(
    void* ui_map_mgr,
    void* self_actor,
    uint32_t lg_idx,
    uint32_t scene_idx,
    uint32_t param5,
    uint8_t is_visible);

using FnUiControlShow = void(__fastcall*)(void* ui_control);
using FnWorldMapPositionShowTooltip = void(__fastcall*)(void* world_map, void* tooltip_ctrl);
using FnWorldMapSetTooltipMode = void(__fastcall*)(void* world_map, uint8_t mode);
using FnWorldMapHideAllTooltips = void(__fastcall*)(void* world_map);
using FnWorldMapFocusWorldPos = void(__fastcall*)(void* world_map, const float* pos_xyz, uint8_t with_effect, void* opt_arg);
// Verified 7-parameter x64 ABI in UIGamePlayControlCharacterTooltip::slot[168] (0x011A9100..0x011A9119)
// and fn_ui_set_rich_text prologue (0x00771C40): arg4=r9b, arg5=[rsp+0x20] reserved, arg6=[rsp+0x28] u8, arg7=[rsp+0x30] float.
using FnUiSetRichText = uint8_t(__fastcall*)(
    const UiRichTextParserCfg* parser_cfg,
    const char* utf8_text,
    void* ui_elem,
    uint8_t arg4,
    uint64_t arg5,
    uint8_t arg6,
    float arg7);
using FnUiRemoveClass = void(__fastcall*)(void* style_comp, const uint32_t* class_hash);
using FnUiClassAdd = uint8_t(__fastcall*)(void* class_list, const uint32_t* class_hash);
using FnUiClassCommit = void(__fastcall*)(void* class_list);
using FnUiStyleMarkDirty = void(__fastcall*)(void* style_comp);
using FnUiStyleGetProperty = void*(__fastcall*)(void* style_comp, void* out_prop_val, const uint8_t* prop_id);
using FnUiStyleResolveValue = const uint8_t*(__fastcall*)(void* prop_val);
using FnUiStyleSetPropertyStr = void(__fastcall*)(void* style_comp, const uint8_t* prop_id, const void* style_img_val, const uint8_t* flag);
using FnUiStyleClearProperty = void(__fastcall*)(void* style_comp, const uint8_t* prop_id);
using FnPaStrAssign = void*(__fastcall*)(void* pa_str_obj, const char* cstr);
using FnPaStrOp = void(__fastcall*)(void* pa_str_obj);

struct TpKnLookupRow {
    uint64_t lg_scene_key = 0; // (uint64_t(lg_idx) << 32) | scene_idx
    uint32_t lg_idx = 0;
    uint32_t scene_idx = 0;
    uint16_t kn_idx = 0xFFFFu;
    uint32_t req_level = 1;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    bool is_sky_island = false;
    bool is_open_world = false;
};

struct TpKnLookupTable {
    std::vector<TpKnLookupRow> rows; // sorted by lg_scene_key
};

#pragma warning(push)
#pragma warning(disable : 4324)
struct MirroredMinimapIcon {
    UiMapIconKey key{};
    uint16_t texture_id = 0xFFFFu;
    uint8_t flag9 = 0;
    uint8_t flag11 = 0;
    uint32_t uid = 0;
    float scale_arg5 = 0.0f;
    float pos[3] = {};
    float extra_arg7[4] = {};
    std::string template_name;
    bool mirrored_on_wm = false;
    bool used_fallback = false;
    bool artwork_synced = false;
    uint64_t last_seen_ms = 0;
};
#pragma warning(pop)

// Zero-code-patch UI-thread frame driver hooked onto a non-map UIGamePlayControlRoot* inside
// UIControlRootManager so WorldMap and MiniMap vtable pointers stay permanently untouched at
// CrimsonDesert.exe .rdata (required by DesertLink Live Map and Simple Cinematic Travel).
struct HookedUiFrameSlot {
    std::atomic<void*> obj{nullptr};
    std::atomic<uintptr_t*> orig_vt{nullptr};
    std::atomic<uintptr_t*> our_vt{nullptr};
    std::atomic<size_t> slot_count{0};
    std::atomic<size_t> hooked_slot{kUiMapVtableSlotUpdate};
    std::atomic<FnUiMapUpdate> orig_update{nullptr};
    std::atomic<uint64_t> last_tick_ms{0};
};

constexpr size_t kMaxUiFrameHooks = 32;
HookedUiFrameSlot g_ui_frame_slots[kMaxUiFrameHooks]{};
std::atomic<void*> g_active_ui_frame_obj{nullptr};
thread_local bool g_in_ui_frame_map_tick = false;
std::atomic<uint8_t> g_wm_tp_drawn_states[kMaxTrackedTeleporterPads]{};
std::atomic<uint8_t> g_mm_tp_drawn_states[kMaxTrackedTeleporterPads]{};
std::atomic<uint32_t> g_non_teleportable_icons_locked{0};
std::atomic<uint32_t> g_fast_travel_lock_fail_count{0};
std::unique_ptr<TpKnLookupTable> g_tp_kn_table_owner;
std::atomic<const TpKnLookupTable*> g_tp_kn_table_ptr{nullptr};
std::unique_ptr<std::unordered_map<uint64_t, TeleporterEntry>> g_tp_tooltip_map_owner;
std::atomic<const std::unordered_map<uint64_t, TeleporterEntry>*> g_tp_tooltip_map_ptr{nullptr};
std::unique_ptr<std::vector<NamedLandmarkEntry>> g_landmark_tooltip_list_owner;
std::atomic<const std::vector<NamedLandmarkEntry>*> g_landmark_tooltip_list_ptr{nullptr};
std::atomic<bool> g_reveal_teleporters_atomic{true};
std::atomic<bool> g_reveal_unknown_merchants_atomic{true};
std::atomic<bool> g_mirror_minimap_icons_atomic{true};
std::atomic<uint8_t> g_ui_language_atomic{static_cast<uint8_t>(UiLanguage::English)};
std::atomic<bool> g_world_ready_atomic{false};
std::atomic<bool> g_tp_sync_requested{false};
std::atomic<bool> g_merchant_sync_requested{false};
std::atomic<bool> g_merchant_disable_requested{false};
std::atomic<bool> g_mirror_sync_requested{false};
std::atomic<bool> g_mirror_disable_requested{false};
std::atomic<bool> g_tooltip_reset_requested{false};
std::atomic<bool> g_reload_cleanup_requested{false};
std::atomic<bool> g_ui_map_hooks_active{false};
std::atomic<bool> g_ui_map_world_hook_active{false};
std::atomic<bool> g_logged_reveal_deferred{false};

std::mutex g_mirrored_icons_mutex;
std::vector<MirroredMinimapIcon> g_mirrored_icons;

struct QuestMapMarkerDesired {
    uint32_t mission_key = 0;
    QuestLifecycleStatus status = QuestLifecycleStatus::NotStarted;
    QuestCategory category = QuestCategory::Side;
    uint16_t texture_id = 0xFFFFu;
    std::string title;
    std::string explanation;
    std::string fallback_template;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct DrawnQuestMapMarker {
    UiMapIconKey key{};
    uint32_t uid = 0;
    uint16_t texture_id = 0xFFFFu;
    QuestLifecycleStatus status = QuestLifecycleStatus::NotStarted;
    QuestCategory category = QuestCategory::Side;
    std::string title;
    std::string explanation;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    bool on_minimap = false;
};

struct DesiredModPinMarker {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::string label;
    std::string detail;
};

std::mutex g_mod_pin_map_mutex;
DesiredModPinMarker g_desired_mod_pin{};
std::atomic<bool> g_mod_pin_sync_requested{false};
// UI-update-thread-only state for the high-visibility active mod pin mirrored on WorldMap & MiniMap.
struct DrawnModPinMarker {
    bool on_world_map = false;
    bool on_minimap = false;
    UiMapIconKey key{};
    uint32_t uid = 0;
    uint16_t texture_id = kTexQuestInProgress;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::string label;
    std::string detail;
};
DrawnModPinMarker g_drawn_mod_pin{};

void publish_desired_mod_pin(bool active, float x, float y, float z, const std::string& label, const std::string& detail = {}) noexcept {
    try {
        std::lock_guard<std::mutex> lk(g_mod_pin_map_mutex);
        g_desired_mod_pin.active = active && is_coord_nonzero(x, y, z);
        g_desired_mod_pin.x = x;
        g_desired_mod_pin.y = y;
        g_desired_mod_pin.z = z;
        g_desired_mod_pin.label = label;
        g_desired_mod_pin.detail = detail;
        g_mod_pin_sync_requested.store(true, std::memory_order_release);
    } catch (...) {
    }
}

std::mutex g_quest_map_mutex;
std::vector<QuestMapMarkerDesired> g_desired_quest_map_markers;
std::atomic<bool> g_quest_map_sync_requested{false};
// UI-update-thread-only map of drawn quest markers (accessed exclusively inside nax_qh_ui_frame_update_hook).
std::unordered_map<uint32_t, DrawnQuestMapMarker> g_drawn_quest_map_markers;

struct RestyledUnknownMerchant {
    void* icon_ptr = nullptr;
    uint32_t npc_sched_idx = 0xFFFFFFFFu;
    uint16_t tex_id = 0xFFFFu;
    MerchantCategory category = MerchantCategory::Unknown;
    std::string localized_role;
    std::string npc_name;
    std::string category_hint;
    std::string applied_img_path;
    std::string orig_unknown_img_path;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
constexpr size_t kMaxUnknownMerchantMarkers = 512;
// UI-update-thread-only map of undiscovered '?' NPC/merchant WorldMapIcons restyled in-place with
// their real category artwork + cpp-grayscale-flag (keyed by npc_sched_idx).
std::unordered_map<uint32_t, RestyledUnknownMerchant> g_restyled_unknown_merchants;
uint8_t g_last_npc_tooltip_apply_count = 0;

struct RestyledUnknownPoi {
    void* icon_ptr = nullptr;
    uint64_t stable_key = 0;
    uint16_t node_idx = 0xFFFFu;
    uint16_t parent_node_idx = 0xFFFFu;
    uint16_t tex_id = 0xFFFFu;
    std::string localized_title;
    std::string localized_desc;
    std::string fallback_hint;
    std::string applied_img_path;
    std::string orig_unknown_img_path;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
constexpr size_t kMaxUnknownPoiMarkers = 512;
// UI-update-thread-only map of non-merchant undiscovered '?' WorldMapIcons (icon+0x1E6 == 0 && icon+0xD8 == 0xFFFFFFFF)
// restyled in-place with their native category artwork + cpp-grayscale-flag.
std::unordered_map<uint64_t, RestyledUnknownPoi> g_restyled_unknown_pois;
uint8_t g_last_poi_tooltip_apply_count = 0;

struct CachedNpcWorldPos {
    uint32_t npc_sched_idx = 0xFFFFFFFFu;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
std::mutex g_live_npc_pos_mutex;
std::unordered_map<uint32_t, CachedNpcWorldPos> g_live_npc_pos_by_sched;

// UI-update-thread-only tooltip & map reconciliation cache (accessed exclusively inside nax_qh_ui_frame_update_hook).
void* g_last_hovered_mirrored_icon = nullptr;
uint16_t g_last_hovered_mirrored_tex = 0xFFFFu;
UiMapIconKey g_last_hovered_mirrored_key{};
uint32_t g_last_hovered_mirrored_uid = 0u;
bool g_custom_tooltip_active = false;
bool g_world_map_was_open = false;
std::atomic<bool> g_world_map_is_open_atomic{false};
std::mutex g_wm_center_mutex;
bool g_wm_center_pending = false;
float g_wm_center_pos[3] = {};
uint64_t g_last_tooltip_refresh_ms = 0;
uint8_t g_custom_tooltip_text_reapply = 0;
uint64_t g_last_mirror_pos_sync_ms = 0;
uint64_t g_last_mirror_reconcile_ms = 0;
uint64_t g_last_tp_reconcile_ms = 0;
void* g_last_wm_root_seen = nullptr;
void* g_last_mm_root_seen = nullptr;

// Mission state values verified in ClientQuestManager tbl_68 (+0x34)
constexpr uint16_t kMissionStateAvailable1 = 0x0101;
constexpr uint16_t kMissionStateAvailable2 = 0x0201;
constexpr uint16_t kMissionStateActive = 0x0102;
constexpr uint16_t kMissionStateCompleted1 = 0x0105;
constexpr uint16_t kMissionStateCompleted2 = 0x0205;

using FnGetTrocHandlerMgr = void*(__fastcall*)();
using FnFindTrocHandler = void*(__fastcall*)(void* mgr_unused, uint16_t opcode, uint32_t table_ver);
using FnAllocServerTimerTask = void*(__fastcall*)(void* unused, uint32_t payload_size);
using FnPostServerTimerPacket = void(__fastcall*)(void* server_net, void* task, void* handler, uint8_t force_queue);
using FnServerCreateOrChangePin = void(__fastcall*)(
    void* server_misc_comp,
    uint64_t unused_uid,
    const float* pos_xyz,
    const uint8_t* icon_type_ptr,
    const uint8_t* color_idx_ptr,
    uint8_t is_trace_pin);
using FnServerRemovePin = void(__fastcall*)(
    void* server_misc_comp,
    uint64_t pin_uid,
    uint8_t is_trace_pin);

// Exact 13-byte (0x0D) wire token matching the cloned 0x080E Troc handler payload contract.
#pragma pack(push, 1)
struct NaxServerPinWireToken {
    uint16_t opcode = kOpcodePickUpItemOnceTimer;
    uint8_t tag = 0xFEu;
    uint32_t magic = 0x5148504Eu; // 'NPHQ'
    uint32_t seq = 0;
    uint16_t slot_idx = 0;
};
#pragma pack(pop)
static_assert(sizeof(NaxServerPinWireToken) == 0x0D, "NaxServerPinWireToken must match 13-byte 0x080E contract");

struct NaxServerPinCommandData {
    uint32_t seq = 0;
    uint8_t op = 0; // 1 = create, 2 = remove, 3 = replace
    uint8_t icon_type = 0;
    uint8_t color_index = 0;
    uint8_t is_trace_pin = 1;
    uint8_t old_is_trace_pin = 1;
    uint8_t has_old_pin = 0;
    uint64_t old_pin_uid = kInvalidPinUid;
    float old_x = 0.0f;
    float old_z = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

constexpr size_t kPinCmdSlotCount = 16; // power of 2
struct NaxPinCommandSlot {
    std::atomic<uint32_t> ready_seq{0};
    NaxServerPinCommandData data{};
};

struct ServerPinFeedbackItem {
    uint8_t op = 0;
    bool ok = false;
    bool old_pin_removed = false;
    bool is_trace_pin = true;
    uint64_t new_pin_uid = kInvalidPinUid;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

// Lock-free SPSC ring buffer (server worker shard -> simulation thread) so confirmations are never dropped.
constexpr uint32_t kPinFeedbackRingCap = 16; // power of 2
struct ServerPinFeedbackRing {
    std::atomic<uint32_t> write_idx{0};
    std::atomic<uint32_t> read_idx{0};
    ServerPinFeedbackItem items[kPinFeedbackRingCap] = {};
};

constexpr uint8_t kServerOpInstallCarryHook = 4u;
constexpr uint8_t kServerOpTeleportCarriedActor = 5u;
constexpr size_t kServerTfSlotPreTeleport = 42;       // +0x150 (0x03041290)
constexpr size_t kServerTfSlotTeleportSectorPos = 51; // +0x198 (0x03040D90)
constexpr size_t kServerTfMinVtableSlots = kServerTfSlotTeleportSectorPos + 1;
constexpr size_t kServerTfMaxVtableSlots = 128;
constexpr size_t kServerTfVtablePoolCount = 8;
constexpr size_t kServerPlayerSlotIsPlayer = 47; // +0x178 (called at 0x03043BDD inside 0x03043090 right after SectorPos update)
constexpr size_t kServerPlayerMinVtableSlots = kServerPlayerSlotIsPlayer + 1;
constexpr size_t kServerPlayerMaxVtableSlots = 2048;
constexpr size_t kServerPlayerVtablePoolCount = 4;
constexpr uint32_t kCarriedFbRingCap = 16; // power of 2

struct ServerSectorPos {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    int16_t sx = 0;
    int16_t sz = 0;
};
static_assert(sizeof(ServerSectorPos) == 16, "ServerSectorPos must be 16 bytes");
static_assert(alignof(ServerSectorPos) <= 4, "ServerSectorPos must stay <=4-byte aligned");

struct ServerActorRef {
    uintptr_t vtable = 0;
    void* actor = nullptr;
    uint8_t valid = 0;
    uint8_t pad[7] = {};
    void* ctrl = nullptr;
};
static_assert(sizeof(ServerActorRef) == 32, "ServerActorRef must be 32 bytes");

using FnServerFindActorByKey = void*(__fastcall*)(void* mgr, ServerActorRef* out_ref, uint32_t actor_key);
using FnReleaseActorRef = void(__fastcall*)(ServerActorRef* ref);
using FnTransformGetSectorPos = ServerSectorPos*(__fastcall*)(void* transform_comp, ServerSectorPos* out_pos);
using FnServerTransformSlot42 = void(__fastcall*)(void* server_tf_comp, uint8_t arg2);
using FnServerTransformTeleportSectorPos = void(__fastcall*)(void* server_tf_comp, const ServerSectorPos* dest_pos, float yaw);
using FnServerPlayerSlot47 = uint8_t(__fastcall*)(void* server_player);

struct PendingCarriedTeleport {
    std::atomic<uint32_t> state{0}; // 0=idle, 1=writing, 2=pending, 3=reading
    uint32_t player_actor_key = 0;
    uint32_t catchee_actor_key = 0;
    ServerSectorPos pre_pos{};
    uint64_t captured_ms = 0;
};

struct CarriedTeleportFeedbackItem {
    uint32_t catchee_actor_key = 0;
    uint8_t actor_type = 0;
    uint8_t outcome = 0; // 1=teleported, 2=not_found, 3=skipped_type, 4=expired, 5=hook_installed
    int16_t dest_sx = 0;
    int16_t dest_sz = 0;
    float dest_x = 0.0f;
    float dest_y = 0.0f;
    float dest_z = 0.0f;
};

struct CarriedTeleportFeedbackRing {
    std::atomic<uint32_t> write_idx{0};
    std::atomic<uint32_t> read_idx{0};
    CarriedTeleportFeedbackItem items[kCarriedFbRingCap] = {};
};

alignas(16) uintptr_t g_srv_tf_vtable_pool[kServerTfVtablePoolCount][kServerTfMaxVtableSlots + 16] = {};
std::atomic<uintptr_t*> g_srv_tf_vtable_pool_orig[kServerTfVtablePoolCount]{};
std::atomic<uint32_t> g_srv_tf_vtable_pool_next{0};
std::atomic<void*> g_hooked_srv_tf_obj{nullptr};
std::atomic<uintptr_t*> g_hooked_srv_tf_vt{nullptr};
std::atomic<FnServerTransformSlot42> g_orig_srv_tf_slot42{nullptr};

alignas(16) uintptr_t g_srv_player_vtable_pool[kServerPlayerVtablePoolCount][kServerPlayerMaxVtableSlots + 16] = {};
std::atomic<uintptr_t*> g_srv_player_vtable_pool_orig[kServerPlayerVtablePoolCount]{};
std::atomic<uint32_t> g_srv_player_vtable_pool_next{0};
std::atomic<void*> g_hooked_srv_player_obj{nullptr};
std::atomic<uintptr_t*> g_hooked_srv_player_vt{nullptr};
std::atomic<FnServerPlayerSlot47> g_orig_srv_player_slot47{nullptr};
thread_local bool g_in_carried_tp_sync = false;
std::atomic<bool> g_keep_carried_on_tp_atomic{true};
std::atomic<uint32_t> g_last_server_captured_catchee_key{0};
PendingCarriedTeleport g_pending_carried_tp{};
CarriedTeleportFeedbackRing g_carried_tp_fb_ring{};

ResolvedQuestSymbols g_server_syms{};
std::atomic<bool> g_server_syms_ready{false};
std::atomic<bool> g_server_shutdown{false};
std::atomic<uint32_t> g_pin_cmd_seq{1};
NaxPinCommandSlot g_pin_cmd_slots[kPinCmdSlotCount]{};

alignas(16) uint8_t g_pin_handler_storage[kMaxServerHandlerSize] = {};
uintptr_t g_pin_handler_vtable_storage[kServerHandlerVtableSlots + 1] = {};
std::atomic<bool> g_pin_handler_ready{false};

ServerPinFeedbackRing& pin_feedback_ring() {
    static ServerPinFeedbackRing ring;
    return ring;
}

bool is_in_module(uintptr_t va, uintptr_t module_base, uint32_t image_size) noexcept {
    if (!va || !module_base || image_size == 0) {
        return false;
    }
    return va >= module_base && (va - module_base) < static_cast<uintptr_t>(image_size);
}

bool is_in_range(uintptr_t va, uintptr_t base, size_t size) noexcept {
    if (!va || !base || size == 0) {
        return false;
    }
    return va >= base && (va - base) < size;
}

bool is_executable_code_ptr(uintptr_t va) noexcept {
    if (va < 0x10000) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(va), &mbi, sizeof(mbi)) == 0) {
        return false;
    }
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    const DWORD prot = mbi.Protect & 0xFFu;
    return prot == PAGE_EXECUTE || prot == PAGE_EXECUTE_READ ||
           prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

bool has_valid_engine_tls() noexcept {
    __try {
        auto** tls_array = reinterpret_cast<void**>(__readgsqword(0x58));
        if (!tls_array) return false;
        return tls_array[0] != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_resolve_rip_checked(const uint8_t* instr_ptr, uintptr_t instr_va,
    const uint8_t* expected_prefix, size_t prefix_len, size_t disp_offset, size_t instr_len,
    uintptr_t& out_target) noexcept {
    out_target = 0;
    __try {
        if (!instr_ptr) {
            return false;
        }
        if (expected_prefix && prefix_len > 0 && std::memcmp(instr_ptr, expected_prefix, prefix_len) != 0) {
            return false;
        }
        out_target = nax::resolve_rip_relative(instr_ptr, instr_va, disp_offset, instr_len);
        return out_target != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_target = 0;
        return false;
    }
}

constexpr uintptr_t kVtableChainMagic = 0x4E4158565443484BULL; // "NAXVTCHK"
constexpr size_t kMaxVtableChainEntries = 8;

struct TickObjProbe {
    void* tick_obj = nullptr;
    uintptr_t* orig_vtable = nullptr;
    uintptr_t orig_rtti_col = 0;
    uintptr_t orig_fn_va = 0;
    size_t slot_count = 0;
    bool chained_from_other_asi = false;
    size_t prior_chain_count = 0;
    uintptr_t prior_chain[kMaxVtableChainEntries] = {};
};

// Probes actor_mgr+0x118 symmetrically with NaxAutoLoot.asi.
// Uses the explicit chain-membership footer after the trailing 0 sentinel to verify whether
// self_hook_fn is actually present in the current vtable chain (even if tick_obj is reconstructed
// at the same heap address across save reloads and a sibling ASI re-hooks first).
bool seh_probe_tick_obj(const ResolvedQuestSymbols& syms, void* already_hooked_obj,
    uintptr_t* already_hooked_vt, SimulationTickFn self_hook_fn,
    TickObjProbe& out, bool& out_already_hooked) noexcept {
    out = TickObjProbe{};
    out_already_hooked = false;
    __try {
        if (!syms.g_game_client || !syms.code_base || syms.code_size == 0) {
            return false;
        }
        auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) return false;
        auto* actor_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x30);
        if (!actor_mgr) return false;
        void* tick_obj = *reinterpret_cast<void* const*>(actor_mgr + kTickObjOffset);
        if (!tick_obj) return false;
        auto* cur_vt = *reinterpret_cast<uintptr_t* const*>(tick_obj);
        if (!cur_vt) return false;

        const uintptr_t vt_va = reinterpret_cast<uintptr_t>(cur_vt);
        const bool vt_in_exe = is_in_module(vt_va, syms.module_base, syms.image_size);
        const uintptr_t self_va = reinterpret_cast<uintptr_t>(self_hook_fn);

        if (tick_obj == already_hooked_obj && (cur_vt == already_hooked_vt || cur_vt[kTickVtableSlot] == self_va)) {
            out_already_hooked = true;
            return true;
        }

        // Verify slots 0..48 are contiguous .srdata code pointers.
        for (size_t i = 0; i < kTickVtableSlot; ++i) {
            if (!is_in_range(cur_vt[i], syms.code_base, syms.code_size)) {
                return false;
            }
        }

        const uintptr_t fn_va = cur_vt[kTickVtableSlot];
        bool chained = false;
        if (vt_in_exe) {
            static constexpr uint8_t kExpectedStub[7] = {0x88, 0x91, 0xD6, 0x01, 0x00, 0x00, 0xC3};
            if (!is_in_range(fn_va, syms.code_base, syms.code_size) ||
                fn_va + sizeof(kExpectedStub) > syms.code_base + syms.code_size ||
                std::memcmp(reinterpret_cast<const void*>(fn_va), kExpectedStub, sizeof(kExpectedStub)) != 0) {
                return false;
            }
        } else {
            if (fn_va == self_va || !is_executable_code_ptr(fn_va)) {
                return false;
            }
            if (!is_in_module(cur_vt[-1], syms.module_base, syms.image_size)) {
                return false;
            }
            chained = true;
        }

        // Count remaining contiguous .srdata pointers (stops cleanly at the 0 sentinel on cloned vtables).
        size_t count = kTickVtableSlot + 1;
        for (size_t i = kTickVtableSlot + 1; i < kMaxVtableSlots; ++i) {
            const uintptr_t entry = cur_vt[i];
            if (!is_in_range(entry, syms.code_base, syms.code_size)) {
                break;
            }
            ++count;
        }

        size_t prior_count = 0;
        if (!vt_in_exe && cur_vt[count] == 0 && cur_vt[count + 1] == kVtableChainMagic) {
            const size_t footer_cnt = static_cast<size_t>(cur_vt[count + 2]);
            if (footer_cnt <= kMaxVtableChainEntries) {
                for (size_t i = 0; i < footer_cnt; ++i) {
                    const uintptr_t member = cur_vt[count + 3 + i];
                    if (member == self_va) {
                        out_already_hooked = true;
                        return true;
                    }
                    out.prior_chain[prior_count++] = member;
                }
            }
        }
        out.prior_chain_count = prior_count;

        out.tick_obj = tick_obj;
        out.orig_vtable = cur_vt;
        out.orig_rtti_col = cur_vt[-1];
        out.orig_fn_va = fn_va;
        out.slot_count = count;
        out.chained_from_other_asi = chained;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = TickObjProbe{};
        out_already_hooked = false;
        return false;
    }
}

// Atomically installs cloned vtable with CAS + trailing zero sentinel + chain-membership footer.
bool seh_copy_and_cas_vtable(const TickObjProbe& probe, uintptr_t* dest_storage, uintptr_t hook_fn_va) noexcept {
    __try {
        dest_storage[0] = probe.orig_rtti_col;
        std::memcpy(dest_storage + 1, probe.orig_vtable, probe.slot_count * sizeof(uintptr_t));
        dest_storage[1 + kTickVtableSlot] = hook_fn_va;
        dest_storage[1 + probe.slot_count] = 0; // Trailing sentinel for sibling scanners.
        dest_storage[2 + probe.slot_count] = kVtableChainMagic;
        size_t out_chain_cnt = 0;
        for (size_t i = 0; i < probe.prior_chain_count && out_chain_cnt + 1 < kMaxVtableChainEntries; ++i) {
            dest_storage[4 + probe.slot_count + out_chain_cnt++] = probe.prior_chain[i];
        }
        dest_storage[4 + probe.slot_count + out_chain_cnt++] = hook_fn_va;
        dest_storage[3 + probe.slot_count] = out_chain_cnt;
        void* prev = InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID*>(probe.tick_obj),
            reinterpret_cast<PVOID>(dest_storage + 1),
            reinterpret_cast<PVOID>(probe.orig_vtable));
        return prev == reinterpret_cast<PVOID>(probe.orig_vtable);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct InfoMgrView {
    const uint8_t* arr = nullptr;
    uint32_t count = 0;
};

bool seh_get_info_mgr_view(void** global_ptr, InfoMgrView& out) noexcept {
    out = InfoMgrView{};
    __try {
        if (!global_ptr) return false;
        const auto* mgr = reinterpret_cast<const uint8_t*>(*global_ptr);
        if (!mgr) return false;
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(mgr + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(mgr + 0x20);
        if (!arr || cnt == 0 || cnt > 200000) return false;
        out.arr = arr;
        out.count = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = InfoMgrView{};
        return false;
    }
}

bool seh_read_info_entry(const InfoMgrView& view, uint32_t idx, uint32_t& out_key,
    const uint8_t*& out_name_obj, const uint8_t*& out_info_ptr) noexcept {
    out_key = 0;
    out_name_obj = nullptr;
    out_info_ptr = nullptr;
    if (!view.arr || idx >= view.count) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * kInfoEntryStride;
        out_key = *reinterpret_cast<const uint32_t*>(e + 0x00);
        out_name_obj = *reinterpret_cast<const uint8_t* const*>(e + 0x08);
        out_info_ptr = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        return out_info_ptr != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_pa_string(const uint8_t* str_obj, char* buf, size_t buf_cap, size_t& out_len) noexcept {
    out_len = 0;
    if (!str_obj || !buf || buf_cap == 0) return false;
    buf[0] = '\0';
    __try {
        const char* p = *reinterpret_cast<const char* const*>(str_obj + 0x00);
        const uint32_t len = *reinterpret_cast<const uint32_t*>(str_obj + 0x08);
        if (!p || len == 0 || len > 4096) return false;
        const size_t copy_len = (len < buf_cap - 1) ? len : (buf_cap - 1);
        std::memcpy(buf, p, copy_len);
        buf[copy_len] = '\0';
        out_len = copy_len;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        buf[0] = '\0';
        out_len = 0;
        return false;
    }
}

struct L10nPoolView {
    const char* buf = nullptr;
    uint32_t size = 0;
};

bool seh_get_l10n_pool(void** g_l10n_mgr, L10nPoolView& out) noexcept {
    out = L10nPoolView{};
    __try {
        if (!g_l10n_mgr) return false;
        const auto* mgr = reinterpret_cast<const uint8_t*>(*g_l10n_mgr);
        if (!mgr) return false;
        const char* buf = *reinterpret_cast<const char* const*>(mgr + 0x58);
        const uint32_t sz = *reinterpret_cast<const uint32_t*>(mgr + 0x60);
        if (!buf || sz == 0 || sz > 64 * 1024 * 1024) return false;
        out.buf = buf;
        out.size = sz;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = L10nPoolView{};
        return false;
    }
}

bool seh_read_loc_string(const L10nPoolView& pool, const uint8_t* loc_obj, char* out_buf, size_t cap, size_t& out_len) noexcept {
    out_len = 0;
    if (!out_buf || cap == 0) return false;
    out_buf[0] = '\0';
    if (!pool.buf || !loc_obj) return false;
    __try {
        const uint32_t off = *reinterpret_cast<const uint32_t*>(loc_obj + 0x18);
        if (off >= pool.size) return false;
        const char* src = pool.buf + off;
        const size_t max_scan = std::min<size_t>(cap - 1, static_cast<size_t>(pool.size - off));
        size_t n = 0;
        while (n < max_scan && src[n] != '\0') {
            out_buf[n] = src[n];
            ++n;
        }
        out_buf[n] = '\0';
        out_len = n;
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
        out_len = 0;
        return false;
    }
}

std::string read_pa_str(const uint8_t* str_obj) {
    char buf[512];
    size_t len = 0;
    if (seh_read_pa_string(str_obj, buf, sizeof(buf), len)) {
        return std::string(buf, len);
    }
    return {};
}

std::string read_loc_str(const L10nPoolView& pool, const uint8_t* loc_obj) {
    char buf[1024];
    size_t len = 0;
    if (seh_read_loc_string(pool, loc_obj, buf, sizeof(buf), len)) {
        return std::string(buf, len);
    }
    return {};
}

struct RawPlayerState {
    bool ready = false;
    void* self_player = nullptr;
    void* self_user = nullptr;
    const uint8_t* self_comps = nullptr;
    const uint8_t* actor_mgr = nullptr;
    uint32_t self_actor_key = 0;
    uint32_t self_session_id = 0;
    float px = 0.0f;
    float py = 0.0f;
    float pz = 0.0f;
};

bool seh_read_player_state(const ResolvedQuestSymbols& syms, RawPlayerState& out) noexcept {
    out = RawPlayerState{};
    __try {
        if (!syms.g_game_client || !syms.g_client_net) return false;
        const auto* client_net = reinterpret_cast<const uint8_t*>(*syms.g_client_net);
        if (!client_net || client_net[0x112] == 0) return false;
        const auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) return false;

        // Loading screen guard 1: game_client + 0x60 -> +0x254 in 1..24 (shifted from +0x24C in v1.0.0.3999).
        const auto* loading_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x60);
        if (loading_mgr) {
            const uint8_t load_state = loading_mgr[0x254];
            if (static_cast<uint8_t>(load_state - 1u) <= 0x17u) {
                return false;
            }
        }

        const auto* actor_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x30);
        if (!actor_mgr) return false;

        void* self_player = *reinterpret_cast<void* const*>(actor_mgr + 0x50);
        void* self_user = *reinterpret_cast<void* const*>(actor_mgr + 0x58);
        if (!self_player) return false;

        const auto* sp = reinterpret_cast<const uint8_t*>(self_player);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(sp + 0x68);
        if (!comps) return false;

        // Loading screen guard 2: transform + 0x3DC != 0.
        const auto* tf = *reinterpret_cast<const uint8_t* const*>(comps + 0x1A0);
        if (!tf || tf[0x3DC] != 0) return false;

        const uint32_t self_key = *reinterpret_cast<const uint32_t*>(sp + 0x60);
        if (self_key == 0) return false;

        uint32_t user_key = 0;
        if (self_user) {
            user_key = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(self_user) + 0x60);
        }
        const uint32_t client_sess = *reinterpret_cast<const uint32_t*>(sp + 0x58);

        out.ready = true;
        out.self_player = self_player;
        out.self_user = self_user;
        out.self_comps = comps;
        out.actor_mgr = actor_mgr;
        out.self_actor_key = self_key;
        out.self_session_id = (user_key != 0) ? user_key : client_sess;
        // Verified live indoors (Hernand Castle): transform+0x29C always holds live world coordinates
        // even when +0x1BC resets to (0, 0, 0) indoors or while idle; fall back to +0x1BC if needed.
        float px = *reinterpret_cast<const float*>(tf + 0x29C);
        float py = *reinterpret_cast<const float*>(tf + 0x2A0);
        float pz = *reinterpret_cast<const float*>(tf + 0x2A4);
        if (!is_coord_nonzero(px, py, pz)) {
            px = *reinterpret_cast<const float*>(tf + 0x1BC);
            py = *reinterpret_cast<const float*>(tf + 0x1C0);
            pz = *reinterpret_cast<const float*>(tf + 0x1C4);
        }
        out.px = px;
        out.py = py;
        out.pz = pz;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawPlayerState{};
        return false;
    }
}

bool seh_collect_inventory_counts(const uint8_t* self_comps,
    uint16_t* out_item_idxs, int64_t* out_counts, size_t max_entries, size_t& out_count) noexcept {
    out_count = 0;
    __try {
        if (!self_comps) return false;
        const auto* inv_comp = *reinterpret_cast<const uint8_t* const*>(self_comps + 0xB8);
        if (!inv_comp) return false;
        const auto* bags = *reinterpret_cast<const uint8_t* const* const*>(inv_comp + 0x18);
        const uint32_t bag_count = *reinterpret_cast<const uint32_t*>(inv_comp + 0x20);
        if (!bags || bag_count == 0 || bag_count > kMaxInventoryBags) return false;

        bool read_any_bag = false;
        for (uint32_t i = 0; i < bag_count; ++i) {
            const uint8_t* bag = bags[i];
            if (!bag) continue;
            const uint16_t bag_type = *reinterpret_cast<const uint16_t*>(bag + 0x10);
            // Scan Main Inventory (1), Quest / Key Items bag (4), and Special / Contribution bag (0).
            if (bag_type != kBagTypeMainInventory && bag_type != 4u && bag_type != 0u) continue;
            const auto* items = *reinterpret_cast<const uint8_t* const*>(bag + 0x00);
            const uint32_t slot_count = *reinterpret_cast<const uint32_t*>(bag + 0x08);
            if (!items || slot_count == 0 || slot_count > kMaxSaneInventorySlots) continue;
            read_any_bag = true;
            for (uint32_t s = 0; s < slot_count && out_count < max_entries; ++s) {
                const uint8_t* item = items + static_cast<size_t>(s) * kItemStructSize;
                const uint16_t item_idx = *reinterpret_cast<const uint16_t*>(item + 0x08);
                const int64_t cnt = *reinterpret_cast<const int64_t*>(item + 0x10);
                if (item_idx == 0xFFFFu || cnt <= 0) continue;
                out_item_idxs[out_count] = item_idx;
                out_counts[out_count] = cnt;
                ++out_count;
            }
        }
        return read_any_bag;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

struct RawMissionStateRow {
    uint32_t mission_key = 0;
    uint16_t state = 0;
    uint64_t accept_ts = 0;
};

bool seh_get_mission_table_header(const uint8_t* self_comps,
    const uint8_t* const*& out_entries, uint32_t& out_cnt) noexcept {
    out_entries = nullptr;
    out_cnt = 0;
    __try {
        if (!self_comps) return false;
        const auto* quest_comp = *reinterpret_cast<const uint8_t* const*>(self_comps + 0x138);
        if (!quest_comp) return false;
        const auto* cqm = *reinterpret_cast<const uint8_t* const*>(quest_comp + 0x18);
        if (!cqm) return false;
        // ClientQuestManager mission-state hash table shifted from +0x68 (+0x6C/+0x80) to +0x60 (+0x64/+0x78) in v1.0.0.3999.
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(cqm + 0x64);
        const auto* entries = *reinterpret_cast<const uint8_t* const* const*>(cqm + 0x78);
        if (!entries || cnt == 0 || cnt > kMaxMissionRows) return false;
        out_entries = entries;
        out_cnt = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_mission_state_entry(const uint8_t* const* entries, uint32_t idx, RawMissionStateRow& out) noexcept {
    out = RawMissionStateRow{};
    __try {
        const uint8_t* ep = entries[idx];
        if (!ep) return false;
        const uint32_t mkey = *reinterpret_cast<const uint32_t*>(ep + 0x30);
        if (mkey == 0) return false;
        out.mission_key = mkey;
        out.state = *reinterpret_cast<const uint16_t*>(ep + 0x34);
        out.accept_ts = *reinterpret_cast<const uint64_t*>(ep + 0x38);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct RawMissionStatic {
    uint32_t mission_key = 0;
    uint16_t mission_idx = 0xFFFFu;
    uint8_t mission_group_flag = 0xFFu;
    uint16_t parent_mission_idx = 0xFFFFu;
    uint16_t parent_quest_idx = 0xFFFFu;
    float direct_x = 0.0f;
    float direct_y = 0.0f;
    float direct_z = 0.0f;
    float direct_radius = 0.0f;
    const uint8_t* loc_title = nullptr;
    const uint8_t* loc_desc = nullptr;
    uint16_t sub_idxs[64] = {};
    uint32_t sub_count = 0;
    uint32_t stage_d8_idxs[16] = {};
    uint32_t stage_d8_count = 0;
    uint32_t stage_40_idxs[16] = {};
    uint32_t stage_40_count = 0;
    uint32_t npc_sched_keys[8] = {};
    uint32_t npc_sched_count = 0;
    uint16_t req_item_idxs[16] = {};
    uint32_t req_item_counts[16] = {};
    uint32_t req_item_count = 0;
};

void seh_read_mission_subs(const uint8_t* ip, RawMissionStatic& out) noexcept {
    __try {
        const auto* sub_arr = *reinterpret_cast<const uint16_t* const*>(ip + 0x30);
        const uint32_t sub_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x38);
        if (sub_arr && sub_cnt > 0 && sub_cnt <= 256) {
            const uint32_t n = std::min<uint32_t>(sub_cnt, 64u);
            for (uint32_t i = 0; i < n; ++i) {
                out.sub_idxs[i] = sub_arr[i];
            }
            out.sub_count = n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.sub_count = 0;
    }
}

void seh_read_mission_stages(const uint8_t* ip, RawMissionStatic& out) noexcept {
    __try {
        const auto* d8_arr = *reinterpret_cast<const uint32_t* const*>(ip + 0xD8);
        const uint32_t d8_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xE0);
        if (d8_arr && d8_cnt > 0 && d8_cnt <= 128) {
            const uint32_t n = std::min<uint32_t>(d8_cnt, 16u);
            for (uint32_t i = 0; i < n; ++i) {
                out.stage_d8_idxs[i] = d8_arr[i];
            }
            out.stage_d8_count = n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.stage_d8_count = 0;
    }
    __try {
        const auto* s40_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0x40);
        const uint32_t s40_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x48);
        if (s40_arr && s40_cnt > 0 && s40_cnt <= 128) {
            const uint32_t n = std::min<uint32_t>(s40_cnt, 16u);
            for (uint32_t i = 0; i < n; ++i) {
                out.stage_40_idxs[i] = *reinterpret_cast<const uint32_t*>(s40_arr + static_cast<size_t>(i) * 0x18);
            }
            out.stage_40_count = n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.stage_40_count = 0;
    }
    __try {
        const auto* e8_arr = *reinterpret_cast<const uint32_t* const*>(ip + 0xE8);
        const uint32_t e8_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xF0);
        if (e8_arr && e8_cnt > 0 && e8_cnt <= 64) {
            const uint32_t n = std::min<uint32_t>(e8_cnt, 8u);
            for (uint32_t i = 0; i < n; ++i) {
                out.npc_sched_keys[i] = e8_arr[i];
            }
            out.npc_sched_count = n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.npc_sched_count = 0;
    }
}

void seh_read_mission_reqs(const uint8_t* ip, RawMissionStatic& out) noexcept {
    __try {
        const auto* req_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0xB8);
        const uint32_t req_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xC0);
        if (req_arr && req_cnt > 0 && req_cnt <= 128) {
            for (uint32_t i = 0; i < req_cnt && out.req_item_count < 16u; ++i) {
                const uint8_t* e = req_arr + static_cast<size_t>(i) * kMissionReqEntryStride;
                const uint16_t dropset_idx = *reinterpret_cast<const uint16_t*>(e + 0x18);
                const uint16_t item_idx = *reinterpret_cast<const uint16_t*>(e + 0x1A);
                const uint32_t req_qty = *reinterpret_cast<const uint32_t*>(e + 0x1C);
                if (dropset_idx == 0xFFFFu && item_idx != 0xFFFFu && req_qty > 0 && req_qty <= 99999) {
                    out.req_item_idxs[out.req_item_count] = item_idx;
                    out.req_item_counts[out.req_item_count] = req_qty;
                    ++out.req_item_count;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.req_item_count = 0;
    }
}

bool seh_read_mission_static_core(const uint8_t* ip, RawMissionStatic& out) noexcept {
    out = RawMissionStatic{};
    if (!ip) return false;
    __try {
        out.mission_key = *reinterpret_cast<const uint32_t*>(ip + 0x00);
        out.mission_idx = *reinterpret_cast<const uint16_t*>(ip + 0x04);
        out.mission_group_flag = ip[0x11];
        out.parent_mission_idx = *reinterpret_cast<const uint16_t*>(ip + 0x1A);
        // Verified live: +0x24 holds parent QuestStaticInfo index (e.g. 611 = Quest_Node_Her_HernandCastle_MerchantStory).
        out.parent_quest_idx = *reinterpret_cast<const uint16_t*>(ip + 0x24);
        out.direct_x = *reinterpret_cast<const float*>(ip + 0xFC);
        out.direct_y = *reinterpret_cast<const float*>(ip + 0x100);
        out.direct_z = *reinterpret_cast<const float*>(ip + 0x104);
        out.direct_radius = *reinterpret_cast<const float*>(ip + 0x108);
        out.loc_title = *reinterpret_cast<const uint8_t* const*>(ip + 0x118);
        out.loc_desc = *reinterpret_cast<const uint8_t* const*>(ip + 0x158);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawMissionStatic{};
        return false;
    }
}

bool read_mission_static_safe(const uint8_t* ip, RawMissionStatic& out) noexcept {
    if (!seh_read_mission_static_core(ip, out)) {
        return false;
    }
    seh_read_mission_subs(ip, out);
    seh_read_mission_stages(ip, out);
    seh_read_mission_reqs(ip, out);
    return true;
}

bool seh_read_stage_coords(const InfoMgrView& stages, uint32_t stage_idx,
    float& out_x, float& out_y, float& out_z, const uint8_t*& out_name_obj) noexcept {
    out_x = out_y = out_z = 0.0f;
    out_name_obj = nullptr;
    uint32_t skey = 0;
    const uint8_t* sip = nullptr;
    if (!seh_read_info_entry(stages, stage_idx, skey, out_name_obj, sip)) {
        return false;
    }
    __try {
        out_x = *reinterpret_cast<const float*>(sip + 0x40);
        out_y = *reinterpret_cast<const float*>(sip + 0x44);
        out_z = *reinterpret_cast<const float*>(sip + 0x48);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_item_locs(const InfoMgrView& items, uint16_t item_idx,
    uint32_t& out_key, const uint8_t*& out_name_obj, const uint8_t*& out_loc_name, const uint8_t*& out_loc_hint) noexcept {
    out_key = 0;
    out_name_obj = nullptr;
    out_loc_name = nullptr;
    out_loc_hint = nullptr;
    const uint8_t* iip = nullptr;
    if (!seh_read_info_entry(items, item_idx, out_key, out_name_obj, iip)) {
        return false;
    }
    __try {
        out_loc_name = *reinterpret_cast<const uint8_t* const*>(iip + 0x90);
        out_loc_hint = *reinterpret_cast<const uint8_t* const*>(iip + 0xB0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_character_loc_name(const InfoMgrView& chars, uint16_t char_idx,
    uint32_t& out_key, const uint8_t*& out_name_obj, const uint8_t*& out_loc_name) noexcept {
    out_key = 0;
    out_name_obj = nullptr;
    out_loc_name = nullptr;
    const uint8_t* cip = nullptr;
    if (!seh_read_info_entry(chars, char_idx, out_key, out_name_obj, cip)) {
        return false;
    }
    __try {
        // Verified in UIGamePlayControlCharacterTooltip::slot[168] (0x011A91CE): CharacterInfo + 0x110 -> LocalizedString*.
        out_loc_name = *reinterpret_cast<const uint8_t* const*>(cip + 0x110);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_character_entry_ex(const InfoMgrView& chars, uint16_t char_idx,
    uint32_t& out_key, const uint8_t*& out_name_obj, const uint8_t*& out_loc_name,
    const uint8_t*& out_cip) noexcept {
    out_key = 0;
    out_name_obj = nullptr;
    out_loc_name = nullptr;
    out_cip = nullptr;
    if (!seh_read_info_entry(chars, char_idx, out_key, out_name_obj, out_cip)) {
        return false;
    }
    __try {
        out_loc_name = *reinterpret_cast<const uint8_t* const*>(out_cip + 0x110);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_cip = nullptr;
        return false;
    }
}

struct RawArrayHeader {
    const void* data;
    uint32_t count;
};

void append_unique_item_idx(uint16_t item_idx, uint16_t* out_items, uint32_t& io_count, uint32_t max_items) noexcept {
    if (item_idx == 0xFFFFu || io_count >= max_items) {
        return;
    }
    for (uint32_t i = 0; i < io_count; ++i) {
        if (out_items[i] == item_idx) {
            return;
        }
    }
    out_items[io_count++] = item_idx;
}

void seh_extract_dropset_items(const InfoMgrView& dropsets, uint16_t ds_idx,
    uint16_t* out_items, uint32_t& io_count, uint32_t max_items) noexcept {
    if (!dropsets.arr || ds_idx >= dropsets.count || io_count >= max_items) {
        return;
    }
    __try {
        const auto* dip = *reinterpret_cast<const uint8_t* const*>(
            dropsets.arr + static_cast<size_t>(ds_idx) * kInfoEntryStride + 0x20u);
        if (!dip) {
            return;
        }
        const auto* elems = *reinterpret_cast<const uint8_t* const* const*>(dip + 0x18);
        const uint32_t ecnt = *reinterpret_cast<const uint32_t*>(dip + 0x20);
        if (!elems || ecnt == 0u || ecnt > 64u) {
            return;
        }
        const uint32_t elim = (ecnt < 16u) ? ecnt : 16u;
        for (uint32_t j = 0; j < elim && io_count < max_items; ++j) {
            const uint8_t* elem = elems[j];
            if (elem && elem[0x78] == 0u) {
                append_unique_item_idx(*reinterpret_cast<const uint16_t*>(elem + 0x50), out_items, io_count, max_items);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Verified from GimmickStaticInfo getters (0x1A4B170 -> +0x120 drop1 DropSet array; 0x1A4B0F0 -> +0x128 drop2 DropInfoData array)
// and housing index at +0x2EC (0xFFFF = non-housing).
void seh_read_gimmick_drops(const uint8_t* gip, const InfoMgrView& dropsets,
    bool& out_is_housing, uint16_t* out_items, uint32_t& out_count, uint32_t max_items) noexcept {
    out_is_housing = false;
    out_count = 0;
    if (!gip) {
        return;
    }
    __try {
        const uint16_t hobj_idx = *reinterpret_cast<const uint16_t*>(gip + 0x2EC);
        out_is_housing = (hobj_idx != 0xFFFFu);

        const auto* arr2 = *reinterpret_cast<const RawArrayHeader* const*>(gip + 0x128);
        if (arr2 && arr2->data && arr2->count > 0u && arr2->count <= 64u) {
            const auto* d2_ptrs = reinterpret_cast<const uint8_t* const*>(arr2->data);
            const uint32_t lim = (arr2->count < 16u) ? arr2->count : 16u;
            for (uint32_t i = 0; i < lim && out_count < max_items; ++i) {
                const uint8_t* elem = d2_ptrs[i];
                if (elem && elem[0x78] == 0u) {
                    append_unique_item_idx(*reinterpret_cast<const uint16_t*>(elem + 0x50), out_items, out_count, max_items);
                }
            }
        }

        const auto* arr1 = *reinterpret_cast<const RawArrayHeader* const*>(gip + 0x120);
        if (arr1 && arr1->data && arr1->count > 0u && arr1->count <= 32u && dropsets.arr) {
            const auto* d1_ptrs = reinterpret_cast<const uint8_t* const*>(arr1->data);
            const uint32_t lim = (arr1->count < 8u) ? arr1->count : 8u;
            for (uint32_t i = 0; i < lim && out_count < max_items; ++i) {
                if (!d1_ptrs[i]) {
                    continue;
                }
                const uint16_t ds_idx = *reinterpret_cast<const uint16_t*>(d1_ptrs[i]);
                seh_extract_dropset_items(dropsets, ds_idx, out_items, out_count, max_items);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Verified from CharacterStaticInfo (+0x70 pushToInventoryItemKey for catchable critters;
// 0x2250790 -> +0x260 DropSet uint16_t array; 0x2257936 -> +0x290/+0x298 0x40-stride {item_idx, ds_idx}).
void seh_read_character_drops(const uint8_t* cip, const InfoMgrView& dropsets,
    bool& out_is_catchable, uint16_t* out_items, uint32_t& out_count, uint32_t max_items) noexcept {
    out_is_catchable = false;
    out_count = 0;
    if (!cip) {
        return;
    }
    __try {
        const uint16_t catch_item = *reinterpret_cast<const uint16_t*>(cip + 0x70);
        if (catch_item != 0xFFFFu) {
            out_is_catchable = true;
            append_unique_item_idx(catch_item, out_items, out_count, max_items);
        }

        const auto* arr_ds = *reinterpret_cast<const RawArrayHeader* const*>(cip + 0x260);
        if (arr_ds && arr_ds->data && arr_ds->count > 0u && arr_ds->count <= 32u && dropsets.arr) {
            const auto* ds_idxs = reinterpret_cast<const uint16_t*>(arr_ds->data);
            const uint32_t lim = (arr_ds->count < 8u) ? arr_ds->count : 8u;
            for (uint32_t i = 0; i < lim && out_count < max_items; ++i) {
                seh_extract_dropset_items(dropsets, ds_idxs[i], out_items, out_count, max_items);
            }
        }

        const auto* extra_data = *reinterpret_cast<const uint8_t* const*>(cip + 0x290);
        const uint32_t extra_cnt = *reinterpret_cast<const uint32_t*>(cip + 0x298);
        if (extra_data && extra_cnt > 0u && extra_cnt <= 32u) {
            const uint32_t lim = (extra_cnt < 8u) ? extra_cnt : 8u;
            for (uint32_t i = 0; i < lim && out_count < max_items; ++i) {
                const uint8_t* row = extra_data + static_cast<size_t>(i) * 0x40u;
                const uint16_t direct_item = *reinterpret_cast<const uint16_t*>(row + 0x00);
                const uint16_t ds_idx = *reinterpret_cast<const uint16_t*>(row + 0x02);
                if (direct_item != 0xFFFFu) {
                    append_unique_item_idx(direct_item, out_items, out_count, max_items);
                }
                if (ds_idx != 0xFFFFu && dropsets.arr) {
                    seh_extract_dropset_items(dropsets, ds_idx, out_items, out_count, max_items);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool seh_read_quest_title_loc(const InfoMgrView& quests, uint16_t quest_idx,
    const uint8_t*& out_name_obj, const uint8_t*& out_loc_title) noexcept {
    out_name_obj = nullptr;
    out_loc_title = nullptr;
    uint32_t qkey = 0;
    const uint8_t* qip = nullptr;
    if (!seh_read_info_entry(quests, quest_idx, qkey, out_name_obj, qip)) {
        return false;
    }
    __try {
        // Verified live on v1.0.0.4090 (Quest_BloodCoronation_PlaceOutOfLight = "Demeniss Bound",
        // Quest_SplitHorn_Boss_ThiefCave = "Hernand in Chaos"): QuestStaticInfo localized title is at +0x50.
        out_loc_title = *reinterpret_cast<const uint8_t* const*>(qip + 0x50);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

constexpr size_t kKnowledgeStateEntryStride = 0x18;
constexpr size_t kLevelGimmickSceneStride = 0xC0;

bool seh_read_knowledge_learned_array(const uint8_t* self_comps,
    const uint8_t*& out_arr, uint32_t& out_cnt) noexcept {
    out_arr = nullptr;
    out_cnt = 0;
    __try {
        if (!self_comps) return false;
        // ClientKnowledgeActorComponent verified at self_comps + 0x150 (0x0257AE25 -> 0x0245157E).
        const auto* kn_comp = *reinterpret_cast<const uint8_t* const*>(self_comps + 0x150);
        if (!kn_comp) return false;
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(kn_comp + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(kn_comp + 0x20);
        if (!arr || cnt == 0 || cnt > 65536u) return false;
        out_arr = arr;
        out_cnt = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_arr = nullptr;
        out_cnt = 0;
        return false;
    }
}

bool seh_is_knowledge_learned_at_level(const uint8_t* kn_state_arr, uint32_t kn_state_cnt,
    uint16_t kn_idx, uint32_t req_level) noexcept {
    if (!kn_state_arr || kn_idx >= kn_state_cnt) return false;
    __try {
        const int32_t level = *reinterpret_cast<const int32_t*>(
            kn_state_arr + static_cast<size_t>(kn_idx) * kKnowledgeStateEntryStride);
        return level >= static_cast<int32_t>(req_level > 0 ? req_level : 1u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_is_knowledge_learned(const uint8_t* kn_state_arr, uint32_t kn_state_cnt, uint16_t kn_idx) noexcept {
    return seh_is_knowledge_learned_at_level(kn_state_arr, kn_state_cnt, kn_idx, 1u);
}

void __fastcall nax_qh_ui_frame_update_hook(void* self, float dt);

HookedUiFrameSlot* find_hooked_ui_frame_slot(void* self) noexcept {
    if (!self) {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxUiFrameHooks; ++i) {
        if (g_ui_frame_slots[i].obj.load(std::memory_order_acquire) == self) {
            return &g_ui_frame_slots[i];
        }
    }
    return nullptr;
}

void seh_sync_live_ui_frame_vtable_slots(const HookedUiFrameSlot* slot) noexcept {
    if (!slot) {
        return;
    }
    const uintptr_t* orig_vt = slot->orig_vt.load(std::memory_order_acquire);
    uintptr_t* our_vt = slot->our_vt.load(std::memory_order_acquire);
    const size_t count = slot->slot_count.load(std::memory_order_acquire);
    const size_t hooked_slot = slot->hooked_slot.load(std::memory_order_acquire);
    if (!orig_vt || !our_vt || count == 0 || hooked_slot >= count) {
        return;
    }
    // Only sync from orig_vt when it resides inside CrimsonDesert.exe (.rdata);
    // never dereference a third-party heap vtable that could later be freed.
    const uintptr_t vt_va = reinterpret_cast<uintptr_t>(orig_vt);
    if (!is_in_module(vt_va, g_server_syms.module_base, g_server_syms.image_size) ||
        !is_in_module(vt_va + count * sizeof(uintptr_t) - 1, g_server_syms.module_base, g_server_syms.image_size)) {
        return;
    }
    __try {
        sync_single_hooked_vtable_slots(
            orig_vt, our_vt, count,
            hooked_slot,
            reinterpret_cast<uintptr_t>(&nax_qh_ui_frame_update_hook));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

FnUiMapUpdate seh_resolve_live_ui_frame_update_fn(const HookedUiFrameSlot* slot) noexcept {
    if (!slot) {
        return nullptr;
    }
    const FnUiMapUpdate fallback = slot->orig_update.load(std::memory_order_acquire);
    const uintptr_t* orig_vt = slot->orig_vt.load(std::memory_order_acquire);
    const size_t hooked_slot = slot->hooked_slot.load(std::memory_order_acquire);
    if (!orig_vt || hooked_slot >= kMaxVtableSlots) {
        return fallback;
    }
    const uintptr_t vt_va = reinterpret_cast<uintptr_t>(orig_vt);
    if (!is_in_module(vt_va + hooked_slot * sizeof(uintptr_t),
                      g_server_syms.module_base, g_server_syms.image_size)) {
        return fallback;
    }
    __try {
        const uintptr_t live = *reinterpret_cast<const volatile uintptr_t*>(orig_vt + hooked_slot);
        if (live != 0 && live != reinterpret_cast<uintptr_t>(&nax_qh_ui_frame_update_hook) &&
            (is_in_range(live, g_server_syms.code_base, g_server_syms.code_size) || is_executable_code_ptr(live))) {
            return reinterpret_cast<FnUiMapUpdate>(live);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return fallback;
}

bool seh_ui_frame_vtable_has_our_hook(const uintptr_t* vt, size_t hooked_slot) noexcept {
    if (!vt || hooked_slot >= kMaxVtableSlots) {
        return false;
    }
    __try {
        return *reinterpret_cast<const volatile uintptr_t*>(vt + hooked_slot) ==
               reinterpret_cast<uintptr_t>(&nax_qh_ui_frame_update_hook);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void reset_all_ui_map_drawn_states() noexcept {
    for (size_t i = 0; i < kMaxTrackedTeleporterPads; ++i) {
        g_wm_tp_drawn_states[i].store(kTpDrawnStateUnknown, std::memory_order_release);
        g_mm_tp_drawn_states[i].store(kTpDrawnStateUnknown, std::memory_order_release);
    }
}

struct PendingTpLock {
    uint16_t texture_id = 0xFFFFu;
    UiMapIconKey key{};
    uint32_t uid = 0;
    size_t row_idx = kMaxTrackedTeleporterPads;
    uint64_t queued_ms = 0;
    bool remove_on_materialize = false;
};
constexpr size_t kMaxPendingTpLocks = 512;
constexpr uint64_t kPendingTpLockTimeoutMs = 10000;
std::mutex g_pending_tp_locks_mutex;
std::vector<PendingTpLock> g_pending_tp_locks;
std::atomic<bool> g_has_pending_tp_locks{false};
std::atomic<uint32_t> g_async_tp_locks_succeeded{0};

void clear_pending_tp_locks() noexcept {
    std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
    g_pending_tp_locks.clear();
    g_has_pending_tp_locks.store(false, std::memory_order_release);
}

void mark_pending_tp_lock_for_removal(uint16_t tex_id, const UiMapIconKey& key, uint32_t uid) noexcept {
    if (!g_has_pending_tp_locks.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
    for (auto& existing : g_pending_tp_locks) {
        if (existing.texture_id == tex_id && existing.uid == uid &&
            existing.key.lg_idx == key.lg_idx && existing.key.scene_idx == key.scene_idx &&
            existing.key.type == key.type) {
            existing.remove_on_materialize = true;
        }
    }
}

bool enqueue_pending_tp_lock_dedup(const PendingTpLock& item) noexcept {
    std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
    for (auto& existing : g_pending_tp_locks) {
        if (existing.texture_id == item.texture_id && existing.uid == item.uid &&
            existing.key.lg_idx == item.key.lg_idx && existing.key.scene_idx == item.key.scene_idx &&
            existing.key.type == item.key.type) {
            existing.row_idx = item.row_idx;
            existing.remove_on_materialize = item.remove_on_materialize;
            return true;
        }
    }
    if (g_pending_tp_locks.size() >= kMaxPendingTpLocks) {
        return false;
    }
    g_pending_tp_locks.push_back(item);
    g_has_pending_tp_locks.store(true, std::memory_order_release);
    return true;
}

struct ClearTeleportableDiag {
    const char* reason = "ok";
    uint32_t lg = 0;
    uint32_t sc = 0;
    uint8_t ty = 0;
    uint16_t tx = 0;
    uint8_t is_lg = 0;
    uint8_t is_tp = 0;
};

bool seh_clear_world_map_icon_teleportable(
    FnUiMapFindIcon find_fn,
    void* ui_map,
    uint16_t tex_id,
    const UiMapIconKey* key,
    uint32_t uid_val,
    ClearTeleportableDiag* out_diag = nullptr) noexcept {
    if (!find_fn || !ui_map || !key) {
        if (out_diag) out_diag->reason = "null_arg";
        return false;
    }
    __try {
        void* icon_ptr = find_fn(ui_map, &tex_id, key, &uid_val);
        if (!icon_ptr) {
            if (out_diag) out_diag->reason = "find_null";
            return false;
        }
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        const uint32_t lg = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x00);
        const uint32_t sc = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x04);
        const uint8_t ty = icon[kUiMapIconOffsetKey + 0x08];
        const uint16_t tx = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
        const uint8_t is_lg = icon[kWorldMapIconOffsetIsLevelGimmick];
        const uint8_t is_tp = icon[kWorldMapIconOffsetIsTeleportable];
        if (out_diag) {
            out_diag->lg = lg;
            out_diag->sc = sc;
            out_diag->ty = ty;
            out_diag->tx = tx;
            out_diag->is_lg = is_lg;
            out_diag->is_tp = is_tp;
        }
        if (lg != key->lg_idx || sc != key->scene_idx || ty != kMapIconTypeLevelGimmick ||
            tx != tex_id || is_lg != 1u) {
            if (out_diag) out_diag->reason = "mismatch";
            return false;
        }
        icon[kWorldMapIconOffsetIsTeleportable] = 0u;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out_diag) out_diag->reason = "seh";
        return false;
    }
}

// Minimap-only UIMapTextureInfo rows leave WorldMap minScale (+0x74) and maxScale (+0x78)
// at 0.0f, causing WorldMap scale/hover/layout (0x140FD1AE2, 0x140FD7E0C, 0x140FF1E56) to
// multiply by raw unclamped WorldMap zoom (4x..6x when zoomed in). Only WorldMap reads
// +0x74/+0x78; setting safe defaults strictly on +0x38==0 rows with 0.0f bounds keeps
// mirrored icons at normal World Map size without affecting Minimap or native World Map icons.
void seh_ensure_mirrored_texture_world_map_scale_bounds(
    const ResolvedQuestSymbols& syms,
    uint16_t tex_id) noexcept {
    InfoMgrView tex_mgr{};
    if (!seh_get_info_mgr_view(syms.g_ui_map_tex_info_mgr, tex_mgr) ||
        tex_id >= tex_mgr.count) {
        return;
    }
    __try {
        uint32_t tkey = 0;
        const uint8_t* tname = nullptr;
        const uint8_t* tinfo_const = nullptr;
        if (!seh_read_info_entry(tex_mgr, tex_id, tkey, tname, tinfo_const) || !tinfo_const) {
            return;
        }
        auto* tinfo = const_cast<uint8_t*>(tinfo_const);
        if (tinfo[kUiMapTexInfoOffsetWorldMapVisible] != 0u && tex_id != kTexKnowledgeBoardpaper) {
            return;
        }
        float* min_scale = reinterpret_cast<float*>(tinfo + kUiMapTexInfoOffsetMinScale);
        float* max_scale = reinterpret_cast<float*>(tinfo + kUiMapTexInfoOffsetMaxScale);
        const bool is_quest_or_pin_tex =
            (tex_id == kTexQuestNotStarted || tex_id == kTexQuestInProgress || tex_id == kTexQuestCompleted);
        const float target_min = is_quest_or_pin_tex ? 0.95f : kMirroredIconWorldMapMinScale;
        const float target_max = is_quest_or_pin_tex ? 1.35f : kMirroredIconWorldMapMaxScale;
        if (*min_scale == 0.0f || (is_quest_or_pin_tex && *min_scale < target_min)) {
            *min_scale = target_min;
        }
        if (*max_scale == 0.0f || (is_quest_or_pin_tex && *max_scale < target_max)) {
            *max_scale = target_max;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool seh_verify_and_enable_mirrored_world_map_icon(
    FnUiMapFindIcon find_fn,
    void* ui_map,
    uint16_t tex_id,
    const UiMapIconKey* key,
    uint32_t uid_val) noexcept {
    if (!find_fn || !ui_map || !key) {
        return false;
    }
    __try {
        void* icon_ptr = find_fn(ui_map, &tex_id, key, &uid_val);
        if (!icon_ptr) {
            return false;
        }
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        const uint32_t lg = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x00);
        const uint32_t sc = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x04);
        const uint8_t ty = icon[kUiMapIconOffsetKey + 0x08];
        const uint16_t tx = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
        if (lg != key->lg_idx || sc != key->scene_idx || ty != key->type || tx != tex_id) {
            return false;
        }
        // Enable World Map scaling and visibility for mirrored Minimap-only icons whose
        // UIMapTextureInfo+0x38 is 0 (engine copies +0x38 -> WorldMapIcon+0x2A8 at 0x140FC944D
        // and skips scale/visibility at 0x140FD1AE2, 0x140FD7E0C, and 0x140FF23FB when 0).
        seh_ensure_mirrored_texture_world_map_scale_bounds(g_server_syms, tex_id);
        icon[kWorldMapIconOffsetIsWorldMapVisible] = 1u;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Copies CSS property 0x26 (background-image) from a live MiniMapIcon's "DefaultIcon" child element
// (+0x118 -> +0x20 UIStyle) onto the mirrored WorldMapIcon's "DefaultIcon" child element so fallback
// shell templates (such as MapIcon_UnknownShopIcon or LevelTreasureBox) render Pearl Abyss's exact
// native Minimap artwork instead of a generic '?' merchant or chest placeholder.
bool seh_copy_minimap_icon_artwork_to_world_map_icon(
    const ResolvedQuestSymbols& syms,
    FnUiMapFindIcon mm_find_fn,
    void* mm_obj,
    FnUiMapFindIcon wm_find_fn,
    void* wm_obj,
    uint16_t tex_id,
    const UiMapIconKey* key,
    uint32_t uid_val) noexcept {
    if (!syms.can_copy_ui_style_image() || !mm_find_fn || !mm_obj || !wm_find_fn || !wm_obj || !key || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        void* mm_icon_ptr = mm_find_fn(mm_obj, &tex_id, key, &uid_val);
        void* wm_icon_ptr = wm_find_fn(wm_obj, &tex_id, key, &uid_val);
        if (!mm_icon_ptr || !wm_icon_ptr) {
            return false;
        }
        auto* mm_icon = reinterpret_cast<uint8_t*>(mm_icon_ptr);
        auto* wm_icon = reinterpret_cast<uint8_t*>(wm_icon_ptr);
        if (*reinterpret_cast<const uint16_t*>(mm_icon + kUiMapIconOffsetTex) != tex_id ||
            *reinterpret_cast<const uint16_t*>(wm_icon + kUiMapIconOffsetTex) != tex_id) {
            return false;
        }
        auto* mm_default_elem = *reinterpret_cast<uint8_t**>(mm_icon + kUiMapIconOffsetDefaultIconElem);
        auto* wm_default_elem = *reinterpret_cast<uint8_t**>(wm_icon + kUiMapIconOffsetDefaultIconElem);
        if (!mm_default_elem || !wm_default_elem) {
            return false;
        }
        void* mm_style = *reinterpret_cast<void**>(mm_default_elem + kUiElemOffsetStyle);
        void* wm_style = *reinterpret_cast<void**>(wm_default_elem + kUiElemOffsetStyle);
        if (!mm_style || !wm_style) {
            return false;
        }

        alignas(8) uint8_t prop_val[0x20] = {};
        const uint8_t prop_id = kUiStylePropBackgroundImage;
        auto fn_get_prop = reinterpret_cast<FnUiStyleGetProperty>(syms.fn_ui_style_get_property);
        auto fn_resolve = reinterpret_cast<FnUiStyleResolveValue>(syms.fn_ui_style_resolve_value);
        auto fn_set_prop = reinterpret_cast<FnUiStyleSetPropertyStr>(syms.fn_ui_style_set_property_str);

        fn_get_prop(mm_style, prop_val, &prop_id);
        const uint8_t* slot = fn_resolve(prop_val);
        if (!slot) {
            return false;
        }
        const uint8_t* raw_ptr = *reinterpret_cast<const uint8_t* const*>(slot);
        if (reinterpret_cast<uintptr_t>(raw_ptr) <= 0x10000u) {
            return false;
        }
        const uint8_t is_direct = slot[0x0E];
        const uint8_t* img_val = (is_direct == 0u) ? (raw_ptr + 0x10) : raw_ptr;
        const void* str_buf = *reinterpret_cast<const void* const*>(img_val);
        if (reinterpret_cast<uintptr_t>(str_buf) <= 0x10000u) {
            return false;
        }
        const uint8_t flag = 0u;
        fn_set_prop(wm_style, &prop_id, img_val, &flag);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Exact 16-byte PaStyleImgStr layout verified at 0x140FE7412..0x140FE7492.
struct PaStyleImgStr {
    void* buf = nullptr;
    uint8_t tag = 2u;
    uint8_t pad[7] = {};
};

bool seh_set_default_icon_bg_image_cstr(
    const ResolvedQuestSymbols& syms,
    void* icon_ptr,
    const char* img_cstr) noexcept {
    if (!syms.can_reveal_unknown_merchants() || !icon_ptr || !img_cstr || img_cstr[0] == '\0' || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        auto* def_elem = *reinterpret_cast<uint8_t**>(icon + kUiMapIconOffsetDefaultIconElem);
        if (!def_elem) {
            return false;
        }
        void* style = *reinterpret_cast<void**>(def_elem + kUiElemOffsetStyle);
        if (!style) {
            return false;
        }
        PaStyleImgStr img{};
        img.buf = syms.g_empty_pa_str_buf;
        img.tag = 2u;
        auto fn_assign = reinterpret_cast<FnPaStrAssign>(syms.fn_pa_str_assign);
        auto fn_norm1 = reinterpret_cast<FnPaStrOp>(syms.fn_pa_str_norm1);
        auto fn_norm2 = reinterpret_cast<FnPaStrOp>(syms.fn_pa_str_norm2);
        auto fn_set_prop = reinterpret_cast<FnUiStyleSetPropertyStr>(syms.fn_ui_style_set_property_str);
        auto fn_dtor = reinterpret_cast<FnPaStrOp>(syms.fn_pa_str_dtor);

        fn_assign(&img, img_cstr);
        fn_norm1(&img);
        fn_norm2(&img);
        const uint8_t prop_id = kUiStylePropBackgroundImage;
        const uint8_t flag = 0u;
        fn_set_prop(style, &prop_id, &img, &flag);
        fn_dtor(&img);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Clears the inline CSS property 0x26 (background-image) override on DefaultIcon->style so the
// WorldMapIcon reverts from the engine's '?' override to its template's real category artwork.
bool seh_clear_default_icon_bg_image(
    const ResolvedQuestSymbols& syms,
    void* icon_ptr) noexcept {
    if (!syms.fn_ui_style_clear_property || !icon_ptr || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        auto* def_elem = *reinterpret_cast<uint8_t**>(icon + kUiMapIconOffsetDefaultIconElem);
        if (!def_elem) return false;
        void* style = *reinterpret_cast<void**>(def_elem + kUiElemOffsetStyle);
        if (!style) return false;
        const uint8_t prop_id = kUiStylePropBackgroundImage;
        auto fn_clear = reinterpret_cast<FnUiStyleClearProperty>(syms.fn_ui_style_clear_property);
        fn_clear(style, &prop_id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_default_icon_bg_image_cstr(
    const ResolvedQuestSymbols& syms,
    void* icon_ptr,
    char* out_buf,
    size_t out_cap) noexcept {
    if (out_buf && out_cap > 0) out_buf[0] = '\0';
    if (!syms.can_copy_ui_style_image() || !icon_ptr || !out_buf || out_cap < 2 || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        auto* def_elem = *reinterpret_cast<uint8_t**>(icon + kUiMapIconOffsetDefaultIconElem);
        if (!def_elem) return false;
        void* style = *reinterpret_cast<void**>(def_elem + kUiElemOffsetStyle);
        if (!style) return false;

        alignas(8) uint8_t prop_val[0x20] = {};
        const uint8_t prop_id = kUiStylePropBackgroundImage;
        auto fn_get = reinterpret_cast<FnUiStyleGetProperty>(syms.fn_ui_style_get_property);
        auto fn_res = reinterpret_cast<FnUiStyleResolveValue>(syms.fn_ui_style_resolve_value);
        fn_get(style, prop_val, &prop_id);
        const uint8_t* slot = fn_res(prop_val);
        if (!slot) return false;
        const uint8_t* raw_ptr = *reinterpret_cast<const uint8_t* const*>(slot);
        if (reinterpret_cast<uintptr_t>(raw_ptr) <= 0x10000u) return false;
        const uint8_t* img_val = (slot[0x0E] == 0u) ? (raw_ptr + 0x10) : raw_ptr;
        const auto* str_ptr = *reinterpret_cast<const uint8_t* const*>(img_val);
        if (reinterpret_cast<uintptr_t>(str_ptr) <= 0x10000u) return false;
        size_t len = 0;
        return seh_read_pa_string(str_ptr, out_buf, out_cap, len) && len > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
        return false;
    }
}

bool seh_apply_grayscale_flag_to_icon_ptr(
    const ResolvedQuestSymbols& syms,
    void* icon_ptr) noexcept {
    if (!syms.can_reveal_unknown_merchants() || !icon_ptr || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        auto* def_elem = *reinterpret_cast<uint8_t**>(icon + kUiMapIconOffsetDefaultIconElem);
        if (!def_elem) return false;
        auto* style = *reinterpret_cast<uint8_t**>(def_elem + kUiElemOffsetStyle);
        if (!style) return false;
        auto* owner = *reinterpret_cast<uint8_t**>(style);
        if (!owner) return false;
        auto* owner_a0 = *reinterpret_cast<uint8_t**>(owner + 0xA0);
        if (owner_a0 && *reinterpret_cast<const uint64_t*>(owner_a0 + 0x08) != 0u) {
            return false;
        }
        if (*syms.g_cpp_grayscale_flag_hash == 0u) return false;
        void* class_list = *reinterpret_cast<void**>(style + 0x08);
        if (!class_list) return false;
        auto fn_add = reinterpret_cast<FnUiClassAdd>(syms.fn_ui_class_add);
        auto fn_commit = reinterpret_cast<FnUiClassCommit>(syms.fn_ui_class_commit);
        auto fn_dirty = reinterpret_cast<FnUiStyleMarkDirty>(syms.fn_ui_style_mark_dirty);
        if (fn_add(class_list, syms.g_cpp_grayscale_flag_hash) != 0u) {
            fn_commit(class_list);
            fn_dirty(style);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_remove_grayscale_flag_from_icon_ptr(
    const ResolvedQuestSymbols& syms,
    void* icon_ptr) noexcept {
    if (!syms.fn_ui_remove_class || !syms.g_cpp_grayscale_flag_hash || !icon_ptr || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        auto* def_elem = *reinterpret_cast<uint8_t**>(icon + kUiMapIconOffsetDefaultIconElem);
        if (!def_elem) return false;
        void* style = *reinterpret_cast<void**>(def_elem + kUiElemOffsetStyle);
        if (!style) return false;
        auto fn_remove = reinterpret_cast<FnUiRemoveClass>(syms.fn_ui_remove_class);
        fn_remove(style, syms.g_cpp_grayscale_flag_hash);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Reads the real category image path from UIMapTextureInfo[tex_id] + 0x40 -> g_ui_string_table -> +0x10
// (exact chain verified at 0x140FE73A0..0x140FE73E6).
bool seh_resolve_icon_image_path_from_tex(
    const ResolvedQuestSymbols& syms,
    uint16_t tex_id,
    char* out_path,
    size_t path_cap,
    char* out_tex_name,
    size_t name_cap) noexcept {
    if (out_path && path_cap > 0) out_path[0] = '\0';
    if (out_tex_name && name_cap > 0) out_tex_name[0] = '\0';
    InfoMgrView tex_mgr{};
    InfoMgrView str_tbl{};
    if (!seh_get_info_mgr_view(syms.g_ui_map_tex_info_mgr, tex_mgr) ||
        !seh_get_info_mgr_view(syms.g_ui_string_table, str_tbl) ||
        tex_id >= tex_mgr.count) {
        return false;
    }
    __try {
        uint32_t tkey = 0;
        const uint8_t* tname = nullptr;
        const uint8_t* tinfo = nullptr;
        if (!seh_read_info_entry(tex_mgr, tex_id, tkey, tname, tinfo) || !tinfo) {
            return false;
        }
        if (tname && out_tex_name && name_cap > 1) {
            size_t nlen = 0;
            seh_read_pa_string(tname, out_tex_name, name_cap, nlen);
        }
        const uint16_t str_idx = *reinterpret_cast<const uint16_t*>(tinfo + 0x40);
        if (str_idx == 0xFFFFu || str_idx >= str_tbl.count) {
            return false;
        }
        uint32_t skey = 0;
        const uint8_t* sname = nullptr;
        const uint8_t* sinfo = nullptr;
        if (!seh_read_info_entry(str_tbl, str_idx, skey, sname, sinfo) || !sinfo) {
            return false;
        }
        const auto* pa_str = *reinterpret_cast<const uint8_t* const*>(sinfo + 0x10);
        if (!pa_str) {
            return false;
        }
        size_t len = 0;
        return seh_read_pa_string(pa_str, out_path, path_cap, len) && len > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out_path && path_cap > 0) out_path[0] = '\0';
        return false;
    }
}

struct MerchantMetadataRaw {
    char role_loc[128] = {};
    char npc_name_loc[128] = {};
    char combined_hint[384] = {};
};

// Follows the verified engine chain:
// NpcScheduleInfo[npc_sched_idx] + 0x58 -> + 0x78 (char_idx)
// -> CharacterStaticInfo[char_idx] (+0x110 localized name, +0xA4 npc_info_idx)
// -> NpcInfo[npc_info_idx] (+0x48 localized role/title, +0x12 shop_info_idx)
// -> ShopInfo[shop_info_idx] (internal shop name).
bool seh_resolve_merchant_metadata(
    const ResolvedQuestSymbols& syms,
    uint32_t npc_sched_idx,
    MerchantMetadataRaw& out) noexcept {
    out = MerchantMetadataRaw{};
    if (npc_sched_idx == 0xFFFFFFFFu || !syms.g_npc_schedule_info_mgr || !syms.g_character_info_mgr) {
        return false;
    }
    InfoMgrView sched_mgr{};
    InfoMgrView char_mgr{};
    if (!seh_get_info_mgr_view(syms.g_npc_schedule_info_mgr, sched_mgr) ||
        !seh_get_info_mgr_view(syms.g_character_info_mgr, char_mgr) ||
        npc_sched_idx >= sched_mgr.count) {
        return false;
    }
    InfoMgrView npc_mgr{};
    InfoMgrView shop_mgr{};
    L10nPoolView l10n{};
    const bool has_npc_mgr = seh_get_info_mgr_view(syms.g_npc_info_mgr, npc_mgr);
    const bool has_shop_mgr = seh_get_info_mgr_view(syms.g_shop_info_mgr, shop_mgr);
    const bool has_l10n = seh_get_l10n_pool(syms.g_l10n_mgr, l10n);

    __try {
        uint32_t skey = 0;
        const uint8_t* sname = nullptr;
        const uint8_t* sinfo = nullptr;
        if (!seh_read_info_entry(sched_mgr, npc_sched_idx, skey, sname, sinfo) || !sinfo) {
            return false;
        }
        const auto* sched_sub = *reinterpret_cast<const uint8_t* const*>(sinfo + 0x58);
        if (!sched_sub) {
            return false;
        }
        const uint16_t char_idx = *reinterpret_cast<const uint16_t*>(sched_sub + 0x78);
        if (char_idx == 0xFFFFu || char_idx >= char_mgr.count) {
            return false;
        }

        uint32_t ckey = 0;
        const uint8_t* cname_obj = nullptr;
        const uint8_t* cinfo = nullptr;
        if (!seh_read_info_entry(char_mgr, char_idx, ckey, cname_obj, cinfo) || !cinfo) {
            return false;
        }

        char char_internal[128] = {};
        char npc_internal[128] = {};
        char shop_internal[128] = {};
        size_t len = 0;
        if (cname_obj) {
            seh_read_pa_string(cname_obj, char_internal, sizeof(char_internal), len);
        }
        if (has_l10n) {
            const auto* loc_cname = *reinterpret_cast<const uint8_t* const*>(cinfo + 0x110);
            if (loc_cname) {
                seh_read_loc_string(l10n, loc_cname, out.npc_name_loc, sizeof(out.npc_name_loc), len);
            }
        }

        const uint16_t npc_info_idx = *reinterpret_cast<const uint16_t*>(cinfo + 0xA4);
        if (has_npc_mgr && npc_info_idx != 0xFFFFu && npc_info_idx < npc_mgr.count) {
            uint32_t nkey = 0;
            const uint8_t* nname_obj = nullptr;
            const uint8_t* ninfo = nullptr;
            if (seh_read_info_entry(npc_mgr, npc_info_idx, nkey, nname_obj, ninfo) && ninfo) {
                if (nname_obj) {
                    seh_read_pa_string(nname_obj, npc_internal, sizeof(npc_internal), len);
                }
                if (has_l10n) {
                    const auto* loc_role = *reinterpret_cast<const uint8_t* const*>(ninfo + 0x48);
                    if (loc_role) {
                        seh_read_loc_string(l10n, loc_role, out.role_loc, sizeof(out.role_loc), len);
                    }
                }
                const uint16_t shop_idx = *reinterpret_cast<const uint16_t*>(ninfo + 0x12);
                if (has_shop_mgr && shop_idx != 0xFFFFu && shop_idx < shop_mgr.count) {
                    uint32_t shkey = 0;
                    const uint8_t* shname_obj = nullptr;
                    const uint8_t* shinfo = nullptr;
                    if (seh_read_info_entry(shop_mgr, shop_idx, shkey, shname_obj, shinfo) && shname_obj) {
                        seh_read_pa_string(shname_obj, shop_internal, sizeof(shop_internal), len);
                    }
                }
            }
        }

        std::snprintf(out.combined_hint, sizeof(out.combined_hint), "%s %s %s %s",
            shop_internal, npc_internal, out.role_loc, char_internal);
        return out.role_loc[0] != '\0' || out.npc_name_loc[0] != '\0' ||
               shop_internal[0] != '\0' || npc_internal[0] != '\0' || char_internal[0] != '\0';
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = MerchantMetadataRaw{};
        return false;
    }
}

struct MerchantCategoryIconAtlas {
    static constexpr size_t kCount = static_cast<size_t>(MerchantCategory::Count);
    char paths[kCount][256] = {};
    uint32_t populated_count = 0;
    bool tex_table_harvested = false;
};
// UI-update-thread-only cached native shop category icon atlas (populated once per session).
MerchantCategoryIconAtlas g_merchant_icon_atlas{};

bool is_unknown_question_image_path(const char* path) noexcept {
    if (!path || path[0] == '\0') {
        return true;
    }
    std::string_view sv(path);
    auto has_ci = [&](std::string_view needle) noexcept -> bool {
        if (needle.size() > sv.size()) return false;
        for (size_t i = 0; i + needle.size() <= sv.size(); ++i) {
            bool match = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                char a = sv[i + j];
                char b = needle[j];
                if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
                if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
                if (a != b) { match = false; break; }
            }
            if (match) return true;
        }
        return false;
    };
    return has_ci("unknown") || has_ci("question");
}

void seh_harvest_merchant_atlas_from_tex_table(
    const ResolvedQuestSymbols& syms,
    MerchantCategoryIconAtlas& atlas) noexcept {
    InfoMgrView tex_mgr{};
    if (!seh_get_info_mgr_view(syms.g_ui_map_tex_info_mgr, tex_mgr)) {
        return;
    }
    const uint32_t lim = (tex_mgr.count < 4096u) ? tex_mgr.count : 4096u;
    for (uint32_t i = 0; i < lim; ++i) {
        char img_path[256] = {};
        char tex_name[128] = {};
        if (!seh_resolve_icon_image_path_from_tex(
                syms, static_cast<uint16_t>(i), img_path, sizeof(img_path), tex_name, sizeof(tex_name))) {
            continue;
        }
        if (is_unknown_question_image_path(img_path)) {
            continue;
        }
        char hint[384] = {};
        std::snprintf(hint, sizeof(hint), "%s %s", tex_name, img_path);
        const MerchantCategory cat = classify_merchant_category(hint);
        const size_t cidx = static_cast<size_t>(cat);
        if (cat != MerchantCategory::Unknown && cidx < MerchantCategoryIconAtlas::kCount &&
            atlas.paths[cidx][0] == '\0') {
            std::snprintf(atlas.paths[cidx], sizeof(atlas.paths[cidx]), "%s", img_path);
            ++atlas.populated_count;
        }
    }
}

struct LiveUnknownMerchantCandidate {
    void* icon_ptr = nullptr;
    uint32_t npc_sched_idx = 0xFFFFFFFFu;
    uint16_t tex_id = 0xFFFFu;
    MerchantCategory category = MerchantCategory::Unknown;
    float pos[3] = {};
    char real_img_path[256] = {};
    char tex_internal_name[128] = {};
    char role_loc[128] = {};
    char npc_name_loc[128] = {};
};

struct UnknownMerchantScanDiag {
    uint32_t total_icons_seen = 0;
    uint32_t npc_sched_icons_seen = 0;
    uint32_t discovered_npc_harvested = 0;
    uint32_t atlas_categories = 0;
    uint32_t undiscovered_hits = 0;
    uint32_t distinct_category_art_hits = 0;
    uint32_t fallback_bag_hits = 0;
    uint16_t sample_tex = 0xFFFFu;
    uint32_t sample_npc_sched = 0xFFFFFFFFu;
    uint8_t sample_cat = 0;
    char sample_role[64] = {};
    char sample_tex_name[64] = {};
    char sample_img_path[96] = {};
};

bool seh_scan_live_unknown_merchant_icons(
    const ResolvedQuestSymbols& syms,
    void* wm_obj,
    LiveUnknownMerchantCandidate* out_arr,
    size_t max_out,
    size_t& out_count,
    UnknownMerchantScanDiag* out_diag = nullptr,
    CachedNpcWorldPos* out_pos_arr = nullptr,
    size_t max_pos = 0,
    size_t* out_pos_count = nullptr) noexcept {
    out_count = 0;
    if (out_pos_count) *out_pos_count = 0;
    if (out_diag) {
        *out_diag = UnknownMerchantScanDiag{};
    }
    if (!wm_obj || !out_arr || max_out == 0 || !syms.can_reveal_unknown_merchants()) {
        return false;
    }

    if (!g_merchant_icon_atlas.tex_table_harvested) {
        seh_harvest_merchant_atlas_from_tex_table(syms, g_merchant_icon_atlas);
        g_merchant_icon_atlas.tex_table_harvested = true;
    }
    MerchantCategoryIconAtlas& atlas = g_merchant_icon_atlas;

    __try {
        // WorldMap inherits UIMapManager at +0x00 (verified in 0x14101B286 -> 0x14105E100),
        // plus an auxiliary icon map at +0x3D0 (verified in 0x14101B25A -> 0x14079B6F0 -> entry+0x28).
        const auto* wm_mgr = reinterpret_cast<const uint8_t*>(wm_obj);

        auto visit_all_icons = [&](auto&& fn) noexcept {
            // 1. WorldMap actor/NPC icon nodes (+0x1BC/+0x1D0)
            const uint32_t actor_node_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetActorIconCount);
            const auto* const* actor_nodes = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetActorIconNodes);
            if (actor_nodes && actor_node_cnt <= 4096u) {
                for (uint32_t i = 0; i < actor_node_cnt; ++i) {
                    const uint8_t* node = actor_nodes[i];
                    if (!node) continue;
                    const auto* const* icon_vec = *reinterpret_cast<const uint8_t* const* const*>(node + 0x08);
                    const uint32_t icon_cnt = *reinterpret_cast<const uint32_t*>(node + 0x10);
                    if (!icon_vec || icon_cnt == 0 || icon_cnt > 64u) continue;
                    for (uint32_t j = 0; j < icon_cnt; ++j) {
                        fn(icon_vec[j]);
                    }
                }
            }
            // 2. WorldMap static icon groups (+0x15C/+0x170)
            const uint32_t static_grp_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetStaticIconCount);
            const auto* const* static_grps = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetStaticIconNodes);
            if (static_grps && static_grp_cnt <= 4096u) {
                for (uint32_t i = 0; i < static_grp_cnt; ++i) {
                    const uint8_t* grp = static_grps[i];
                    if (!grp) continue;
                    const uint8_t* inner_map = grp + 0x08;
                    const uint32_t entry_cnt = *reinterpret_cast<const uint32_t*>(inner_map + 0x04);
                    const auto* const* entries = *reinterpret_cast<const uint8_t* const* const*>(inner_map + 0x18);
                    if (!entries || entry_cnt == 0 || entry_cnt > 8192u) continue;
                    for (uint32_t j = 0; j < entry_cnt; ++j) {
                        const uint8_t* entry = entries[j];
                        if (!entry) continue;
                        fn(*reinterpret_cast<const uint8_t* const*>(entry + 0x18));
                    }
                }
            }
            // 3. WorldMap auxiliary icon hash map at +0x3D0 (+0x04 count, +0x18 entries -> entry+0x28 icon*)
            const uint8_t* aux_map = wm_mgr + 0x3D0u;
            const uint32_t aux_cnt = *reinterpret_cast<const uint32_t*>(aux_map + 0x04);
            const auto* const* aux_entries = *reinterpret_cast<const uint8_t* const* const*>(aux_map + 0x18);
            if (aux_entries && aux_cnt > 0 && aux_cnt <= 8192u) {
                for (uint32_t i = 0; i < aux_cnt; ++i) {
                    const uint8_t* entry = aux_entries[i];
                    if (!entry) continue;
                    fn(*reinterpret_cast<const uint8_t* const*>(entry + 0x28));
                }
            }
        };

        // Pass 1: Harvest live background-image paths from already-discovered NPC icons on WorldMap,
        // and record live (npc_sched_idx -> world pos) into caller's POD buffer for Vendor Pin buttons.
        visit_all_icons([&](const uint8_t* icon) noexcept {
            if (!icon) return;
            const uint32_t npc_sched_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetNpcSchedIdx);
            if (npc_sched_idx == 0xFFFFFFFFu) {
                return;
            }
            if (out_pos_arr && out_pos_count && *out_pos_count < max_pos) {
                const float ix = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x00);
                const float iy = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x04);
                const float iz = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x08);
                if (is_coord_nonzero(ix, iy, iz)) {
                    out_pos_arr[(*out_pos_count)++] = CachedNpcWorldPos{npc_sched_idx, ix, iy, iz};
                }
            }
            if (icon[kUiMapIconOffsetIsDiscovered] == 0u) {
                return;
            }
            char live_img[256] = {};
            if (!seh_read_default_icon_bg_image_cstr(syms, const_cast<uint8_t*>(icon), live_img, sizeof(live_img)) ||
                is_unknown_question_image_path(live_img)) {
                return;
            }
            const uint16_t tex_id = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
            char tex_img[256] = {};
            char tex_name[128] = {};
            seh_resolve_icon_image_path_from_tex(syms, tex_id, tex_img, sizeof(tex_img), tex_name, sizeof(tex_name));
            MerchantMetadataRaw meta{};
            seh_resolve_merchant_metadata(syms, npc_sched_idx, meta);
            char hint[512] = {};
            std::snprintf(hint, sizeof(hint), "%s %s %s", tex_name, meta.combined_hint, live_img);
            const MerchantCategory cat = classify_merchant_category(hint);
            const size_t cidx = static_cast<size_t>(cat);
            if (cat != MerchantCategory::Unknown && cidx < MerchantCategoryIconAtlas::kCount) {
                if (atlas.paths[cidx][0] == '\0') {
                    ++atlas.populated_count;
                }
                std::snprintf(atlas.paths[cidx], sizeof(atlas.paths[cidx]), "%s", live_img);
                if (out_diag) ++out_diag->discovered_npc_harvested;
            }
        });
        if (out_diag) {
            out_diag->atlas_categories = atlas.populated_count;
        }

        // Pass 2: Collect undiscovered NPC/merchant icons and assign their per-category native artwork.
        visit_all_icons([&](const uint8_t* icon) noexcept {
            if (!icon || out_count >= max_out) {
                return;
            }
            if (out_diag) ++out_diag->total_icons_seen;
            const uint32_t npc_sched_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetNpcSchedIdx);
            if (npc_sched_idx == 0xFFFFFFFFu) {
                return;
            }
            if (out_diag) ++out_diag->npc_sched_icons_seen;

            // Verified at 0x140FE7397: WorldMapIcon+0x1E6 == 0 means undiscovered ('?'), 1 means discovered.
            if (icon[kUiMapIconOffsetIsDiscovered] != 0u) {
                return;
            }
            if (out_diag) ++out_diag->undiscovered_hits;

            for (size_t k = 0; k < out_count; ++k) {
                if (out_arr[k].npc_sched_idx == npc_sched_idx) {
                    return;
                }
            }
            const uint16_t tex_id = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
            LiveUnknownMerchantCandidate item{};
            seh_resolve_icon_image_path_from_tex(
                syms, tex_id, item.real_img_path, sizeof(item.real_img_path),
                item.tex_internal_name, sizeof(item.tex_internal_name));

            MerchantMetadataRaw meta{};
            seh_resolve_merchant_metadata(syms, npc_sched_idx, meta);
            std::snprintf(item.role_loc, sizeof(item.role_loc), "%s", meta.role_loc);
            std::snprintf(item.npc_name_loc, sizeof(item.npc_name_loc), "%s", meta.npc_name_loc);

            char full_hint[512] = {};
            std::snprintf(full_hint, sizeof(full_hint), "%s %s", meta.combined_hint, item.tex_internal_name);
            item.category = classify_merchant_category(full_hint);
            const size_t cidx = static_cast<size_t>(item.category);
            if (item.category != MerchantCategory::Unknown && cidx < MerchantCategoryIconAtlas::kCount &&
                atlas.paths[cidx][0] != '\0') {
                std::snprintf(item.real_img_path, sizeof(item.real_img_path), "%s", atlas.paths[cidx]);
                if (out_diag) ++out_diag->distinct_category_art_hits;
            } else if (is_unknown_question_image_path(item.real_img_path)) {
                item.real_img_path[0] = '\0';
                if (out_diag) ++out_diag->fallback_bag_hits;
            } else {
                if (out_diag) ++out_diag->distinct_category_art_hits;
            }

            if (out_diag && (out_diag->sample_tex == 0xFFFFu ||
                             (out_diag->sample_img_path[0] == '\0' && item.real_img_path[0] != '\0'))) {
                out_diag->sample_tex = tex_id;
                out_diag->sample_npc_sched = npc_sched_idx;
                out_diag->sample_cat = static_cast<uint8_t>(item.category);
                std::snprintf(out_diag->sample_role, sizeof(out_diag->sample_role), "%s", item.role_loc);
                std::snprintf(out_diag->sample_tex_name, sizeof(out_diag->sample_tex_name), "%s", item.tex_internal_name);
                std::snprintf(out_diag->sample_img_path, sizeof(out_diag->sample_img_path), "%s", item.real_img_path);
            }
            item.icon_ptr = const_cast<uint8_t*>(icon);
            item.npc_sched_idx = npc_sched_idx;
            item.tex_id = tex_id;
            item.pos[0] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x00);
            item.pos[1] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x04);
            item.pos[2] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x08);
            out_arr[out_count++] = item;
        });
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

uint64_t make_unknown_poi_stable_key(uint16_t node_idx, const UiMapIconKey& key, uint32_t uid) noexcept {
    if (node_idx != 0xFFFFu) {
        return (1ULL << 60) | static_cast<uint64_t>(node_idx);
    }
    const uint64_t k_lo = (static_cast<uint64_t>(key.lg_idx) << 20) ^
                          (static_cast<uint64_t>(key.scene_idx) * 2654435761ULL) ^
                          static_cast<uint64_t>(uid);
    return (2ULL << 60) |
           (static_cast<uint64_t>(key.type) << 52) |
           (k_lo & 0x000FFFFFFFFFFFFFULL);
}

struct LiveUnknownPoiCandidate {
    void* icon_ptr = nullptr;
    uint64_t stable_key = 0;
    uint16_t node_idx = 0xFFFFu;
    uint16_t parent_node_idx = 0xFFFFu;
    uint16_t tex_id = 0xFFFFu;
    float pos[3] = {};
    char real_img_path[256] = {};
    char tex_internal_name[128] = {};
    char title_loc[160] = {};
    char desc_loc[256] = {};
};

struct UnknownPoiScanDiag {
    uint32_t non_npc_undiscovered = 0;
    uint32_t node_hits = 0;
    uint32_t gimmick_hits = 0;
    uint32_t other_hits = 0;
    uint32_t art_hits = 0;
    uint16_t sample_node = 0xFFFFu;
    uint16_t sample_tex = 0xFFFFu;
    char sample_title[64] = {};
    char sample_tex_name[64] = {};
    char sample_img_path[96] = {};
};

bool seh_resolve_ui_string_table_entry(
    const ResolvedQuestSymbols& syms,
    uint16_t str_idx,
    char* out_buf,
    size_t out_cap) noexcept {
    if (!out_buf || out_cap < 2 || str_idx == 0xFFFFu) {
        return false;
    }
    out_buf[0] = '\0';
    InfoMgrView str_tbl{};
    if (!seh_get_info_mgr_view(syms.g_ui_string_table, str_tbl) || str_idx >= str_tbl.count) {
        return false;
    }
    __try {
        uint32_t skey = 0;
        const uint8_t* sname = nullptr;
        const uint8_t* sinfo = nullptr;
        if (!seh_read_info_entry(str_tbl, str_idx, skey, sname, sinfo) || !sinfo) {
            return false;
        }
        const auto* pa_str = *reinterpret_cast<const uint8_t* const*>(sinfo + 0x10);
        if (!pa_str) {
            return false;
        }
        size_t len = 0;
        return seh_read_pa_string(pa_str, out_buf, out_cap, len) && len > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
        return false;
    }
}

void seh_resolve_unknown_poi_metadata(
    const ResolvedQuestSymbols& syms,
    uint16_t node_idx,
    uint16_t tex_id,
    uint16_t& out_parent_node_idx,
    char* out_img_path,
    size_t img_cap,
    char* out_tex_name,
    size_t tex_name_cap,
    char* out_title,
    size_t title_cap,
    char* out_desc,
    size_t desc_cap) noexcept {
    out_parent_node_idx = 0xFFFFu;
    if (out_img_path && img_cap > 0) out_img_path[0] = '\0';
    if (out_tex_name && tex_name_cap > 0) out_tex_name[0] = '\0';
    if (out_title && title_cap > 0) out_title[0] = '\0';
    if (out_desc && desc_cap > 0) out_desc[0] = '\0';

    seh_resolve_icon_image_path_from_tex(syms, tex_id, out_img_path, img_cap, out_tex_name, tex_name_cap);
    if (out_img_path && is_unknown_question_image_path(out_img_path)) {
        out_img_path[0] = '\0';
    }

    L10nPoolView l10n{};
    const bool has_l10n = seh_get_l10n_pool(syms.g_l10n_mgr, l10n);

    __try {
        InfoMgrView node_mgr{};
        if (node_idx != 0xFFFFu && seh_get_info_mgr_view(syms.g_node_info_mgr, node_mgr) && node_idx < node_mgr.count) {
            uint32_t nkey = 0;
            const uint8_t* nname = nullptr;
            const uint8_t* ninfo = nullptr;
            if (seh_read_info_entry(node_mgr, node_idx, nkey, nname, ninfo) && ninfo) {
                const uint16_t parent_idx = *reinterpret_cast<const uint16_t*>(ninfo + kNodeInfoOffsetParentIdx);
                out_parent_node_idx = parent_idx;
                const uint8_t* parent_info = nullptr;
                if (parent_idx != 0xFFFFu && parent_idx < node_mgr.count) {
                    uint32_t pkey = 0;
                    const uint8_t* pname = nullptr;
                    seh_read_info_entry(node_mgr, parent_idx, pkey, pname, parent_info);
                }

                if (out_img_path && out_img_path[0] == '\0') {
                    uint16_t icon_str_idx = *reinterpret_cast<const uint16_t*>(ninfo + kNodeInfoOffsetIconStrIdx);
                    if (icon_str_idx == 0xFFFFu && parent_info) {
                        icon_str_idx = *reinterpret_cast<const uint16_t*>(parent_info + kNodeInfoOffsetIconStrIdx);
                    }
                    if (icon_str_idx != 0xFFFFu) {
                        char node_img[256] = {};
                        if (seh_resolve_ui_string_table_entry(syms, icon_str_idx, node_img, sizeof(node_img)) &&
                            !is_unknown_question_image_path(node_img)) {
                            std::snprintf(out_img_path, img_cap, "%s", node_img);
                        }
                    }
                }

                if (has_l10n && out_title && title_cap > 1) {
                    auto try_read_loc = [&](const uint8_t* obj, size_t off, char* dst, size_t cap) noexcept -> bool {
                        if (!obj || !dst || cap < 2) return false;
                        const auto* loc = *reinterpret_cast<const uint8_t* const*>(obj + off);
                        if (!loc) return false;
                        char tmp[256] = {};
                        size_t len = 0;
                        if (seh_read_loc_string(l10n, loc, tmp, sizeof(tmp), len) && len > 0 &&
                            std::strcmp(tmp, "???") != 0) {
                            std::snprintf(dst, cap, "%s", tmp);
                            return true;
                        }
                        return false;
                    };
                    if (!try_read_loc(ninfo, kNodeInfoOffsetDiscNameLoc, out_title, title_cap)) {
                        if (!try_read_loc(ninfo, kNodeInfoOffsetBaseNameLoc, out_title, title_cap) && parent_info) {
                            if (!try_read_loc(parent_info, kNodeInfoOffsetDiscNameLoc, out_title, title_cap)) {
                                try_read_loc(parent_info, kNodeInfoOffsetBaseNameLoc, out_title, title_cap);
                            }
                        }
                    }
                    if (out_desc && desc_cap > 1) {
                        if (!try_read_loc(ninfo, kNodeInfoOffsetDiscDescLoc, out_desc, desc_cap)) {
                            if (!try_read_loc(ninfo, kNodeInfoOffsetBaseDescLoc, out_desc, desc_cap) && parent_info) {
                                if (!try_read_loc(parent_info, kNodeInfoOffsetDiscDescLoc, out_desc, desc_cap)) {
                                    try_read_loc(parent_info, kNodeInfoOffsetBaseDescLoc, out_desc, desc_cap);
                                }
                            }
                        }
                    }
                }
            }
        }

        if (has_l10n && out_title && out_title[0] == '\0' && title_cap > 1) {
            InfoMgrView tex_mgr{};
            if (seh_get_info_mgr_view(syms.g_ui_map_tex_info_mgr, tex_mgr) && tex_id < tex_mgr.count) {
                uint32_t tkey = 0;
                const uint8_t* tname = nullptr;
                const uint8_t* tinfo = nullptr;
                if (seh_read_info_entry(tex_mgr, tex_id, tkey, tname, tinfo) && tinfo) {
                    const auto* loc = *reinterpret_cast<const uint8_t* const*>(tinfo + kUiMapTexInfoOffsetNameLoc);
                    if (loc) {
                        char tmp[160] = {};
                        size_t len = 0;
                        if (seh_read_loc_string(l10n, loc, tmp, sizeof(tmp), len) && len > 0 &&
                            std::strcmp(tmp, "???") != 0) {
                            std::snprintf(out_title, title_cap, "%s", tmp);
                        }
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool seh_scan_live_unknown_poi_icons(
    const ResolvedQuestSymbols& syms,
    void* wm_obj,
    LiveUnknownPoiCandidate* out_arr,
    size_t max_out,
    size_t& out_count,
    UnknownPoiScanDiag* out_diag = nullptr) noexcept {
    out_count = 0;
    if (out_diag) {
        *out_diag = UnknownPoiScanDiag{};
    }
    if (!wm_obj || !out_arr || max_out == 0 || !syms.can_reveal_unknown_merchants()) {
        return false;
    }
    __try {
        const auto* wm_mgr = reinterpret_cast<const uint8_t*>(wm_obj);
        auto check_icon = [&](const uint8_t* icon) noexcept {
            if (!icon || out_count >= max_out) return;
            const uint32_t npc_sched_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetNpcSchedIdx);
            if (npc_sched_idx != 0xFFFFFFFFu) {
                return;
            }
            if (icon[kUiMapIconOffsetIsDiscovered] != 0u) {
                return;
            }
            const uint16_t node_idx = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetNodeIdx);
            const uint16_t tex_id = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
            UiMapIconKey key{};
            key.lg_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x00);
            key.scene_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x04);
            key.type = icon[kUiMapIconOffsetKey + 0x08];
            const uint32_t uid = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetUid);

            // Never touch mod-placed Quest markers or Grey Abyss Nexus icons (whose addIcon param+0x48 is 0).
            if (key.scene_idx == kQuestMapIconSceneSentinel ||
                key.scene_idx == kModPinMapIconSceneSentinel ||
                tex_id == kTexAbyssRuinsDisabled || tex_id == kTexAbyssRuinsSkyDisabled) {
                return;
            }
            // Only restyle genuine undiscovered '?' icons (either a Node icon with is_discovered==0
            // or an icon whose current DefaultIcon background-image is actually the '?' texture).
            if (node_idx == 0xFFFFu) {
                char cur_img[256] = {};
                if (!seh_read_default_icon_bg_image_cstr(syms, const_cast<uint8_t*>(icon), cur_img, sizeof(cur_img)) ||
                    !is_unknown_question_image_path(cur_img)) {
                    return;
                }
            }

            const uint64_t stable_key = make_unknown_poi_stable_key(node_idx, key, uid);

            for (size_t k = 0; k < out_count; ++k) {
                if (out_arr[k].stable_key == stable_key) {
                    return;
                }
            }
            if (out_diag) {
                ++out_diag->non_npc_undiscovered;
                if (node_idx != 0xFFFFu) ++out_diag->node_hits;
                else if (icon[kWorldMapIconOffsetIsLevelGimmick] != 0u || key.type == kMapIconTypeLevelGimmick) ++out_diag->gimmick_hits;
                else ++out_diag->other_hits;
            }

            LiveUnknownPoiCandidate item{};
            item.icon_ptr = const_cast<uint8_t*>(icon);
            item.stable_key = stable_key;
            item.node_idx = node_idx;
            item.tex_id = tex_id;
            item.pos[0] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x00);
            item.pos[1] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x04);
            item.pos[2] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x08);
            seh_resolve_unknown_poi_metadata(
                syms, node_idx, tex_id, item.parent_node_idx,
                item.real_img_path, sizeof(item.real_img_path),
                item.tex_internal_name, sizeof(item.tex_internal_name),
                item.title_loc, sizeof(item.title_loc),
                item.desc_loc, sizeof(item.desc_loc));
            if (out_diag) {
                if (item.real_img_path[0] != '\0') ++out_diag->art_hits;
                if (out_diag->sample_tex == 0xFFFFu ||
                    (out_diag->sample_title[0] == '\0' && item.title_loc[0] != '\0')) {
                    out_diag->sample_node = node_idx;
                    out_diag->sample_tex = tex_id;
                    std::snprintf(out_diag->sample_title, sizeof(out_diag->sample_title), "%s", item.title_loc);
                    std::snprintf(out_diag->sample_tex_name, sizeof(out_diag->sample_tex_name), "%s", item.tex_internal_name);
                    std::snprintf(out_diag->sample_img_path, sizeof(out_diag->sample_img_path), "%s", item.real_img_path);
                }
            }
            out_arr[out_count++] = item;
        };

        const uint32_t actor_node_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetActorIconCount);
        const auto* const* actor_nodes = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetActorIconNodes);
        if (actor_nodes && actor_node_cnt <= 4096u) {
            for (uint32_t i = 0; i < actor_node_cnt; ++i) {
                const uint8_t* node = actor_nodes[i];
                if (!node) continue;
                const auto* const* icon_vec = *reinterpret_cast<const uint8_t* const* const*>(node + 0x08);
                const uint32_t icon_cnt = *reinterpret_cast<const uint32_t*>(node + 0x10);
                if (!icon_vec || icon_cnt == 0 || icon_cnt > 64u) continue;
                for (uint32_t j = 0; j < icon_cnt; ++j) check_icon(icon_vec[j]);
            }
        }
        const uint32_t static_grp_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetStaticIconCount);
        const auto* const* static_grps = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetStaticIconNodes);
        if (static_grps && static_grp_cnt <= 4096u) {
            for (uint32_t i = 0; i < static_grp_cnt; ++i) {
                const uint8_t* grp = static_grps[i];
                if (!grp) continue;
                const uint8_t* inner_map = grp + 0x08;
                const uint32_t entry_cnt = *reinterpret_cast<const uint32_t*>(inner_map + 0x04);
                const auto* const* entries = *reinterpret_cast<const uint8_t* const* const*>(inner_map + 0x18);
                if (!entries || entry_cnt == 0 || entry_cnt > 8192u) continue;
                for (uint32_t j = 0; j < entry_cnt; ++j) {
                    const uint8_t* entry = entries[j];
                    if (entry) check_icon(*reinterpret_cast<const uint8_t* const*>(entry + 0x18));
                }
            }
        }
        const uint8_t* aux_map = wm_mgr + 0x3D0u;
        const uint32_t aux_cnt = *reinterpret_cast<const uint32_t*>(aux_map + 0x04);
        const auto* const* aux_entries = *reinterpret_cast<const uint8_t* const* const*>(aux_map + 0x18);
        if (aux_entries && aux_cnt > 0 && aux_cnt <= 8192u) {
            for (uint32_t i = 0; i < aux_cnt; ++i) {
                const uint8_t* entry = aux_entries[i];
                if (entry) check_icon(*reinterpret_cast<const uint8_t* const*>(entry + 0x28));
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

bool seh_resolve_minimap_icon_template_name(
    const ResolvedQuestSymbols& syms,
    uint16_t tex_id,
    char* out_buf,
    size_t out_cap) noexcept {
    if (!out_buf || out_cap < 2) {
        return false;
    }
    out_buf[0] = '\0';
    InfoMgrView tex_mgr{};
    InfoMgrView str_tbl{};
    if (!seh_get_info_mgr_view(syms.g_ui_map_tex_info_mgr, tex_mgr) ||
        !seh_get_info_mgr_view(syms.g_ui_string_table, str_tbl) ||
        tex_id >= tex_mgr.count) {
        return false;
    }
    __try {
        uint32_t tkey = 0;
        const uint8_t* tname = nullptr;
        const uint8_t* tinfo = nullptr;
        if (!seh_read_info_entry(tex_mgr, tex_id, tkey, tname, tinfo) || !tinfo) {
            return false;
        }
        const uint16_t str_idx = *reinterpret_cast<const uint16_t*>(tinfo + 0x3A);
        if (str_idx == 0xFFFFu || str_idx >= str_tbl.count) {
            return false;
        }
        uint32_t skey = 0;
        const uint8_t* sname = nullptr;
        const uint8_t* sinfo = nullptr;
        if (!seh_read_info_entry(str_tbl, str_idx, skey, sname, sinfo) || !sinfo) {
            return false;
        }
        const auto* pa_str = *reinterpret_cast<const uint8_t* const*>(sinfo + 0x10);
        if (!pa_str) {
            return false;
        }
        size_t len = 0;
        return seh_read_pa_string(pa_str, out_buf, out_cap, len) && len > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
        return false;
    }
}

struct SeededMinimapIcon {
    UiMapIconKey key{};
    uint32_t uid = 0;
    uint16_t texture_id = 0xFFFFu;
    float pos[3] = {};
    char template_name[128] = {};
};

bool seh_seed_live_minimap_actor_icons(
    const ResolvedQuestSymbols& syms,
    void* mm_obj,
    SeededMinimapIcon* out_arr,
    size_t max_out,
    size_t& out_count) noexcept {
    out_count = 0;
    if (!mm_obj || !out_arr || max_out == 0) {
        return false;
    }
    __try {
        const auto* mm = reinterpret_cast<const uint8_t*>(mm_obj);
        auto append_icon = [&](const uint8_t* icon) noexcept {
            if (!icon || out_count >= max_out) {
                return;
            }
            const uint16_t tex_id = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
            if (!is_mirrorable_minimap_texture(tex_id)) {
                return;
            }
            SeededMinimapIcon item{};
            item.texture_id = tex_id;
            item.key.lg_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x00);
            item.key.scene_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x04);
            item.key.type = icon[kUiMapIconOffsetKey + 0x08];
            item.uid = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetUid);
            item.pos[0] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x00);
            item.pos[1] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x04);
            item.pos[2] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x08);
            for (size_t k = 0; k < out_count; ++k) {
                if (out_arr[k].texture_id == item.texture_id &&
                    out_arr[k].uid == item.uid &&
                    out_arr[k].key.lg_idx == item.key.lg_idx &&
                    out_arr[k].key.scene_idx == item.key.scene_idx &&
                    out_arr[k].key.type == item.key.type) {
                    return;
                }
            }
            if (!seh_resolve_minimap_icon_template_name(syms, tex_id, item.template_name, sizeof(item.template_name))) {
                return;
            }
            out_arr[out_count++] = item;
        };

        // 1. Live actor icons (uid != 0) stored in MiniMap +0x1BC/+0x1D0.
        const uint32_t actor_node_cnt = *reinterpret_cast<const uint32_t*>(mm + kUiMapRootOffsetActorIconCount);
        const auto* const* actor_nodes = *reinterpret_cast<const uint8_t* const* const*>(mm + kUiMapRootOffsetActorIconNodes);
        if (actor_nodes && actor_node_cnt > 4096u) {
            out_count = 0;
            return false;
        }
        if (actor_nodes && actor_node_cnt > 0) {
            for (uint32_t i = 0; i < actor_node_cnt && out_count < max_out; ++i) {
                const uint8_t* node = actor_nodes[i];
                if (!node) continue;
                const auto* const* icon_vec = *reinterpret_cast<const uint8_t* const* const*>(node + 0x08);
                const uint32_t icon_cnt = *reinterpret_cast<const uint32_t*>(node + 0x10);
                if (!icon_vec || icon_cnt == 0 || icon_cnt > 64u) continue;
                for (uint32_t j = 0; j < icon_cnt && out_count < max_out; ++j) {
                    append_icon(icon_vec[j]);
                }
            }
        }

        // 2. Live static/LevelGimmick icons (uid == 0, e.g., chests, puzzle gimmicks, knowledge boardpapers)
        // stored in MiniMap +0x15C/+0x170 -> inner map at node+0x08 (+0x04 count, +0x18 entries -> entry+0x18 icon*).
        const uint32_t static_grp_cnt = *reinterpret_cast<const uint32_t*>(mm + kUiMapRootOffsetStaticIconCount);
        const auto* const* static_grps = *reinterpret_cast<const uint8_t* const* const*>(mm + kUiMapRootOffsetStaticIconNodes);
        if (static_grps && static_grp_cnt > 4096u) {
            out_count = 0;
            return false;
        }
        if (static_grps && static_grp_cnt > 0) {
            for (uint32_t i = 0; i < static_grp_cnt && out_count < max_out; ++i) {
                const uint8_t* grp = static_grps[i];
                if (!grp) continue;
                const uint8_t* inner_map = grp + 0x08;
                const uint32_t entry_cnt = *reinterpret_cast<const uint32_t*>(inner_map + 0x04);
                const auto* const* entries = *reinterpret_cast<const uint8_t* const* const*>(inner_map + 0x18);
                if (entries && entry_cnt > 8192u) {
                    out_count = 0;
                    return false;
                }
                if (!entries || entry_cnt == 0) continue;
                for (uint32_t j = 0; j < entry_cnt && out_count < max_out; ++j) {
                    const uint8_t* entry = entries[j];
                    if (!entry) continue;
                    const uint8_t* icon = *reinterpret_cast<const uint8_t* const*>(entry + 0x18);
                    append_icon(icon);
                }
            }
        }

        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

struct LiveUiMapTarget {
    void* obj = nullptr;
    uintptr_t* vt = nullptr;
    FnUiMapFindIcon find_fn = nullptr;
    FnUiMapAddIcon add_fn = nullptr;
    FnUiMapRemoveIcon rem_fn = nullptr;
};

uintptr_t* seh_read_obj_vtable(void* obj) noexcept;
bool seh_enumerate_ui_map_roots(const ResolvedQuestSymbols& syms, void** out_roots, size_t max_roots, size_t& out_count) noexcept;
void seh_read_rtti_class_name(const ResolvedQuestSymbols& syms, uintptr_t col_va, char* out_buf, size_t buf_sz) noexcept;

// Read-only discovery of live WorldMap and MiniMap instances from g_ui_map_managers.
// Never mutates *(void**)world_map or *(void**)minimap so sibling map mods (DesertLink Live Map,
// Simple Cinematic Travel, Glint Spotter, Crimson Route) always see intact .rdata vtables.
bool seh_discover_live_ui_map_targets(const ResolvedQuestSymbols& syms,
    LiveUiMapTarget& out_wm, LiveUiMapTarget& out_mm) noexcept {
    out_wm = LiveUiMapTarget{};
    out_mm = LiveUiMapTarget{};
    void* live_roots[kMaxUiMapHooks]{};
    size_t live_root_count = 0;
    if (!seh_enumerate_ui_map_roots(syms, live_roots, kMaxUiMapHooks, live_root_count) || live_root_count == 0) {
        return false;
    }
    __try {
        static constexpr uint8_t kAddRcx3D0[7] = {0x48, 0x81, 0xC1, 0xD0, 0x03, 0x00, 0x00};
        for (size_t i = 0; i < live_root_count; ++i) {
            void* root = live_roots[i];
            if (!root) continue;
            auto* vt = *reinterpret_cast<uintptr_t**>(root);
            const uintptr_t vt_va = reinterpret_cast<uintptr_t>(vt);
            if (!vt || vt_va < sizeof(uintptr_t)) continue;
            const bool vt_in_exe =
                is_in_module(vt_va - sizeof(uintptr_t), syms.module_base, syms.image_size) &&
                is_in_module(vt_va + kUiMapMinVtableSlots * sizeof(uintptr_t) - 1, syms.module_base, syms.image_size);
            if (!vt_in_exe && !is_in_module(vt[-1], syms.module_base, syms.image_size)) {
                continue;
            }
            const uintptr_t fn_find = *reinterpret_cast<const volatile uintptr_t*>(vt + kUiMapVtableSlotFindIcon);
            const uintptr_t fn_add = *reinterpret_cast<const volatile uintptr_t*>(vt + kUiMapVtableSlotAddIcon);
            const uintptr_t fn_rem = *reinterpret_cast<const volatile uintptr_t*>(vt + kUiMapVtableSlotRemoveIcon);
            const auto is_valid_fn = [&](uintptr_t fn_va) noexcept -> bool {
                return is_in_range(fn_va, syms.code_base, syms.code_size) || is_executable_code_ptr(fn_va);
            };
            if (!is_valid_fn(fn_find) || !is_valid_fn(fn_add) || !is_valid_fn(fn_rem)) {
                continue;
            }
            // Prefer RTTI class identification so sibling hooks on slot 173 (findIcon) never
            // misclassify WorldMap as MiniMap; fall back to WorldMap::findIcon's prologue bytes.
            char rtti_name[96] = {};
            seh_read_rtti_class_name(syms, vt[-1], rtti_name, sizeof(rtti_name));
            bool is_wm = false;
            bool is_mm = false;
            if (std::strstr(rtti_name, "WorldMap") != nullptr) {
                is_wm = true;
            } else if (std::strstr(rtti_name, "MiniMap") != nullptr) {
                is_mm = true;
            } else if (is_in_range(fn_find, syms.code_base, syms.code_size) &&
                       fn_find + 0x30 <= syms.code_base + syms.code_size) {
                const auto* code_bytes = reinterpret_cast<const uint8_t*>(fn_find);
                for (size_t b = 0; b + sizeof(kAddRcx3D0) <= 0x30; ++b) {
                    if (std::memcmp(code_bytes + b, kAddRcx3D0, sizeof(kAddRcx3D0)) == 0) {
                        is_wm = true;
                        break;
                    }
                }
                if (!is_wm) {
                    is_mm = true;
                }
            }
            LiveUiMapTarget tgt{};
            tgt.obj = root;
            tgt.vt = vt;
            tgt.find_fn = reinterpret_cast<FnUiMapFindIcon>(fn_find);
            tgt.add_fn = reinterpret_cast<FnUiMapAddIcon>(fn_add);
            tgt.rem_fn = reinterpret_cast<FnUiMapRemoveIcon>(fn_rem);
            if (is_wm && !out_wm.obj) {
                out_wm = tgt;
            } else if (is_mm && !out_mm.obj) {
                out_mm = tgt;
            }
        }
        return out_wm.obj != nullptr || out_mm.obj != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_wm = LiveUiMapTarget{};
        out_mm = LiveUiMapTarget{};
        return false;
    }
}

bool ui_map_keys_equal(const UiMapIconKey& a, const UiMapIconKey& b) noexcept {
    return a.lg_idx == b.lg_idx && a.scene_idx == b.scene_idx && a.type == b.type;
}

void* seh_call_find_map_icon(FnUiMapFindIcon fn, void* ui_map, uint16_t tex_id,
    const UiMapIconKey* key, uint32_t uid_val) noexcept {
    if (!fn || !ui_map || !key) {
        return nullptr;
    }
    __try {
        return fn(ui_map, &tex_id, key, &uid_val);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool seh_call_add_map_icon(FnUiMapAddIcon fn, void* ui_map, uint16_t tex_id,
    const UiMapIconKey* key, uint32_t uid_val, void* a5, void* a6, void* a7,
    const char* template_name, uint8_t a9, void* a10, uint8_t a11) noexcept {
    if (!fn || !ui_map || !key || !template_name || template_name[0] == '\0' || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        fn(ui_map, &tex_id, key, &uid_val, a5, a6, a7, template_name, a9, a10, a11);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool try_add_mirrored_world_map_icon_with_fallback(
    FnUiMapFindIcon find_fn,
    FnUiMapAddIcon add_fn,
    void* wm_obj,
    uint16_t tex_id,
    const UiMapIconKey* key,
    uint32_t uid_val,
    void* a5,
    void* a6,
    void* a7,
    const char* native_template_name,
    uint8_t a9,
    uint8_t a11,
    bool& out_used_fallback) noexcept {
    out_used_fallback = false;
    if (native_template_name && native_template_name[0] != '\0') {
        UiMapAddParamList native_params{};
        if (seh_call_add_map_icon(
                add_fn, wm_obj, tex_id, key, uid_val, a5, a6, a7, native_template_name, a9, &native_params, a11) &&
            seh_verify_and_enable_mirrored_world_map_icon(find_fn, wm_obj, tex_id, key, uid_val)) {
            return true;
        }
    }
    const char* fallback_tpl = world_map_fallback_template_for_minimap_texture(tex_id);
    if (fallback_tpl && fallback_tpl[0] != '\0' &&
        (!native_template_name || std::strcmp(native_template_name, fallback_tpl) != 0)) {
        UiMapAddParamList fallback_params{};
        if (seh_call_add_map_icon(
                add_fn, wm_obj, tex_id, key, uid_val, a5, a6, a7, fallback_tpl, a9, &fallback_params, a11) &&
            seh_verify_and_enable_mirrored_world_map_icon(find_fn, wm_obj, tex_id, key, uid_val)) {
            out_used_fallback = true;
            return true;
        }
    }
    return false;
}

bool seh_call_remove_map_icon_ex(FnUiMapRemoveIcon fn, void* ui_map, uint16_t tex_id,
    const UiMapIconKey* key, uint32_t uid_val) noexcept {
    if (!fn || !ui_map || !key || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        fn(ui_map, tex_id, key, uid_val);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_update_world_map_icon_pos(FnUiMapFindIcon find_fn, void* ui_map, uint16_t tex_id,
    const UiMapIconKey* key, uint32_t uid_val, float x, float y, float z) noexcept {
    if (!find_fn || !ui_map || !key) {
        return false;
    }
    __try {
        void* icon_ptr = find_fn(ui_map, &tex_id, key, &uid_val);
        if (!icon_ptr) {
            return false;
        }
        auto* icon = reinterpret_cast<uint8_t*>(icon_ptr);
        const uint16_t tx = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
        if (tx != tex_id) {
            return false;
        }
        *reinterpret_cast<float*>(icon + kUiMapIconOffsetPos + 0x00) = x;
        *reinterpret_cast<float*>(icon + kUiMapIconOffsetPos + 0x04) = y;
        *reinterpret_cast<float*>(icon + kUiMapIconOffsetPos + 0x08) = z;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_world_map_hover_state(void* world_map, bool& out_is_open, void*& out_hovered,
    uint16_t& out_tex_id, UiMapIconKey& out_key, uint32_t& out_uid, float out_pos[3],
    uint8_t& out_tooltip_mode, uint32_t& out_npc_sched_idx, uint16_t& out_node_idx,
    uint8_t& out_is_discovered, float& out_cursor_wx, float& out_cursor_wz, float& out_zoom_scale) noexcept {
    out_is_open = false;
    out_hovered = nullptr;
    out_tex_id = 0xFFFFu;
    out_key = UiMapIconKey{};
    out_uid = 0u;
    out_pos[0] = out_pos[1] = out_pos[2] = 0.0f;
    out_tooltip_mode = kWorldMapTooltipModeCleared;
    out_npc_sched_idx = 0xFFFFFFFFu;
    out_node_idx = 0xFFFFu;
    out_is_discovered = 1u;
    out_cursor_wx = 0.0f;
    out_cursor_wz = 0.0f;
    out_zoom_scale = 1.0f;
    if (!world_map) {
        return false;
    }
    __try {
        const auto* wm = reinterpret_cast<const uint8_t*>(world_map);
        out_is_open = (wm[kWorldMapOffsetIsOpen] != 0u);
        if (!out_is_open) {
            return true;
        }
        out_tooltip_mode = wm[kWorldMapOffsetTooltipMode];
        out_cursor_wx = *reinterpret_cast<const float*>(wm + kWorldMapOffsetCursorWorldX);
        out_cursor_wz = *reinterpret_cast<const float*>(wm + kWorldMapOffsetCursorWorldZ);
        out_zoom_scale = *reinterpret_cast<const float*>(wm + kWorldMapOffsetZoomScale);
        void* hovered = *reinterpret_cast<void* const*>(wm + kWorldMapOffsetHoveredIcon);
        out_hovered = hovered;
        if (!hovered) {
            return true;
        }
        const auto* icon = reinterpret_cast<const uint8_t*>(hovered);
        out_tex_id = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
        out_key.lg_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x00);
        out_key.scene_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x04);
        out_key.type = icon[kUiMapIconOffsetKey + 0x08];
        out_uid = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetUid);
        out_npc_sched_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetNpcSchedIdx);
        out_node_idx = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetNodeIdx);
        out_is_discovered = icon[kUiMapIconOffsetIsDiscovered];
        out_pos[0] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x00);
        out_pos[1] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x04);
        out_pos[2] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x08);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_is_open = false;
        out_hovered = nullptr;
        out_tooltip_mode = kWorldMapTooltipModeCleared;
        out_npc_sched_idx = 0xFFFFFFFFu;
        out_node_idx = 0xFFFFu;
        out_is_discovered = 1u;
        out_cursor_wx = 0.0f;
        out_cursor_wz = 0.0f;
        out_zoom_scale = 1.0f;
        return false;
    }
}

bool seh_center_world_map_camera(const ResolvedQuestSymbols& syms, void* world_map, const float pos_xyz[3]) noexcept {
    if (!world_map || !pos_xyz || syms.fn_wm_focus_world_pos == 0 || !has_valid_engine_tls()) {
        return false;
    }
    if (!is_coord_nonzero(pos_xyz[0], pos_xyz[1], pos_xyz[2])) {
        return false;
    }
    __try {
        auto fn_focus = reinterpret_cast<FnWorldMapFocusWorldPos>(syms.fn_wm_focus_world_pos);
        fn_focus(world_map, pos_xyz, 0u, nullptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_show_world_map_custom_tooltip(const ResolvedQuestSymbols& syms, void* world_map,
    const char* title_utf8, const char* desc_utf8, bool text_only_refresh = false) noexcept {
    if (!world_map || !title_utf8 || !desc_utf8 || !syms.can_show_world_map_tooltips() || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* wm = reinterpret_cast<uint8_t*>(world_map);
        auto* tt = *reinterpret_cast<uint8_t**>(wm + kWorldMapOffsetCharTooltip);
        if (!tt) {
            return false;
        }
        void* title_elem = *reinterpret_cast<void**>(tt + kCharTooltipOffsetTitleElem);
        void* desc_elem = *reinterpret_cast<void**>(tt + kCharTooltipOffsetDescElem);
        if (!title_elem || !desc_elem) {
            return false;
        }
        // Prevent any pending CharacterTooltip::onRefresh from overwriting our custom text.
        tt[kCharTooltipOffsetDirty] = 0u;
        *reinterpret_cast<uint16_t*>(tt + kCharTooltipOffsetNameId) = 0xFFFFu;
        *reinterpret_cast<uint16_t*>(tt + kCharTooltipOffsetGimmickId) = 0xFFFFu;
        tt[kCharTooltipOffsetExtraFlag] = 0u;

        if (!text_only_refresh) {
            // Transition CharacterTooltip into its visible state and position it ONCE on hover enter,
            // matching Pearl Abyss's exact call sequence at 0x14101072F -> 0x14101073E -> 0x141010748.
            if (syms.fn_ui_control_show) {
                auto fn_show = reinterpret_cast<FnUiControlShow>(syms.fn_ui_control_show);
                fn_show(tt);
            }
            auto fn_pos_show = reinterpret_cast<FnWorldMapPositionShowTooltip>(syms.fn_wm_position_show_tooltip);
            auto fn_set_mode = reinterpret_cast<FnWorldMapSetTooltipMode>(syms.fn_wm_set_tooltip_mode);
            fn_pos_show(world_map, tt);
            fn_set_mode(world_map, kWorldMapTooltipModeChar);
        }

        // Write title/description AFTER fn_ui_control_show so UIControl::open never wipes our custom text.
        UiRichTextParserCfg parser_cfg{};
        auto fn_set_text = reinterpret_cast<FnUiSetRichText>(syms.fn_ui_set_rich_text);
        fn_set_text(&parser_cfg, title_utf8, title_elem, 0u, 0u, 0u, 0.0f);
        fn_set_text(&parser_cfg, desc_utf8, desc_elem, 0u, 0u, 0u, 0.0f);

        void* desc_style = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(desc_elem) + 0x20);
        if (desc_style) {
            auto fn_remove_cls = reinterpret_cast<FnUiRemoveClass>(syms.fn_ui_remove_class);
            fn_remove_cls(desc_style, syms.g_ui_hide_class_hash);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void seh_hide_world_map_custom_tooltip(const ResolvedQuestSymbols& syms, void* world_map) noexcept {
    if (!world_map || !has_valid_engine_tls()) {
        return;
    }
    __try {
        // Call fn_wm_set_tooltip_mode(0x0A) BEFORE hide_all so the engine sees the previous mode (4)
        // and closes CharacterTooltip (WorldMap+0x5F0) cleanly without leaving a blank '?' panel.
        if (syms.fn_wm_set_tooltip_mode) {
            auto fn_set_mode = reinterpret_cast<FnWorldMapSetTooltipMode>(syms.fn_wm_set_tooltip_mode);
            fn_set_mode(world_map, kWorldMapTooltipModeCleared);
        }
        if (syms.fn_wm_hide_all_tooltips) {
            auto fn_hide_all = reinterpret_cast<FnWorldMapHideAllTooltips>(syms.fn_wm_hide_all_tooltips);
            fn_hide_all(world_map);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Collects currently live (npc_sched_idx -> WorldMapIcon*) pairs from WorldMap's 3 icon containers
// so cleanup and restore paths never dereference stale or freed cached icon pointers.
bool seh_collect_live_npc_world_map_icons(
    void* wm_obj,
    std::unordered_map<uint32_t, void*>& out_live_by_npc) noexcept {
    out_live_by_npc.clear();
    if (!wm_obj) {
        return false;
    }
    __try {
        const auto* wm_mgr = reinterpret_cast<const uint8_t*>(wm_obj);
        auto record_icon = [&](const uint8_t* icon) noexcept {
            if (!icon) return;
            const uint32_t npc_sched_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetNpcSchedIdx);
            if (npc_sched_idx != 0xFFFFFFFFu) {
                out_live_by_npc[npc_sched_idx] = const_cast<uint8_t*>(icon);
            }
        };

        const uint32_t actor_node_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetActorIconCount);
        const auto* const* actor_nodes = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetActorIconNodes);
        if (actor_nodes && actor_node_cnt <= 4096u) {
            for (uint32_t i = 0; i < actor_node_cnt; ++i) {
                const uint8_t* node = actor_nodes[i];
                if (!node) continue;
                const auto* const* icon_vec = *reinterpret_cast<const uint8_t* const* const*>(node + 0x08);
                const uint32_t icon_cnt = *reinterpret_cast<const uint32_t*>(node + 0x10);
                if (!icon_vec || icon_cnt == 0 || icon_cnt > 64u) continue;
                for (uint32_t j = 0; j < icon_cnt; ++j) {
                    record_icon(icon_vec[j]);
                }
            }
        }

        const uint32_t static_grp_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetStaticIconCount);
        const auto* const* static_grps = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetStaticIconNodes);
        if (static_grps && static_grp_cnt <= 4096u) {
            for (uint32_t i = 0; i < static_grp_cnt; ++i) {
                const uint8_t* grp = static_grps[i];
                if (!grp) continue;
                const uint8_t* inner_map = grp + 0x08;
                const uint32_t entry_cnt = *reinterpret_cast<const uint32_t*>(inner_map + 0x04);
                const auto* const* entries = *reinterpret_cast<const uint8_t* const* const*>(inner_map + 0x18);
                if (!entries || entry_cnt == 0 || entry_cnt > 8192u) continue;
                for (uint32_t j = 0; j < entry_cnt; ++j) {
                    const uint8_t* entry = entries[j];
                    if (!entry) continue;
                    record_icon(*reinterpret_cast<const uint8_t* const*>(entry + 0x18));
                }
            }
        }

        const uint8_t* aux_map = wm_mgr + 0x3D0u;
        const uint32_t aux_cnt = *reinterpret_cast<const uint32_t*>(aux_map + 0x04);
        const auto* const* aux_entries = *reinterpret_cast<const uint8_t* const* const*>(aux_map + 0x18);
        if (aux_entries && aux_cnt > 0 && aux_cnt <= 8192u) {
            for (uint32_t i = 0; i < aux_cnt; ++i) {
                const uint8_t* entry = aux_entries[i];
                if (!entry) continue;
                record_icon(*reinterpret_cast<const uint8_t* const*>(entry + 0x28));
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_live_by_npc.clear();
        return false;
    }
}

// Replaces the vanilla '???' title (+0x130) and body description (+0x160) directly inside WorldMap's
// native left-hand NPC detail panel (WorldMap+0x5E8, mode 3) when hovering an undiscovered merchant,
// keeping the panel smoothly open without fighting WorldMap's tooltip mode.
bool seh_update_world_map_npc_tooltip_panel(
    const ResolvedQuestSymbols& syms,
    void* world_map,
    uint32_t expected_npc_sched_idx,
    const char* title_utf8,
    const char* desc_utf8) noexcept {
    if (!world_map || !title_utf8 || !desc_utf8 || !syms.fn_ui_set_rich_text || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* wm = reinterpret_cast<uint8_t*>(world_map);
        if (wm[kWorldMapOffsetTooltipMode] != kWorldMapTooltipModeNpc) {
            return false;
        }
        auto* npc_tt = *reinterpret_cast<uint8_t**>(wm + kWorldMapOffsetNpcTooltip);
        if (!npc_tt) {
            return false;
        }
        const uint32_t shown_npc = *reinterpret_cast<const uint32_t*>(npc_tt + kNpcTooltipOffsetNpcSchedIdx);
        if (shown_npc != expected_npc_sched_idx) {
            return false;
        }
        void* title_elem = *reinterpret_cast<void**>(npc_tt + kNpcTooltipOffsetTitleElem);
        void* desc_elem = *reinterpret_cast<void**>(npc_tt + kNpcTooltipOffsetDescElem);
        if (!title_elem && !desc_elem) {
            return false;
        }
        UiRichTextParserCfg parser_cfg{};
        auto fn_set_text = reinterpret_cast<FnUiSetRichText>(syms.fn_ui_set_rich_text);
        if (title_elem) {
            fn_set_text(&parser_cfg, title_utf8, title_elem, 0u, 0u, 0u, 0.0f);
        }
        if (desc_elem) {
            fn_set_text(&parser_cfg, desc_utf8, desc_elem, 0u, 0u, 0u, 0.0f);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Collects currently live non-NPC (stable_key -> WorldMapIcon*) pairs from WorldMap's 3 icon containers
// so non-merchant '?' discovery cleanup and disable restore never dereference stale pointers.
bool seh_collect_live_non_npc_world_map_icons(
    void* wm_obj,
    std::unordered_map<uint64_t, void*>& out_live_by_key) noexcept {
    out_live_by_key.clear();
    if (!wm_obj) {
        return false;
    }
    __try {
        const auto* wm_mgr = reinterpret_cast<const uint8_t*>(wm_obj);
        auto record_icon = [&](const uint8_t* icon) noexcept {
            if (!icon) return;
            const uint32_t npc_sched_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetNpcSchedIdx);
            if (npc_sched_idx != 0xFFFFFFFFu) return;
            const uint16_t node_idx = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetNodeIdx);
            UiMapIconKey key{};
            key.lg_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x00);
            key.scene_idx = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetKey + 0x04);
            key.type = icon[kUiMapIconOffsetKey + 0x08];
            const uint32_t uid = *reinterpret_cast<const uint32_t*>(icon + kUiMapIconOffsetUid);
            out_live_by_key[make_unknown_poi_stable_key(node_idx, key, uid)] = const_cast<uint8_t*>(icon);
        };

        const uint32_t actor_node_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetActorIconCount);
        const auto* const* actor_nodes = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetActorIconNodes);
        if (actor_nodes && actor_node_cnt <= 4096u) {
            for (uint32_t i = 0; i < actor_node_cnt; ++i) {
                const uint8_t* node = actor_nodes[i];
                if (!node) continue;
                const auto* const* icon_vec = *reinterpret_cast<const uint8_t* const* const*>(node + 0x08);
                const uint32_t icon_cnt = *reinterpret_cast<const uint32_t*>(node + 0x10);
                if (!icon_vec || icon_cnt == 0 || icon_cnt > 64u) continue;
                for (uint32_t j = 0; j < icon_cnt; ++j) record_icon(icon_vec[j]);
            }
        }
        const uint32_t static_grp_cnt = *reinterpret_cast<const uint32_t*>(wm_mgr + kUiMapRootOffsetStaticIconCount);
        const auto* const* static_grps = *reinterpret_cast<const uint8_t* const* const*>(wm_mgr + kUiMapRootOffsetStaticIconNodes);
        if (static_grps && static_grp_cnt <= 4096u) {
            for (uint32_t i = 0; i < static_grp_cnt; ++i) {
                const uint8_t* grp = static_grps[i];
                if (!grp) continue;
                const uint8_t* inner_map = grp + 0x08;
                const uint32_t entry_cnt = *reinterpret_cast<const uint32_t*>(inner_map + 0x04);
                const auto* const* entries = *reinterpret_cast<const uint8_t* const* const*>(inner_map + 0x18);
                if (!entries || entry_cnt == 0 || entry_cnt > 8192u) continue;
                for (uint32_t j = 0; j < entry_cnt; ++j) {
                    const uint8_t* entry = entries[j];
                    if (entry) record_icon(*reinterpret_cast<const uint8_t* const*>(entry + 0x18));
                }
            }
        }
        const uint8_t* aux_map = wm_mgr + 0x3D0u;
        const uint32_t aux_cnt = *reinterpret_cast<const uint32_t*>(aux_map + 0x04);
        const auto* const* aux_entries = *reinterpret_cast<const uint8_t* const* const*>(aux_map + 0x18);
        if (aux_entries && aux_cnt > 0 && aux_cnt <= 8192u) {
            for (uint32_t i = 0; i < aux_cnt; ++i) {
                const uint8_t* entry = aux_entries[i];
                if (entry) record_icon(*reinterpret_cast<const uint8_t* const*>(entry + 0x28));
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_live_by_key.clear();
        return false;
    }
}

// Replaces the vanilla '???' title (+0x130) and body description (+0x160) directly inside WorldMap's
// native left-hand Node detail panel (WorldMap+0x5E8, mode 2, +0xD4 node_idx).
bool seh_update_world_map_node_tooltip_panel(
    const ResolvedQuestSymbols& syms,
    void* world_map,
    uint16_t expected_node_idx,
    uint16_t expected_parent_node_idx,
    const char* title_utf8,
    const char* desc_utf8) noexcept {
    if (!world_map || !title_utf8 || !desc_utf8 || !syms.fn_ui_set_rich_text || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto* wm = reinterpret_cast<uint8_t*>(world_map);
        if (wm[kWorldMapOffsetTooltipMode] != kWorldMapTooltipModeNode) {
            return false;
        }
        auto* node_tt = *reinterpret_cast<uint8_t**>(wm + kWorldMapOffsetNpcTooltip);
        if (!node_tt) {
            return false;
        }
        const uint16_t shown_node = *reinterpret_cast<const uint16_t*>(node_tt + kNpcTooltipOffsetNodeIdx);
        if (shown_node != expected_node_idx &&
            (expected_parent_node_idx == 0xFFFFu || shown_node != expected_parent_node_idx)) {
            return false;
        }
        void* title_elem = *reinterpret_cast<void**>(node_tt + kNpcTooltipOffsetTitleElem);
        void* desc_elem = *reinterpret_cast<void**>(node_tt + kNpcTooltipOffsetDescElem);
        if (!title_elem && !desc_elem) {
            return false;
        }
        UiRichTextParserCfg parser_cfg{};
        auto fn_set_text = reinterpret_cast<FnUiSetRichText>(syms.fn_ui_set_rich_text);
        if (title_elem) {
            fn_set_text(&parser_cfg, title_utf8, title_elem, 0u, 0u, 0u, 0.0f);
        }
        if (desc_elem) {
            fn_set_text(&parser_cfg, desc_utf8, desc_elem, 0u, 0u, 0u, 0.0f);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

#pragma warning(push)
#pragma warning(disable : 4324)
struct MirrorPosSyncTarget {
    UiMapIconKey key{};
    uint32_t uid = 0;
    uint32_t actor_key = 0;
    uint16_t tex_id = 0xFFFFu;
    bool found = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
#pragma warning(pop)

void batch_resolve_live_actor_positions(
    const ResolvedQuestSymbols& syms,
    MirrorPosSyncTarget* targets,
    size_t target_count) noexcept;

void resolve_mirrored_icon_tooltip(
    const ResolvedQuestSymbols& syms,
    uint16_t tex_id,
    uint32_t uid,
    uint32_t key_lg_idx,
    float icon_x,
    float icon_y,
    float icon_z,
    UiLanguage lang,
    std::string& out_title,
    std::string& out_desc);

void clear_ui_tooltip_cache_on_ui_thread() noexcept {
    g_last_hovered_mirrored_icon = nullptr;
    g_last_hovered_mirrored_tex = 0xFFFFu;
    g_last_hovered_mirrored_key = UiMapIconKey{};
    g_last_hovered_mirrored_uid = 0u;
    g_custom_tooltip_active = false;
    g_last_npc_tooltip_apply_count = 0;
    g_last_poi_tooltip_apply_count = 0;
}

struct UiFrameTickGuard {
    bool entered = false;
    UiFrameTickGuard() noexcept {
        if (!g_in_ui_frame_map_tick) {
            g_in_ui_frame_map_tick = true;
            entered = true;
        }
    }
    ~UiFrameTickGuard() noexcept {
        if (entered) {
            g_in_ui_frame_map_tick = false;
        }
    }
};

// UI-thread-only cached WorldMap / MiniMap targets and throttle timestamps so normal gameplay
// frames do zero hash-table scans, zero RTTI reads, zero VirtualQuery calls, and zero mutex locks.
LiveUiMapTarget g_cached_wm_target{};
LiveUiMapTarget g_cached_mm_target{};
uint64_t g_last_ui_target_discover_ms = 0;
uint64_t g_last_ui_vtable_sync_ms = 0;

// Runs exclusively on the UI thread inside our non-map UIGamePlayControlRoot::update hook,
// immediately after WorldMap::update and MiniMap::update, while leaving *(void**)world_map
// and *(void**)minimap permanently untouched at CrimsonDesert.exe .rdata.
void run_ui_thread_map_tick(uint64_t now_ms) {
    UiFrameTickGuard guard;
    if (!guard.entered || g_server_shutdown.load(std::memory_order_acquire)) {
        return;
    }

    const bool need_rediscover =
        !g_cached_wm_target.obj ||
        g_reload_cleanup_requested.load(std::memory_order_acquire) ||
        now_ms < g_last_ui_target_discover_ms ||
        (now_ms - g_last_ui_target_discover_ms) >= 1000u;
    if (need_rediscover) {
        g_last_ui_target_discover_ms = now_ms;
        LiveUiMapTarget wm_fresh{};
        LiveUiMapTarget mm_fresh{};
        if (seh_discover_live_ui_map_targets(g_server_syms, wm_fresh, mm_fresh)) {
            g_cached_wm_target = wm_fresh;
            g_cached_mm_target = mm_fresh;
        } else {
            g_cached_wm_target = LiveUiMapTarget{};
            g_cached_mm_target = LiveUiMapTarget{};
        }
    }
    const LiveUiMapTarget& wm = g_cached_wm_target;
    const LiveUiMapTarget& mm = g_cached_mm_target;
    if (!wm.obj) {
        return;
    }

    if (wm.obj != g_last_wm_root_seen) {
        g_last_wm_root_seen = wm.obj;
        clear_pending_tp_locks();
        for (size_t i = 0; i < kMaxTrackedTeleporterPads; ++i) {
            g_wm_tp_drawn_states[i].store(kTpDrawnStateUnknown, std::memory_order_release);
        }
        g_drawn_quest_map_markers.clear();
        g_restyled_unknown_merchants.clear();
        g_restyled_unknown_pois.clear();
        g_merchant_icon_atlas = MerchantCategoryIconAtlas{};
        g_tp_sync_requested.store(true, std::memory_order_release);
        g_merchant_sync_requested.store(true, std::memory_order_release);
        g_mirror_sync_requested.store(true, std::memory_order_release);
        g_quest_map_sync_requested.store(true, std::memory_order_release);
        clear_ui_tooltip_cache_on_ui_thread();
    }
    if (mm.obj != g_last_mm_root_seen) {
        g_last_mm_root_seen = mm.obj;
        for (size_t i = 0; i < kMaxTrackedTeleporterPads; ++i) {
            g_mm_tp_drawn_states[i].store(kTpDrawnStateUnknown, std::memory_order_release);
        }
        g_tp_sync_requested.store(true, std::memory_order_release);
    }

    if (g_tooltip_reset_requested.exchange(false, std::memory_order_acq_rel)) {
        const bool was_active = g_custom_tooltip_active;
        clear_ui_tooltip_cache_on_ui_thread();
        if (was_active) {
            seh_hide_world_map_custom_tooltip(g_server_syms, wm.obj);
        }
    }

    const bool world_ready = g_world_ready_atomic.load(std::memory_order_acquire);

    // Handle reload cleanup cleanly on the UI thread once the world is ready again.
    if (world_ready && g_reload_cleanup_requested.exchange(false, std::memory_order_acq_rel)) {
        std::vector<MirroredMinimapIcon> to_remove;
        {
            std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
            to_remove.swap(g_mirrored_icons);
        }
        {
            std::lock_guard<std::mutex> lock(g_quest_map_mutex);
            g_desired_quest_map_markers.clear();
        }
        if (wm.rem_fn) {
            for (const auto& e : to_remove) {
                if (e.mirrored_on_wm) {
                    seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, e.texture_id, &e.key, e.uid);
                }
            }
            for (const auto& kv : g_drawn_quest_map_markers) {
                seh_call_remove_map_icon_ex(
                    wm.rem_fn, wm.obj, kv.second.texture_id, &kv.second.key, kv.second.uid);
            }
        }
        g_drawn_quest_map_markers.clear();
        g_restyled_unknown_merchants.clear();
        g_restyled_unknown_pois.clear();
    }

    // 1. Drain deferred fast-travel locks on asynchronously materialized Grey Abyss Nexus icons.
    // Fails closed by removing any unenabled icon whose isTeleportable=0 lock fails or times out.
    if (world_ready && g_has_pending_tp_locks.load(std::memory_order_acquire)) {
        std::vector<PendingTpLock> pending_locks;
        {
            std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
            if (!g_pending_tp_locks.empty()) {
                pending_locks.swap(g_pending_tp_locks);
            }
            g_has_pending_tp_locks.store(false, std::memory_order_release);
        }
        if (!pending_locks.empty()) {
            std::vector<PendingTpLock> still_pending;
            for (const auto& item : pending_locks) {
                if (item.remove_on_materialize) {
                    if (wm.find_fn &&
                        seh_call_find_map_icon(wm.find_fn, wm.obj, item.texture_id, &item.key, item.uid) != nullptr) {
                        if (wm.rem_fn) {
                            seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, item.texture_id, &item.key, item.uid);
                        }
                    } else if (now_ms >= item.queued_ms &&
                               (now_ms - item.queued_ms) < kPendingTpLockTimeoutMs) {
                        still_pending.push_back(item);
                    } else if (wm.rem_fn) {
                        seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, item.texture_id, &item.key, item.uid);
                    }
                    continue;
                }
                ClearTeleportableDiag diag{};
                if (wm.find_fn &&
                    seh_clear_world_map_icon_teleportable(wm.find_fn, wm.obj, item.texture_id, &item.key, item.uid, &diag)) {
                    if (item.row_idx < kMaxTrackedTeleporterPads) {
                        g_wm_tp_drawn_states[item.row_idx].store(kTpDrawnStateDisabled, std::memory_order_release);
                    }
                    const uint32_t n = g_async_tp_locks_succeeded.fetch_add(1u, std::memory_order_relaxed) + 1u;
                    g_non_teleportable_icons_locked.fetch_add(1u, std::memory_order_relaxed);
                    if (n == 1u) {
                        nax::Logger::instance().info(
                            "Locked asynchronously materialized unenabled WorldMap Abyss Nexus icon (lg=%u scene=%u tex=0x%04X isTeleportable=0).",
                            item.key.lg_idx, item.key.scene_idx, static_cast<unsigned>(item.texture_id));
                    }
                } else if (std::strcmp(diag.reason, "find_null") == 0 &&
                           now_ms >= item.queued_ms &&
                           (now_ms - item.queued_ms) < kPendingTpLockTimeoutMs) {
                    still_pending.push_back(item);
                } else {
                    if (wm.rem_fn) {
                        seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, item.texture_id, &item.key, item.uid);
                    }
                    if (item.row_idx < kMaxTrackedTeleporterPads) {
                        g_wm_tp_drawn_states[item.row_idx].store(kTpDrawnStateFailed, std::memory_order_release);
                    }
                    const uint32_t fails = g_fast_travel_lock_fail_count.fetch_add(1u, std::memory_order_relaxed) + 1u;
                    if (fails <= 3u || (fails & 63u) == 0u) {
                        nax::Logger::instance().warn(
                            "Failed closed on deferred WorldMap Abyss Nexus icon (lg=%u scene=%u tex=0x%04X fails=%u reason=%s): removed to prevent fast travel.",
                            item.key.lg_idx, item.key.scene_idx, static_cast<unsigned>(item.texture_id), fails, diag.reason);
                    }
                }
            }
            if (!still_pending.empty()) {
                for (const auto& it : still_pending) {
                    if (!enqueue_pending_tp_lock_dedup(it)) {
                        if (wm.rem_fn) {
                            seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, it.texture_id, &it.key, it.uid);
                        }
                        if (!it.remove_on_materialize && it.row_idx < kMaxTrackedTeleporterPads) {
                            g_wm_tp_drawn_states[it.row_idx].store(kTpDrawnStateFailed, std::memory_order_release);
                        }
                        g_fast_travel_lock_fail_count.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            }
        }
    }

    // Read World Map open/hover state (needed for immediate reconciliation on map open and tooltips).
    bool is_open = false;
    void* hovered = nullptr;
    uint16_t hov_tex = 0xFFFFu;
    UiMapIconKey hov_key{};
    uint32_t hov_uid = 0u;
    float hov_pos[3] = {};
    uint8_t hov_tooltip_mode = kWorldMapTooltipModeCleared;
    uint32_t hov_npc_sched_idx = 0xFFFFFFFFu;
    uint16_t hov_node_idx = 0xFFFFu;
    uint8_t hov_is_discovered = 1u;
    float hov_cursor_wx = 0.0f;
    float hov_cursor_wz = 0.0f;
    float hov_zoom_scale = 1.0f;
    const bool hover_ok = seh_read_world_map_hover_state(
        wm.obj, is_open, hovered, hov_tex, hov_key, hov_uid, hov_pos,
        hov_tooltip_mode, hov_npc_sched_idx, hov_node_idx, hov_is_discovered,
        hov_cursor_wx, hov_cursor_wz, hov_zoom_scale);
    const bool wm_open = hover_ok && is_open;
    const bool just_opened = wm_open && !g_world_map_was_open;
    g_world_map_was_open = wm_open;
    g_world_map_is_open_atomic.store(world_ready && wm_open, std::memory_order_release);
    if (!wm_open || !world_ready) {
        clear_ui_tooltip_cache_on_ui_thread();
        std::unique_lock<std::mutex> lk(g_wm_center_mutex, std::try_to_lock);
        if (lk.owns_lock()) {
            g_wm_center_pending = false;
        }
    } else if (g_server_syms.fn_wm_focus_world_pos != 0) {
        bool do_center = false;
        float target_pos[3] = {};
        {
            std::unique_lock<std::mutex> lk(g_wm_center_mutex, std::try_to_lock);
            if (lk.owns_lock() && g_wm_center_pending) {
                target_pos[0] = g_wm_center_pos[0];
                target_pos[1] = g_wm_center_pos[1];
                target_pos[2] = g_wm_center_pos[2];
                g_wm_center_pending = false;
                do_center = true;
            }
        }
        if (do_center) {
            seh_center_world_map_camera(g_server_syms, wm.obj, target_pos);
        }
    }

    // 2. Reconcile Grey/Disabled Abyss Nexus teleporter icons directly on WorldMap & MiniMap.
    // LevelGimmickSceneObjectInfo+0x0B remains untouched (vanilla=1), so the engine natively
    // renders only unlocked pads in Blue and unenabled pads can never spawn as fast-travelable Blue.
    if (world_ready &&
        (just_opened || g_tp_sync_requested.exchange(false, std::memory_order_acq_rel) ||
         (now_ms >= g_last_tp_reconcile_ms && (now_ms - g_last_tp_reconcile_ms) >= 1500u))) {
        g_last_tp_reconcile_ms = now_ms;
        const TpKnLookupTable* tbl = g_tp_kn_table_ptr.load(std::memory_order_acquire);
        if (tbl && !tbl->rows.empty()) {
            RawPlayerState ps{};
            const uint8_t* kn_arr = nullptr;
            uint32_t kn_cnt = 0;
            if (seh_read_player_state(g_server_syms, ps) && ps.ready && ps.self_comps &&
                seh_read_knowledge_learned_array(ps.self_comps, kn_arr, kn_cnt)) {
                const bool reveal_tp = g_reveal_teleporters_atomic.load(std::memory_order_acquire);
                char field_tpl[128] = {};
                char sky_tpl[128] = {};
                if (!seh_resolve_minimap_icon_template_name(g_server_syms, kTexAbyssRuinsDisabled, field_tpl, sizeof(field_tpl))) {
                    std::snprintf(field_tpl, sizeof(field_tpl), "MapIcon_Abyss_Ruins_Disabled");
                }
                if (!seh_resolve_minimap_icon_template_name(g_server_syms, kTexAbyssRuinsSkyDisabled, sky_tpl, sizeof(sky_tpl))) {
                    std::snprintf(sky_tpl, sizeof(sky_tpl), "%s", field_tpl);
                }
                float scale_zero = 0.0f;
                float extra_zero[4] = {};
                const size_t row_count = std::min<size_t>(tbl->rows.size(), kMaxTrackedTeleporterPads);
                uint32_t wm_added = 0;
                uint32_t wm_removed = 0;
                for (size_t i = 0; i < row_count; ++i) {
                    const auto& row = tbl->rows[i];
                    if (!row.is_open_world) {
                        continue;
                    }
                    const bool is_unlocked = seh_is_knowledge_learned_at_level(kn_arr, kn_cnt, row.kn_idx, row.req_level);
                    const uint16_t disabled_tex = row.is_sky_island ? kTexAbyssRuinsSkyDisabled : kTexAbyssRuinsDisabled;
                    const char* tpl = row.is_sky_island ? sky_tpl : field_tpl;
                    UiMapIconKey key{};
                    key.lg_idx = row.lg_idx;
                    key.scene_idx = row.scene_idx;
                    key.type = kMapIconTypeLevelGimmick;
                    float pos[3] = {row.x, row.y, row.z};

                    const bool want_grey = reveal_tp && !is_unlocked;
                    const uint8_t cur_wm = g_wm_tp_drawn_states[i].load(std::memory_order_acquire);
                    if (want_grey) {
                        const bool need_wm_add =
                            (cur_wm != kTpDrawnStateDisabled &&
                             cur_wm != kTpDrawnStatePending &&
                             cur_wm != kTpDrawnStateFailed) ||
                            (just_opened && cur_wm == kTpDrawnStateDisabled && wm.find_fn &&
                             seh_call_find_map_icon(wm.find_fn, wm.obj, disabled_tex, &key, 0u) == nullptr);
                        if (need_wm_add && wm.add_fn) {
                            UiMapAddParamList wm_empty_params{};
                            if (seh_call_add_map_icon(wm.add_fn, wm.obj, disabled_tex, &key, 0u,
                                    &scale_zero, pos, extra_zero, tpl, 0u, &wm_empty_params, 0u)) {
                                ClearTeleportableDiag diag{};
                                if (wm.find_fn && seh_clear_world_map_icon_teleportable(
                                        wm.find_fn, wm.obj, disabled_tex, &key, 0u, &diag)) {
                                    g_non_teleportable_icons_locked.fetch_add(1u, std::memory_order_relaxed);
                                    g_wm_tp_drawn_states[i].store(kTpDrawnStateDisabled, std::memory_order_release);
                                    ++wm_added;
                                } else if (std::strcmp(diag.reason, "find_null") == 0) {
                                    if (enqueue_pending_tp_lock_dedup(PendingTpLock{disabled_tex, key, 0u, i, now_ms, false})) {
                                        g_wm_tp_drawn_states[i].store(kTpDrawnStatePending, std::memory_order_release);
                                        ++wm_added;
                                    } else {
                                        if (wm.rem_fn) {
                                            seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, disabled_tex, &key, 0u);
                                        }
                                        g_wm_tp_drawn_states[i].store(kTpDrawnStateFailed, std::memory_order_release);
                                        g_fast_travel_lock_fail_count.fetch_add(1u, std::memory_order_relaxed);
                                    }
                                } else {
                                    if (wm.rem_fn) {
                                        seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, disabled_tex, &key, 0u);
                                    }
                                    g_wm_tp_drawn_states[i].store(kTpDrawnStateFailed, std::memory_order_release);
                                    g_fast_travel_lock_fail_count.fetch_add(1u, std::memory_order_relaxed);
                                }
                            }
                        }
                        if (mm.obj && mm.add_fn && g_mm_tp_drawn_states[i].load(std::memory_order_acquire) != kTpDrawnStateDisabled) {
                            UiMapAddParamList mm_empty_params{};
                            if (seh_call_add_map_icon(mm.add_fn, mm.obj, disabled_tex, &key, 0u,
                                    &scale_zero, pos, extra_zero, tpl, 0u, &mm_empty_params, 0u)) {
                                g_mm_tp_drawn_states[i].store(kTpDrawnStateDisabled, std::memory_order_release);
                            }
                        }
                    } else {
                        mark_pending_tp_lock_for_removal(disabled_tex, key, 0u);
                        const bool wm_had_unknown_grey = (cur_wm == kTpDrawnStateUnknown) && wm.find_fn &&
                            (seh_call_find_map_icon(wm.find_fn, wm.obj, disabled_tex, &key, 0u) != nullptr);
                        if ((cur_wm == kTpDrawnStateDisabled || cur_wm == kTpDrawnStatePending || wm_had_unknown_grey) && wm.rem_fn) {
                            seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, disabled_tex, &key, 0u);
                            ++wm_removed;
                        }
                        if (cur_wm == kTpDrawnStateDisabled || cur_wm == kTpDrawnStatePending ||
                            cur_wm == kTpDrawnStateUnknown ||
                            (cur_wm == kTpDrawnStateFailed && (!reveal_tp || is_unlocked))) {
                            g_wm_tp_drawn_states[i].store(
                                is_unlocked ? kTpDrawnStateEnabled : kTpDrawnStateHidden,
                                std::memory_order_release);
                        }
                        const uint8_t cur_mm = g_mm_tp_drawn_states[i].load(std::memory_order_acquire);
                        const bool mm_had_unknown_grey = mm.obj && (cur_mm == kTpDrawnStateUnknown) && mm.find_fn &&
                            (seh_call_find_map_icon(mm.find_fn, mm.obj, disabled_tex, &key, 0u) != nullptr);
                        if (mm.obj && mm.rem_fn && (cur_mm == kTpDrawnStateDisabled || mm_had_unknown_grey)) {
                            seh_call_remove_map_icon_ex(mm.rem_fn, mm.obj, disabled_tex, &key, 0u);
                        }
                        if (mm.obj && (cur_mm == kTpDrawnStateDisabled || cur_mm == kTpDrawnStateUnknown)) {
                            g_mm_tp_drawn_states[i].store(
                                is_unlocked ? kTpDrawnStateEnabled : kTpDrawnStateHidden,
                                std::memory_order_release);
                        }
                    }
                }
                if (wm_added > 0 || wm_removed > 0) {
                    nax::Logger::instance().info(
                        "Synchronized Grey Abyss Nexus map icons on UI thread (reveal=%d, added=%u, removed=%u, lockedNonTeleportable=%u).",
                        reveal_tp ? 1 : 0, wm_added, wm_removed,
                        g_non_teleportable_icons_locked.load(std::memory_order_relaxed));
                }
            }
        }
    }

    // 3. Handle live disable cleanup of mirrored Minimap icons on the UI thread (even when World Map is closed).
    const bool mirror_enabled = g_mirror_minimap_icons_atomic.load(std::memory_order_acquire);
    if (world_ready &&
        g_mirror_disable_requested.exchange(false, std::memory_order_acq_rel) &&
        !mirror_enabled) {
        std::vector<MirroredMinimapIcon> to_remove;
        {
            std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
            to_remove.swap(g_mirrored_icons);
        }
        if (wm.rem_fn && !to_remove.empty()) {
            uint32_t removed_count = 0;
            for (const auto& e : to_remove) {
                if (e.mirrored_on_wm &&
                    seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, e.texture_id, &e.key, e.uid)) {
                    ++removed_count;
                }
            }
            if (removed_count > 0) {
                nax::Logger::instance().info(
                    "Synchronized mirrored Minimap icons on World Map (enabled=0, added=0, removed=%u).",
                    removed_count);
            }
        }
    }

    // 3b. Handle live disable cleanup of undiscovered merchant & non-merchant '?' grayscale icons on the UI thread.
    // Verify each icon pointer is still live in WorldMap's containers before mutating its UIStyle.
    const bool reveal_merchants = g_reveal_unknown_merchants_atomic.load(std::memory_order_acquire);
    if (world_ready &&
        g_merchant_disable_requested.exchange(false, std::memory_order_acq_rel) &&
        !reveal_merchants && (!g_restyled_unknown_merchants.empty() || !g_restyled_unknown_pois.empty())) {
        uint32_t restored = 0;
        if (!g_restyled_unknown_merchants.empty()) {
            std::unordered_map<uint32_t, void*> live_npc_icons;
            seh_collect_live_npc_world_map_icons(wm.obj, live_npc_icons);
            for (const auto& kv : g_restyled_unknown_merchants) {
                const auto lit = live_npc_icons.find(kv.first);
                if (lit == live_npc_icons.end() || !lit->second) {
                    continue;
                }
                seh_remove_grayscale_flag_from_icon_ptr(g_server_syms, lit->second);
                if (!kv.second.orig_unknown_img_path.empty()) {
                    seh_set_default_icon_bg_image_cstr(
                        g_server_syms, lit->second, kv.second.orig_unknown_img_path.c_str());
                } else if (!kv.second.applied_img_path.empty()) {
                    seh_clear_default_icon_bg_image(g_server_syms, lit->second);
                }
                ++restored;
            }
            g_restyled_unknown_merchants.clear();
        }
        if (!g_restyled_unknown_pois.empty()) {
            std::unordered_map<uint64_t, void*> live_poi_icons;
            seh_collect_live_non_npc_world_map_icons(wm.obj, live_poi_icons);
            for (const auto& kv : g_restyled_unknown_pois) {
                const auto lit = live_poi_icons.find(kv.first);
                if (lit == live_poi_icons.end() || !lit->second) {
                    continue;
                }
                seh_remove_grayscale_flag_from_icon_ptr(g_server_syms, lit->second);
                if (!kv.second.orig_unknown_img_path.empty()) {
                    seh_set_default_icon_bg_image_cstr(
                        g_server_syms, lit->second, kv.second.orig_unknown_img_path.c_str());
                } else if (!kv.second.applied_img_path.empty()) {
                    seh_clear_default_icon_bg_image(g_server_syms, lit->second);
                }
                ++restored;
            }
            g_restyled_unknown_pois.clear();
        }
        nax::Logger::instance().info(
            "Disabled undiscovered '?' category icons on World Map (restored=%u).",
            restored);
    }

    if (!wm_open || !world_ready) {
        if (!world_ready) {
            clear_ui_tooltip_cache_on_ui_thread();
        }
        return;
    }

    // 4. Reconcile mirrored Minimap icons directly on the UI thread by diffing MiniMap's live icon containers.
    const bool sync_requested = g_mirror_sync_requested.exchange(false, std::memory_order_acq_rel);
    if (mirror_enabled && world_ready && mm.obj && wm.find_fn && wm.add_fn &&
        (just_opened || sync_requested ||
         (now_ms >= g_last_mirror_reconcile_ms && (now_ms - g_last_mirror_reconcile_ms) >= 1000u))) {
        g_last_mirror_reconcile_ms = now_ms;
        std::vector<SeededMinimapIcon> live_mm(kMaxMirroredMinimapIcons);
        size_t live_mm_count = 0;
        if (seh_seed_live_minimap_actor_icons(g_server_syms, mm.obj, live_mm.data(), live_mm.size(), live_mm_count)) {
            std::vector<MirroredMinimapIcon> stale_removals;
            std::vector<MirroredMinimapIcon> snapshot;
            {
                std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
                // Remove icons that disappeared from MiniMap (looted/despawned).
                for (auto it = g_mirrored_icons.begin(); it != g_mirrored_icons.end();) {
                    bool still_on_mm = false;
                    for (size_t i = 0; i < live_mm_count; ++i) {
                        if (live_mm[i].texture_id == it->texture_id &&
                            ui_map_keys_equal(live_mm[i].key, it->key) &&
                            live_mm[i].uid == it->uid) {
                            still_on_mm = true;
                            break;
                        }
                    }
                    if (!still_on_mm) {
                        if (it->mirrored_on_wm) {
                            stale_removals.push_back(*it);
                        }
                        it = g_mirrored_icons.erase(it);
                    } else {
                        ++it;
                    }
                }
                // Insert or update icons currently present on MiniMap.
                for (size_t i = 0; i < live_mm_count; ++i) {
                    const auto& s = live_mm[i];
                    bool exists = false;
                    for (auto& e : g_mirrored_icons) {
                        if (e.texture_id == s.texture_id && ui_map_keys_equal(e.key, s.key) && e.uid == s.uid) {
                            e.pos[0] = s.pos[0];
                            e.pos[1] = s.pos[1];
                            e.pos[2] = s.pos[2];
                            if (e.template_name.empty()) {
                                e.template_name = s.template_name;
                            }
                            e.last_seen_ms = now_ms;
                            exists = true;
                            break;
                        }
                    }
                    if (!exists && g_mirrored_icons.size() < kMaxMirroredMinimapIcons) {
                        MirroredMinimapIcon rec{};
                        rec.texture_id = s.texture_id;
                        rec.key = s.key;
                        rec.uid = s.uid;
                        rec.scale_arg5 = 0.0f;
                        rec.pos[0] = s.pos[0];
                        rec.pos[1] = s.pos[1];
                        rec.pos[2] = s.pos[2];
                        rec.template_name = s.template_name;
                        rec.mirrored_on_wm = false;
                        rec.last_seen_ms = now_ms;
                        g_mirrored_icons.push_back(std::move(rec));
                    }
                }
                snapshot = g_mirrored_icons;
            }

            if (wm.rem_fn) {
                for (const auto& rem : stale_removals) {
                    seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, rem.texture_id, &rem.key, rem.uid);
                }
            }

            if (!snapshot.empty()) {
                uint32_t added_this_pass = 0;
                uint32_t fallback_this_pass = 0;
                uint32_t artwork_copied_this_pass = 0;
                for (auto& e : snapshot) {
                    if (!g_world_ready_atomic.load(std::memory_order_acquire) ||
                        !g_mirror_minimap_icons_atomic.load(std::memory_order_acquire)) {
                        break;
                    }
                    bool verified = false;
                    bool added_now = false;
                    bool used_fallback = e.used_fallback;
                    bool artwork_synced = e.artwork_synced;
                    if (!e.mirrored_on_wm) {
                        if (seh_call_find_map_icon(wm.find_fn, wm.obj, e.texture_id, &e.key, e.uid) != nullptr) {
                            if (is_puzzle_gimmick_minimap_texture(e.texture_id)) {
                                seh_verify_and_enable_mirrored_world_map_icon(
                                    wm.find_fn, wm.obj, e.texture_id, &e.key, e.uid);
                            }
                            continue;
                        }
                        used_fallback = false;
                        artwork_synced = false;
                        verified = try_add_mirrored_world_map_icon_with_fallback(
                            wm.find_fn, wm.add_fn, wm.obj, e.texture_id, &e.key, e.uid,
                            &e.scale_arg5, e.pos, e.extra_arg7, e.template_name.c_str(),
                            e.flag9, e.flag11, used_fallback);
                        added_now = verified;
                    } else {
                        verified = seh_verify_and_enable_mirrored_world_map_icon(
                            wm.find_fn, wm.obj, e.texture_id, &e.key, e.uid);
                        if (!verified) {
                            used_fallback = false;
                            artwork_synced = false;
                            verified = try_add_mirrored_world_map_icon_with_fallback(
                                wm.find_fn, wm.add_fn, wm.obj, e.texture_id, &e.key, e.uid,
                                &e.scale_arg5, e.pos, e.extra_arg7, e.template_name.c_str(),
                                e.flag9, e.flag11, used_fallback);
                            added_now = verified;
                        }
                    }
                    if (verified && used_fallback && !artwork_synced && mm.find_fn) {
                        if (seh_copy_minimap_icon_artwork_to_world_map_icon(
                                g_server_syms, mm.find_fn, mm.obj, wm.find_fn, wm.obj,
                                e.texture_id, &e.key, e.uid)) {
                            artwork_synced = true;
                            ++artwork_copied_this_pass;
                        }
                    }
                    if (added_now || verified != e.mirrored_on_wm ||
                        used_fallback != e.used_fallback || artwork_synced != e.artwork_synced) {
                        bool need_rollback = false;
                        {
                            std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
                            bool found_entry = false;
                            if (g_world_ready_atomic.load(std::memory_order_acquire) &&
                                g_mirror_minimap_icons_atomic.load(std::memory_order_acquire)) {
                                for (auto& cur : g_mirrored_icons) {
                                    if (cur.texture_id == e.texture_id && ui_map_keys_equal(cur.key, e.key) &&
                                        cur.uid == e.uid) {
                                        cur.mirrored_on_wm = verified;
                                        cur.used_fallback = used_fallback;
                                        cur.artwork_synced = artwork_synced;
                                        found_entry = true;
                                        if (added_now) {
                                            ++added_this_pass;
                                            if (used_fallback) {
                                                ++fallback_this_pass;
                                            }
                                        }
                                        break;
                                    }
                                }
                            }
                            need_rollback = added_now && !found_entry;
                        }
                        if (need_rollback && wm.rem_fn) {
                            seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, e.texture_id, &e.key, e.uid);
                        }
                    }
                }
                if (added_this_pass > 0 || artwork_copied_this_pass > 0) {
                    nax::Logger::instance().info(
                        "Mirrored %u Minimap icon(s) onto World Map on UI thread (fallbackTemplate=%u, nativeArtworkCopied=%u).",
                        added_this_pass, fallback_this_pass, artwork_copied_this_pass);
                }
            }
        }
    }

    // 5. Periodically synchronize live world positions of mirrored actor icons in a single O(N) pass.
    if (mirror_enabled && now_ms >= g_last_mirror_pos_sync_ms && (now_ms - g_last_mirror_pos_sync_ms) >= 500u) {
        g_last_mirror_pos_sync_ms = now_ms;
        if (wm.find_fn) {
            std::vector<MirrorPosSyncTarget> to_sync;
            {
                std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
                to_sync.reserve(g_mirrored_icons.size());
                for (const auto& e : g_mirrored_icons) {
                    if (e.mirrored_on_wm && (e.uid != 0u || e.key.lg_idx != 0u)) {
                        MirrorPosSyncTarget tgt{};
                        tgt.key = e.key;
                        tgt.uid = e.uid;
                        tgt.actor_key = (e.uid != 0u) ? e.uid : e.key.lg_idx;
                        tgt.tex_id = e.texture_id;
                        to_sync.push_back(tgt);
                    }
                }
            }
            if (!to_sync.empty()) {
                batch_resolve_live_actor_positions(g_server_syms, to_sync.data(), to_sync.size());
                for (const auto& item : to_sync) {
                    if (item.found) {
                        seh_update_world_map_icon_pos(
                            wm.find_fn, wm.obj, item.tex_id, &item.key, item.uid, item.x, item.y, item.z);
                    }
                }
            }
        }
    }

    // 5b. Reconcile exact-coordinate Quest World Map icons on the UI thread.
    // Consume g_quest_map_sync_requested only while world_ready is true so syncs requested during loading are never dropped.
    if (world_ready && (just_opened || g_quest_map_sync_requested.exchange(false, std::memory_order_acq_rel))) {
        std::vector<QuestMapMarkerDesired> desired_list;
        {
            std::lock_guard<std::mutex> lock(g_quest_map_mutex);
            desired_list = g_desired_quest_map_markers;
        }
        std::unordered_map<uint32_t, const QuestMapMarkerDesired*> desired_by_key;
        desired_by_key.reserve(desired_list.size() * 2u + 1u);
        for (const auto& d : desired_list) {
            desired_by_key[d.mission_key] = &d;
        }

        uint32_t q_removed = 0;
        uint32_t q_added = 0;
        for (auto it = g_drawn_quest_map_markers.begin(); it != g_drawn_quest_map_markers.end(); ) {
            const auto dit = desired_by_key.find(it->first);
            const bool keep = (dit != desired_by_key.end() && dit->second->texture_id == it->second.texture_id);
            if (!keep) {
                if (wm.rem_fn) {
                    seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, it->second.texture_id, &it->second.key, it->second.uid);
                }
                if (it->second.on_minimap && mm.obj && mm.rem_fn) {
                    seh_call_remove_map_icon_ex(mm.rem_fn, mm.obj, it->second.texture_id, &it->second.key, it->second.uid);
                }
                it = g_drawn_quest_map_markers.erase(it);
                ++q_removed;
            } else {
                ++it;
            }
        }

        float q_wm_scale = 1.22f;
        float q_mm_scale = 1.05f;
        float extra_zero[4] = {};
        for (const auto& d : desired_list) {
            if (!g_world_ready_atomic.load(std::memory_order_acquire)) {
                break;
            }
            UiMapIconKey key{};
            key.lg_idx = d.mission_key;
            key.scene_idx = kQuestMapIconSceneSentinel;
            key.type = kMapIconTypeLevelGimmick;
            const uint32_t uid_val = d.mission_key;

            auto cur_it = g_drawn_quest_map_markers.find(d.mission_key);
            if (cur_it != g_drawn_quest_map_markers.end()) {
                auto& cur = cur_it->second;
                cur.status = d.status;
                cur.category = d.category;
                cur.title = d.title;
                cur.explanation = d.explanation;
                const bool moved = horizontal_distance(cur.x, cur.z, d.x, d.z) > 2.0f ||
                                   std::fabs(cur.y - d.y) > 2.0f;
                const bool missing_on_open = just_opened && wm.find_fn &&
                    (seh_call_find_map_icon(wm.find_fn, wm.obj, d.texture_id, &key, uid_val) == nullptr);
                if (!missing_on_open) {
                    if (moved && wm.find_fn) {
                        if (seh_update_world_map_icon_pos(wm.find_fn, wm.obj, d.texture_id, &key, uid_val, d.x, d.y, d.z)) {
                            cur.x = d.x;
                            cur.y = d.y;
                            cur.z = d.z;
                        }
                        if (cur.on_minimap && mm.obj && mm.find_fn) {
                            seh_update_world_map_icon_pos(mm.find_fn, mm.obj, d.texture_id, &key, uid_val, d.x, d.y, d.z);
                        }
                    }
                    if (!cur.on_minimap && mm.obj && mm.add_fn) {
                        char mm_tpl[128] = {};
                        const char* mm_tpl_use = d.fallback_template.c_str();
                        if (seh_resolve_minimap_icon_template_name(g_server_syms, d.texture_id, mm_tpl, sizeof(mm_tpl))) {
                            mm_tpl_use = mm_tpl;
                        }
                        float mpos[3] = {cur.x, cur.y, cur.z};
                        UiMapAddParamList mm_params{};
                        if (seh_call_add_map_icon(mm.add_fn, mm.obj, d.texture_id, &key, uid_val,
                                &q_mm_scale, mpos, extra_zero, mm_tpl_use, 0u, &mm_params, 1u)) {
                            cur.on_minimap = true;
                        }
                    }
                    continue;
                }
                if (cur.on_minimap && mm.obj && mm.rem_fn) {
                    seh_call_remove_map_icon_ex(mm.rem_fn, mm.obj, cur.texture_id, &cur.key, cur.uid);
                }
                g_drawn_quest_map_markers.erase(cur_it);
            }

            if (g_drawn_quest_map_markers.size() >= kMaxQuestMapIcons || !wm.add_fn) {
                continue;
            }

            char native_tpl[128] = {};
            const char* tpl_to_use = d.fallback_template.c_str();
            if (seh_resolve_minimap_icon_template_name(g_server_syms, d.texture_id, native_tpl, sizeof(native_tpl))) {
                tpl_to_use = native_tpl;
            }
            float pos[3] = {d.x, d.y, d.z};
            UiMapAddParamList params{};
            bool ok = seh_call_add_map_icon(
                wm.add_fn, wm.obj, d.texture_id, &key, uid_val,
                &q_wm_scale, pos, extra_zero, tpl_to_use, 0u, &params, 1u);
            if (ok && wm.find_fn) {
                ok = seh_verify_and_enable_mirrored_world_map_icon(wm.find_fn, wm.obj, d.texture_id, &key, uid_val);
            }
            if (!ok && !d.fallback_template.empty() && std::strcmp(tpl_to_use, d.fallback_template.c_str()) != 0) {
                UiMapAddParamList fb_params{};
                ok = seh_call_add_map_icon(
                    wm.add_fn, wm.obj, d.texture_id, &key, uid_val,
                    &q_wm_scale, pos, extra_zero, d.fallback_template.c_str(), 0u, &fb_params, 1u);
                if (ok && wm.find_fn) {
                    ok = seh_verify_and_enable_mirrored_world_map_icon(wm.find_fn, wm.obj, d.texture_id, &key, uid_val);
                }
            }
            if (ok) {
                DrawnQuestMapMarker drawn{};
                drawn.key = key;
                drawn.uid = uid_val;
                drawn.texture_id = d.texture_id;
                drawn.status = d.status;
                drawn.category = d.category;
                drawn.title = d.title;
                drawn.explanation = d.explanation;
                drawn.x = d.x;
                drawn.y = d.y;
                drawn.z = d.z;
                if (mm.obj && mm.add_fn) {
                    UiMapAddParamList mm_params{};
                    if (seh_call_add_map_icon(
                            mm.add_fn, mm.obj, d.texture_id, &key, uid_val,
                            &q_mm_scale, pos, extra_zero, tpl_to_use, 0u, &mm_params, 1u)) {
                        drawn.on_minimap = true;
                    }
                }
                g_drawn_quest_map_markers[d.mission_key] = std::move(drawn);
                ++q_added;
            }
        }
        if (q_added > 0 || q_removed > 0) {
            nax::Logger::instance().info(
                "Synchronized Quest World Map & Minimap icons on UI thread (added=%u, removed=%u, total=%zu).",
                q_added, q_removed, g_drawn_quest_map_markers.size());
        }
    }

    // 5b2. Reconcile high-visibility Active Mod Pin marker on BOTH World Map and Minimap.
    {
        const bool pin_sync = g_mod_pin_sync_requested.exchange(false, std::memory_order_acq_rel);
        if (!world_ready) {
            if (g_drawn_mod_pin.on_world_map && wm.rem_fn) {
                seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid);
            }
            if (g_drawn_mod_pin.on_minimap && mm.obj && mm.rem_fn) {
                seh_call_remove_map_icon_ex(mm.rem_fn, mm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid);
            }
            g_drawn_mod_pin = DrawnModPinMarker{};
        } else if (pin_sync || just_opened || (g_drawn_mod_pin.on_world_map && !g_drawn_mod_pin.on_minimap && mm.obj && mm.add_fn)) {
            DesiredModPinMarker desired{};
            {
                std::unique_lock<std::mutex> lk(g_mod_pin_map_mutex, std::try_to_lock);
                if (lk.owns_lock()) {
                    desired = g_desired_mod_pin;
                } else {
                    g_mod_pin_sync_requested.store(true, std::memory_order_release);
                    desired.active = g_drawn_mod_pin.on_world_map;
                    desired.x = g_drawn_mod_pin.x;
                    desired.y = g_drawn_mod_pin.y;
                    desired.z = g_drawn_mod_pin.z;
                    desired.label = g_drawn_mod_pin.label;
                }
            }
            if (!desired.active) {
                if (g_drawn_mod_pin.on_world_map && wm.rem_fn) {
                    seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid);
                }
                if (g_drawn_mod_pin.on_minimap && mm.obj && mm.rem_fn) {
                    seh_call_remove_map_icon_ex(mm.rem_fn, mm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid);
                }
                g_drawn_mod_pin = DrawnModPinMarker{};
            } else {
                const bool pos_changed =
                    !g_drawn_mod_pin.on_world_map ||
                    horizontal_distance(g_drawn_mod_pin.x, g_drawn_mod_pin.z, desired.x, desired.z) > 1.0f ||
                    std::fabs(g_drawn_mod_pin.y - desired.y) > 1.0f;
                const bool missing_wm = just_opened && g_drawn_mod_pin.on_world_map && wm.find_fn &&
                    (seh_call_find_map_icon(wm.find_fn, wm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid) == nullptr);
                if (pos_changed || missing_wm) {
                    if (g_drawn_mod_pin.on_world_map && wm.rem_fn) {
                        seh_call_remove_map_icon_ex(wm.rem_fn, wm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid);
                    }
                    if (g_drawn_mod_pin.on_minimap && mm.obj && mm.rem_fn) {
                        seh_call_remove_map_icon_ex(mm.rem_fn, mm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid);
                    }
                    g_drawn_mod_pin = DrawnModPinMarker{};
                    UiMapIconKey pkey{};
                    pkey.lg_idx = 1u;
                    pkey.scene_idx = kModPinMapIconSceneSentinel;
                    pkey.type = kMapIconTypeLevelGimmick;
                    const uint32_t puid = 0x5148504Eu;
                    const uint16_t ptex = kTexQuestInProgress;
                    const char* ptpl = "MapIcon_AreaMission(Target)";
                    float ppos[3] = {desired.x, desired.y, desired.z};
                    float wm_pin_scale = 1.45f;
                    float mm_pin_scale = 1.25f;
                    float extra_z[4] = {};
                    if (wm.add_fn) {
                        UiMapAddParamList wm_params{};
                        if (seh_call_add_map_icon(wm.add_fn, wm.obj, ptex, &pkey, puid,
                                &wm_pin_scale, ppos, extra_z, ptpl, 0u, &wm_params, 1u)) {
                            if (!wm.find_fn || seh_verify_and_enable_mirrored_world_map_icon(wm.find_fn, wm.obj, ptex, &pkey, puid)) {
                                g_drawn_mod_pin.on_world_map = true;
                            }
                        }
                    }
                    if (mm.obj && mm.add_fn) {
                        UiMapAddParamList mm_params{};
                        if (seh_call_add_map_icon(mm.add_fn, mm.obj, ptex, &pkey, puid,
                                &mm_pin_scale, ppos, extra_z, ptpl, 0u, &mm_params, 1u)) {
                            g_drawn_mod_pin.on_minimap = true;
                        }
                    }
                    g_drawn_mod_pin.key = pkey;
                    g_drawn_mod_pin.uid = puid;
                    g_drawn_mod_pin.texture_id = ptex;
                    g_drawn_mod_pin.x = desired.x;
                    g_drawn_mod_pin.y = desired.y;
                    g_drawn_mod_pin.z = desired.z;
                    g_drawn_mod_pin.label = desired.label;
                    g_drawn_mod_pin.detail = desired.detail;
                } else {
                    g_drawn_mod_pin.label = desired.label;
                    g_drawn_mod_pin.detail = desired.detail;
                    if (!g_drawn_mod_pin.on_minimap && mm.obj && mm.add_fn) {
                        float ppos[3] = {g_drawn_mod_pin.x, g_drawn_mod_pin.y, g_drawn_mod_pin.z};
                        float mm_pin_scale = 1.25f;
                        float extra_z[4] = {};
                        UiMapAddParamList mm_params{};
                        if (seh_call_add_map_icon(mm.add_fn, mm.obj, g_drawn_mod_pin.texture_id, &g_drawn_mod_pin.key, g_drawn_mod_pin.uid,
                                &mm_pin_scale, ppos, extra_z, "MapIcon_AreaMission(Target)", 0u, &mm_params, 1u)) {
                            g_drawn_mod_pin.on_minimap = true;
                        }
                    }
                }
            }
        }
    }

    // 5c. Restyle undiscovered '?' NPC/merchant World Map icons in-place with their real category artwork + cpp-grayscale-flag.
    // Runs ONLY on map open or explicit F6 toggle sync (never on a periodic timer while panning/zooming the map).
    const bool merch_sync_req = g_merchant_sync_requested.exchange(false, std::memory_order_acq_rel);
    if (reveal_merchants && world_ready && g_server_syms.can_reveal_unknown_merchants() &&
        (just_opened || merch_sync_req)) {
        std::vector<LiveUnknownMerchantCandidate> live_unknown(kMaxUnknownMerchantMarkers);
        std::vector<CachedNpcWorldPos> live_npc_positions(1024);
        size_t live_unknown_cnt = 0;
        size_t live_npc_pos_cnt = 0;
        UnknownMerchantScanDiag mdiag{};
        if (seh_scan_live_unknown_merchant_icons(
                g_server_syms, wm.obj,
                live_unknown.data(), live_unknown.size(), live_unknown_cnt, &mdiag,
                live_npc_positions.data(), live_npc_positions.size(), &live_npc_pos_cnt)) {
            if (live_npc_pos_cnt > 0) {
                std::lock_guard<std::mutex> lk(g_live_npc_pos_mutex);
                for (size_t i = 0; i < live_npc_pos_cnt; ++i) {
                    g_live_npc_pos_by_sched[live_npc_positions[i].npc_sched_idx] = live_npc_positions[i];
                }
            }
            static bool s_logged_merchant_diag = false;
            if (!s_logged_merchant_diag && mdiag.total_icons_seen > 0) {
                s_logged_merchant_diag = true;
                nax::Logger::instance().info(
                    "Unknown merchant scan diag: totalIcons=%u npcSchedIcons=%u discoveredHarvest=%u atlasCats=%u undiscovered=%u matched=%zu (distinctArt=%u fallbackBag=%u sampleNpc=%u cat=%u role='%s' img='%s').",
                    mdiag.total_icons_seen, mdiag.npc_sched_icons_seen,
                    mdiag.discovered_npc_harvested, mdiag.atlas_categories,
                    mdiag.undiscovered_hits, live_unknown_cnt,
                    mdiag.distinct_category_art_hits, mdiag.fallback_bag_hits,
                    mdiag.sample_npc_sched, static_cast<unsigned>(mdiag.sample_cat),
                    mdiag.sample_role, mdiag.sample_img_path);
            }
            std::unordered_set<uint32_t> active_npc_ids;
            active_npc_ids.reserve(live_unknown_cnt * 2u + 1u);
            for (size_t i = 0; i < live_unknown_cnt; ++i) {
                active_npc_ids.insert(live_unknown[i].npc_sched_idx);
            }

            uint32_t m_cleared = 0;
            uint32_t m_styled = 0;
            std::unordered_map<uint32_t, void*> live_npc_icons;
            bool live_npc_icons_collected = false;
            for (auto it = g_restyled_unknown_merchants.begin(); it != g_restyled_unknown_merchants.end(); ) {
                if (active_npc_ids.find(it->first) == active_npc_ids.end()) {
                    // Merchant was discovered or despawned: only remove grayscale if its WorldMapIcon
                    // is still live in WorldMap's containers (never dereference a freed icon pointer).
                    if (!live_npc_icons_collected) {
                        seh_collect_live_npc_world_map_icons(wm.obj, live_npc_icons);
                        live_npc_icons_collected = true;
                    }
                    const auto lit = live_npc_icons.find(it->first);
                    if (lit != live_npc_icons.end() && lit->second != nullptr) {
                        seh_remove_grayscale_flag_from_icon_ptr(g_server_syms, lit->second);
                        ++m_cleared;
                    }
                    it = g_restyled_unknown_merchants.erase(it);
                } else {
                    ++it;
                }
            }

            for (size_t i = 0; i < live_unknown_cnt; ++i) {
                const auto& c = live_unknown[i];
                auto apply_category_art = [&]() noexcept -> bool {
                    if (c.real_img_path[0] != '\0') {
                        return seh_set_default_icon_bg_image_cstr(g_server_syms, c.icon_ptr, c.real_img_path);
                    }
                    return seh_clear_default_icon_bg_image(g_server_syms, c.icon_ptr);
                };
                auto cur_it = g_restyled_unknown_merchants.find(c.npc_sched_idx);
                if (cur_it != g_restyled_unknown_merchants.end() && cur_it->second.icon_ptr == c.icon_ptr) {
                    const bool art_upgraded =
                        (c.real_img_path[0] != '\0' && cur_it->second.applied_img_path != c.real_img_path);
                    if (just_opened || art_upgraded) {
                        if (apply_category_art()) {
                            cur_it->second.applied_img_path = c.real_img_path;
                        }
                        seh_apply_grayscale_flag_to_icon_ptr(g_server_syms, c.icon_ptr);
                    }
                    continue;
                }
                if (g_restyled_unknown_merchants.size() >= kMaxUnknownMerchantMarkers) {
                    continue;
                }
                char orig_img[256] = {};
                seh_read_default_icon_bg_image_cstr(g_server_syms, c.icon_ptr, orig_img, sizeof(orig_img));
                if (apply_category_art()) {
                    seh_apply_grayscale_flag_to_icon_ptr(g_server_syms, c.icon_ptr);
                    RestyledUnknownMerchant rec{};
                    rec.icon_ptr = c.icon_ptr;
                    rec.npc_sched_idx = c.npc_sched_idx;
                    rec.tex_id = c.tex_id;
                    rec.category = c.category;
                    rec.localized_role = c.role_loc;
                    rec.npc_name = c.npc_name_loc;
                    rec.category_hint = (c.role_loc[0] != '\0') ? c.role_loc
                        : ((c.tex_internal_name[0] != '\0') ? c.tex_internal_name : c.real_img_path);
                    rec.applied_img_path = c.real_img_path;
                    rec.orig_unknown_img_path = orig_img;
                    rec.x = c.pos[0];
                    rec.y = c.pos[1];
                    rec.z = c.pos[2];
                    g_restyled_unknown_merchants[c.npc_sched_idx] = std::move(rec);
                    ++m_styled;
                }
            }
            if (m_styled > 0 || m_cleared > 0) {
                nax::Logger::instance().info(
                    "Restyled undiscovered merchant World Map icons in-place (styled=%u, cleared=%u, total=%zu).",
                    m_styled, m_cleared, g_restyled_unknown_merchants.size());
            }
        }

        // 5d. Restyle non-merchant undiscovered '?' World Map icons (icon+0x1E6 == 0 && icon+0xD8 == 0xFFFFFFFF:
        // undiscovered facilities, POIs, landmarks, knowledge points) in-place with native grayscale category icons.
        std::vector<LiveUnknownPoiCandidate> live_pois(kMaxUnknownPoiMarkers);
        size_t live_poi_cnt = 0;
        UnknownPoiScanDiag pdiag{};
        if (seh_scan_live_unknown_poi_icons(
                g_server_syms, wm.obj,
                live_pois.data(), live_pois.size(), live_poi_cnt, &pdiag)) {
            static bool s_logged_poi_diag = false;
            if (!s_logged_poi_diag && pdiag.non_npc_undiscovered > 0) {
                s_logged_poi_diag = true;
                nax::Logger::instance().info(
                    "Unknown non-merchant '?' scan diag: total=%u nodes=%u gimmicks=%u other=%u artHits=%u sampleNode=%u tex=0x%04X title='%s' texName='%s' img='%s'.",
                    pdiag.non_npc_undiscovered, pdiag.node_hits, pdiag.gimmick_hits, pdiag.other_hits,
                    pdiag.art_hits, pdiag.sample_node, pdiag.sample_tex,
                    pdiag.sample_title, pdiag.sample_tex_name, pdiag.sample_img_path);
            }
            std::unordered_set<uint64_t> active_poi_keys;
            active_poi_keys.reserve(live_poi_cnt * 2u + 1u);
            for (size_t i = 0; i < live_poi_cnt; ++i) {
                active_poi_keys.insert(live_pois[i].stable_key);
            }

            uint32_t p_cleared = 0;
            uint32_t p_styled = 0;
            std::unordered_map<uint64_t, void*> live_poi_icons;
            bool live_poi_icons_collected = false;
            for (auto it = g_restyled_unknown_pois.begin(); it != g_restyled_unknown_pois.end(); ) {
                if (active_poi_keys.find(it->first) == active_poi_keys.end()) {
                    if (!live_poi_icons_collected) {
                        seh_collect_live_non_npc_world_map_icons(wm.obj, live_poi_icons);
                        live_poi_icons_collected = true;
                    }
                    const auto lit = live_poi_icons.find(it->first);
                    if (lit != live_poi_icons.end() && lit->second != nullptr) {
                        seh_remove_grayscale_flag_from_icon_ptr(g_server_syms, lit->second);
                        if (it->second.orig_unknown_img_path.empty() && !it->second.applied_img_path.empty()) {
                            seh_clear_default_icon_bg_image(g_server_syms, lit->second);
                        }
                        ++p_cleared;
                    }
                    it = g_restyled_unknown_pois.erase(it);
                } else {
                    ++it;
                }
            }

            for (size_t i = 0; i < live_poi_cnt; ++i) {
                const auto& c = live_pois[i];
                auto apply_poi_art = [&]() noexcept -> bool {
                    if (c.real_img_path[0] != '\0') {
                        return seh_set_default_icon_bg_image_cstr(g_server_syms, c.icon_ptr, c.real_img_path);
                    }
                    return seh_clear_default_icon_bg_image(g_server_syms, c.icon_ptr);
                };
                auto cur_it = g_restyled_unknown_pois.find(c.stable_key);
                if (cur_it != g_restyled_unknown_pois.end() && cur_it->second.icon_ptr == c.icon_ptr) {
                    const bool art_upgraded =
                        (c.real_img_path[0] != '\0' && cur_it->second.applied_img_path != c.real_img_path);
                    if (just_opened || art_upgraded) {
                        if (apply_poi_art()) {
                            cur_it->second.applied_img_path = c.real_img_path;
                        }
                        seh_apply_grayscale_flag_to_icon_ptr(g_server_syms, c.icon_ptr);
                    }
                    continue;
                }
                if (g_restyled_unknown_pois.size() >= kMaxUnknownPoiMarkers) {
                    continue;
                }
                char orig_img[256] = {};
                seh_read_default_icon_bg_image_cstr(g_server_syms, c.icon_ptr, orig_img, sizeof(orig_img));
                if (apply_poi_art()) {
                    seh_apply_grayscale_flag_to_icon_ptr(g_server_syms, c.icon_ptr);
                    RestyledUnknownPoi rec{};
                    rec.icon_ptr = c.icon_ptr;
                    rec.stable_key = c.stable_key;
                    rec.node_idx = c.node_idx;
                    rec.parent_node_idx = c.parent_node_idx;
                    rec.tex_id = c.tex_id;
                    rec.localized_title = c.title_loc;
                    rec.localized_desc = c.desc_loc;
                    rec.fallback_hint = c.tex_internal_name;
                    rec.applied_img_path = c.real_img_path;
                    rec.orig_unknown_img_path = orig_img;
                    rec.x = c.pos[0];
                    rec.y = c.pos[1];
                    rec.z = c.pos[2];
                    g_restyled_unknown_pois[c.stable_key] = std::move(rec);
                    ++p_styled;
                }
            }
            if (p_styled > 0 || p_cleared > 0) {
                nax::Logger::instance().info(
                    "Restyled undiscovered non-merchant '?' World Map icons in-place (styled=%u, cleared=%u, total=%zu).",
                    p_styled, p_cleared, g_restyled_unknown_pois.size());
            }
        }
    }

    // 6. Show native hover tooltips strictly when WorldMap's own native hit-test (WorldMap+0x5D0) has a hovered icon.
    // Never fabricate tooltips on empty ground when hovered is null.
    if (!hovered) {
        if (g_custom_tooltip_active) {
            g_custom_tooltip_text_reapply = 0;
            clear_ui_tooltip_cache_on_ui_thread();
            seh_hide_world_map_custom_tooltip(g_server_syms, wm.obj);
        }
        return;
    }

    // 6a0. Check active mod pin on hover — matches BOTH our mirrored 'QHPN' icon AND the native
    // server-created trace/user pin at the same world coordinate (which wins hit-test when zoomed out).
    const bool has_active_mod_pin =
        g_drawn_mod_pin.on_world_map ||
        (!g_drawn_mod_pin.label.empty() && is_coord_nonzero(g_drawn_mod_pin.x, g_drawn_mod_pin.y, g_drawn_mod_pin.z));
    const bool is_mod_pin_sentinel_hover =
        (hov_key.type == kMapIconTypeLevelGimmick && hov_key.scene_idx == kModPinMapIconSceneSentinel && has_active_mod_pin);
    const bool is_mod_pin_native_overlap_hover =
        has_active_mod_pin &&
        hov_npc_sched_idx == 0xFFFFFFFFu &&
        hov_node_idx == 0xFFFFu &&
        is_coord_nonzero(hov_pos[0], hov_pos[1], hov_pos[2]) &&
        horizontal_distance(hov_pos[0], hov_pos[2], g_drawn_mod_pin.x, g_drawn_mod_pin.z) <= 35.0f;
    if (is_mod_pin_sentinel_hover || is_mod_pin_native_overlap_hover) {
        const bool same_hovered_icon =
            (hovered == g_last_hovered_mirrored_icon) &&
            (hov_tex == g_last_hovered_mirrored_tex) &&
            ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
            (hov_uid == g_last_hovered_mirrored_uid);
        const bool need_open = !same_hovered_icon || hov_tooltip_mode != kWorldMapTooltipModeChar;
        const bool need_text_reapply = !need_open && (g_custom_tooltip_text_reapply > 0);
        if (need_open || need_text_reapply) {
            const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
            RawPlayerState ps{};
            const bool have_player = seh_read_player_state(g_server_syms, ps) && ps.ready;
            const std::string title = !g_drawn_mod_pin.label.empty() ? g_drawn_mod_pin.label : std::string("Nax-QuestHelper Pin");
            const std::string desc = build_mod_pin_tooltip_description(
                "", g_drawn_mod_pin.detail, lang,
                have_player ? ps.px : 0.0f, have_player ? ps.py : 0.0f, have_player ? ps.pz : 0.0f,
                g_drawn_mod_pin.x, g_drawn_mod_pin.y, g_drawn_mod_pin.z);
            if (seh_show_world_map_custom_tooltip(
                    g_server_syms, wm.obj, title.c_str(), desc.c_str(), !need_open)) {
                g_last_hovered_mirrored_icon = hovered;
                g_last_hovered_mirrored_tex = hov_tex;
                g_last_hovered_mirrored_key = hov_key;
                g_last_hovered_mirrored_uid = hov_uid;
                g_custom_tooltip_active = true;
                g_last_tooltip_refresh_ms = now_ms;
                g_custom_tooltip_text_reapply = need_open ? 3u : static_cast<uint8_t>(g_custom_tooltip_text_reapply - 1u);
            }
        }
        return;
    }

    // 6a0b. Enrich vanilla user-placed "Marker" pins with nearest landmark, distance, compass, elevation, and coords.
    if (hov_npc_sched_idx == 0xFFFFFFFFu && hov_node_idx == 0xFFFFu &&
        hov_key.type != kMapIconTypeLevelGimmick &&
        is_coord_nonzero(hov_pos[0], hov_pos[1], hov_pos[2])) {
        char img_buf[128] = {};
        char tex_name_buf[128] = {};
        seh_resolve_icon_image_path_from_tex(
            g_server_syms, hov_tex, img_buf, sizeof(img_buf), tex_name_buf, sizeof(tex_name_buf));
        const std::string_view tname(tex_name_buf);
        const std::string_view ipath(img_buf);
        const bool is_user_marker =
            contains_icase(tname, "Pin") || contains_icase(tname, "Marker") ||
            contains_icase(tname, "Trace") || contains_icase(tname, "Bookmark") ||
            contains_icase(ipath, "pin") || contains_icase(ipath, "marker") ||
            contains_icase(ipath, "bookmark");
        if (is_user_marker) {
            const bool same_hovered_icon =
                (hovered == g_last_hovered_mirrored_icon) &&
                (hov_tex == g_last_hovered_mirrored_tex) &&
                ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
                (hov_uid == g_last_hovered_mirrored_uid);
            const bool need_open = !same_hovered_icon || hov_tooltip_mode != kWorldMapTooltipModeChar;
            const bool need_text_reapply = !need_open && (g_custom_tooltip_text_reapply > 0);
            if (need_open || need_text_reapply) {
                const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
                RawPlayerState ps{};
                const bool have_player = seh_read_player_state(g_server_syms, ps) && ps.ready;
                std::string nearest_lm;
                if (const auto* lms = g_landmark_tooltip_list_ptr.load(std::memory_order_acquire)) {
                    float best_d = 1500.0f;
                    for (const auto& lm : *lms) {
                        const float d = horizontal_distance(hov_pos[0], hov_pos[2], lm.x, lm.z);
                        if (d < best_d) {
                            best_d = d;
                            nearest_lm = lm.name;
                        }
                    }
                }
                const char* m_lbl = (lang == UiLanguage::German) ? "Markierung" :
                                    (lang == UiLanguage::Chinese) ? "地图标记" : "Marker";
                std::string title = nearest_lm.empty() ? std::string(m_lbl) : (std::string(m_lbl) + " - " + nearest_lm);
                const std::string desc = build_mod_pin_tooltip_description(
                    "", format_coords(hov_pos[0], hov_pos[1], hov_pos[2]), lang,
                    have_player ? ps.px : 0.0f, have_player ? ps.py : 0.0f, have_player ? ps.pz : 0.0f,
                    hov_pos[0], hov_pos[1], hov_pos[2]);
                if (seh_show_world_map_custom_tooltip(
                        g_server_syms, wm.obj, title.c_str(), desc.c_str(), !need_open)) {
                    g_last_hovered_mirrored_icon = hovered;
                    g_last_hovered_mirrored_tex = hov_tex;
                    g_last_hovered_mirrored_key = hov_key;
                    g_last_hovered_mirrored_uid = hov_uid;
                    g_custom_tooltip_active = true;
                    g_last_tooltip_refresh_ms = now_ms;
                    g_custom_tooltip_text_reapply = need_open ? 3u : static_cast<uint8_t>(g_custom_tooltip_text_reapply - 1u);
                }
            }
            return;
        }
    }

    // 6a. Check mod-placed Quest World Map icons first (unique scene_idx sentinel 'QHQM').
    if (hov_key.type == kMapIconTypeLevelGimmick && hov_key.scene_idx == kQuestMapIconSceneSentinel) {
        const auto qit = g_drawn_quest_map_markers.find(hov_key.lg_idx);
        if (qit != g_drawn_quest_map_markers.end()) {
            const bool same_hovered_icon =
                (hovered == g_last_hovered_mirrored_icon) &&
                (hov_tex == g_last_hovered_mirrored_tex) &&
                ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
                (hov_uid == g_last_hovered_mirrored_uid);
            const bool need_open = !same_hovered_icon || hov_tooltip_mode != kWorldMapTooltipModeChar;
            const bool need_text_reapply = !need_open && (g_custom_tooltip_text_reapply > 0);
            if (need_open || need_text_reapply) {
                const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
                RawPlayerState ps{};
                const bool have_player = seh_read_player_state(g_server_syms, ps) && ps.ready;
                const std::string desc = build_quest_map_tooltip_description(
                    qit->second.status, qit->second.category, lang,
                    have_player ? ps.px : 0.0f, have_player ? ps.py : 0.0f, have_player ? ps.pz : 0.0f,
                    qit->second.x, qit->second.y, qit->second.z,
                    qit->second.explanation);
                if (seh_show_world_map_custom_tooltip(
                        g_server_syms, wm.obj, qit->second.title.c_str(), desc.c_str(), !need_open)) {
                    g_last_hovered_mirrored_icon = hovered;
                    g_last_hovered_mirrored_tex = hov_tex;
                    g_last_hovered_mirrored_key = hov_key;
                    g_last_hovered_mirrored_uid = hov_uid;
                    g_custom_tooltip_active = true;
                    g_last_tooltip_refresh_ms = now_ms;
                    g_custom_tooltip_text_reapply = need_open ? 3u : static_cast<uint8_t>(g_custom_tooltip_text_reapply - 1u);
                }
            }
            return;
        }
    }

    // 6a1. Check mod-revealed unactivated (Grey) Abyss Nexus teleporter pads on hover.
    if (hov_key.type == kMapIconTypeLevelGimmick &&
        (hov_tex == kTexAbyssRuinsDisabled || hov_tex == kTexAbyssRuinsSkyDisabled)) {
        const bool same_hovered_icon =
            (hovered == g_last_hovered_mirrored_icon) &&
            (hov_tex == g_last_hovered_mirrored_tex) &&
            ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
            (hov_uid == g_last_hovered_mirrored_uid);
        const bool need_open = !same_hovered_icon || hov_tooltip_mode != kWorldMapTooltipModeChar;
        const bool need_text_reapply = !need_open && (g_custom_tooltip_text_reapply > 0);
        if (need_open || need_text_reapply) {
            const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
            RawPlayerState ps{};
            const bool have_player = seh_read_player_state(g_server_syms, ps) && ps.ready;
            TeleporterEntry tp{};
            tp.kind = (hov_tex == kTexAbyssRuinsSkyDisabled) ? TeleporterKind::SkyIsland : TeleporterKind::Field;
            tp.title = (hov_tex == kTexAbyssRuinsSkyDisabled) ? "Sky Island Abyss Nexus" : "Abyss Nexus";
            tp.x = hov_pos[0];
            tp.y = hov_pos[1];
            tp.z = hov_pos[2];
            if (const auto* tp_map = g_tp_tooltip_map_ptr.load(std::memory_order_acquire)) {
                const uint64_t tkey = (static_cast<uint64_t>(hov_key.lg_idx) << 32) | static_cast<uint64_t>(hov_key.scene_idx);
                const auto tit = tp_map->find(tkey);
                if (tit != tp_map->end()) {
                    tp = tit->second;
                }
            }
            const std::string desc = build_teleporter_map_tooltip_description(
                tp, lang,
                have_player ? ps.px : 0.0f, have_player ? ps.py : 0.0f, have_player ? ps.pz : 0.0f);
            if (seh_show_world_map_custom_tooltip(
                    g_server_syms, wm.obj, tp.title.c_str(), desc.c_str(), !need_open)) {
                g_last_hovered_mirrored_icon = hovered;
                g_last_hovered_mirrored_tex = hov_tex;
                g_last_hovered_mirrored_key = hov_key;
                g_last_hovered_mirrored_uid = hov_uid;
                g_custom_tooltip_active = true;
                g_last_tooltip_refresh_ms = now_ms;
                g_custom_tooltip_text_reapply = need_open ? 3u : static_cast<uint8_t>(g_custom_tooltip_text_reapply - 1u);
            }
        }
        return;
    }

    // 6b. Check in-place restyled undiscovered merchant icons on hover.
    // Let WorldMap's native left-hand NPC panel (wm+0x5E8, mode 3) open naturally and replace
    // its '???' title (+0x130) and body description (+0x160) in-place so the panel never flickers or closes.
    if (reveal_merchants && !g_restyled_unknown_merchants.empty()) {
        const RestyledUnknownMerchant* matched_m = nullptr;
        if (hov_npc_sched_idx != 0xFFFFFFFFu) {
            const auto mit = g_restyled_unknown_merchants.find(hov_npc_sched_idx);
            if (mit != g_restyled_unknown_merchants.end()) {
                matched_m = &mit->second;
            }
        }
        if (!matched_m) {
            for (const auto& kv : g_restyled_unknown_merchants) {
                if (kv.second.icon_ptr == hovered) {
                    matched_m = &kv.second;
                    break;
                }
            }
        }
        if (matched_m) {
            if (g_custom_tooltip_active) {
                clear_ui_tooltip_cache_on_ui_thread();
            }
            if (hov_tooltip_mode == kWorldMapTooltipModeNpc) {
                const bool same_npc_hover =
                    (hovered == g_last_hovered_mirrored_icon) &&
                    (hov_tex == g_last_hovered_mirrored_tex);
                if (!same_npc_hover) {
                    g_last_npc_tooltip_apply_count = 0;
                }
                // Apply on initial hover and once more on the next frame (after onRefresh settles),
                // then stop completely while hovering the same merchant to avoid per-frame layout work.
                if (g_last_npc_tooltip_apply_count < 2u) {
                    const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
                    RawPlayerState ps{};
                    const bool have_player = seh_read_player_state(g_server_syms, ps) && ps.ready;
                    std::string title;
                    std::string desc;
                    build_undiscovered_merchant_tooltip(
                        matched_m->localized_role,
                        matched_m->npc_name,
                        matched_m->category_hint,
                        lang,
                        have_player ? ps.px : 0.0f, have_player ? ps.py : 0.0f, have_player ? ps.pz : 0.0f,
                        matched_m->x, matched_m->y, matched_m->z,
                        title, desc);
                    if (seh_update_world_map_npc_tooltip_panel(
                            g_server_syms, wm.obj, matched_m->npc_sched_idx, title.c_str(), desc.c_str())) {
                        g_last_hovered_mirrored_icon = hovered;
                        g_last_hovered_mirrored_tex = hov_tex;
                        ++g_last_npc_tooltip_apply_count;
                    }
                }
            }
            return;
        }
    }

    // 6c. Check in-place restyled non-merchant undiscovered '?' icons (nodes/POIs/facilities/knowledge points) on hover.
    if (reveal_merchants && !g_restyled_unknown_pois.empty() &&
        hov_npc_sched_idx == 0xFFFFFFFFu && hov_is_discovered == 0u) {
        const uint64_t hov_stable_key = make_unknown_poi_stable_key(hov_node_idx, hov_key, hov_uid);
        const auto pit = g_restyled_unknown_pois.find(hov_stable_key);
        const RestyledUnknownPoi* matched_p = (pit != g_restyled_unknown_pois.end()) ? &pit->second : nullptr;
        if (matched_p) {
            const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
            RawPlayerState ps{};
            const bool have_player = seh_read_player_state(g_server_syms, ps) && ps.ready;
            std::string title;
            std::string desc;
            build_undiscovered_poi_tooltip(
                matched_p->localized_title,
                matched_p->localized_desc,
                matched_p->fallback_hint,
                lang,
                have_player ? ps.px : 0.0f, have_player ? ps.py : 0.0f, have_player ? ps.pz : 0.0f,
                matched_p->x, matched_p->y, matched_p->z,
                title, desc);
            if (matched_p->node_idx != 0xFFFFu) {
                if (g_custom_tooltip_active) {
                    clear_ui_tooltip_cache_on_ui_thread();
                }
                if (hov_tooltip_mode == kWorldMapTooltipModeNode) {
                    const bool same_poi_hover =
                        (hovered == g_last_hovered_mirrored_icon) &&
                        (hov_tex == g_last_hovered_mirrored_tex);
                    if (!same_poi_hover) {
                        g_last_poi_tooltip_apply_count = 0;
                    }
                    if (g_last_poi_tooltip_apply_count < 2u) {
                        if (seh_update_world_map_node_tooltip_panel(
                                g_server_syms, wm.obj, matched_p->node_idx, matched_p->parent_node_idx,
                                title.c_str(), desc.c_str())) {
                            g_last_hovered_mirrored_icon = hovered;
                            g_last_hovered_mirrored_tex = hov_tex;
                            ++g_last_poi_tooltip_apply_count;
                        }
                    }
                }
            } else if (hov_tooltip_mode == kWorldMapTooltipModeNone ||
                       hov_tooltip_mode == kWorldMapTooltipModeChar ||
                       hov_tooltip_mode == kWorldMapTooltipModeCleared) {
                const bool same_hovered_icon =
                    (hovered == g_last_hovered_mirrored_icon) &&
                    (hov_tex == g_last_hovered_mirrored_tex) &&
                    ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
                    (hov_uid == g_last_hovered_mirrored_uid);
                const bool need_open = !same_hovered_icon || hov_tooltip_mode != kWorldMapTooltipModeChar;
                const bool need_text_reapply = !need_open && (g_custom_tooltip_text_reapply > 0);
                if (need_open || need_text_reapply) {
                    if (seh_show_world_map_custom_tooltip(g_server_syms, wm.obj, title.c_str(), desc.c_str(), !need_open)) {
                        g_last_hovered_mirrored_icon = hovered;
                        g_last_hovered_mirrored_tex = hov_tex;
                        g_last_hovered_mirrored_key = hov_key;
                        g_last_hovered_mirrored_uid = hov_uid;
                        g_custom_tooltip_active = true;
                        g_last_tooltip_refresh_ms = now_ms;
                        g_custom_tooltip_text_reapply = need_open ? 3u : static_cast<uint8_t>(g_custom_tooltip_text_reapply - 1u);
                    }
                }
            }
            return;
        }
    }

    bool is_mirrored_hover = false;
    uint32_t matched_uid = 0u;
    if (mirror_enabled && is_mirrorable_minimap_texture(hov_tex)) {
        {
            std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
            for (const auto& e : g_mirrored_icons) {
                if (e.mirrored_on_wm && e.texture_id == hov_tex &&
                    ui_map_keys_equal(e.key, hov_key) && e.uid == hov_uid) {
                    is_mirrored_hover = true;
                    matched_uid = e.uid;
                    break;
                }
            }
        }
        if (!is_mirrored_hover &&
            (is_puzzle_gimmick_minimap_texture(hov_tex) ||
             hov_tex == kTexMapSignExclamation ||
             hov_tex == kTexMapSignUnknown)) {
            is_mirrored_hover = true;
            matched_uid = hov_uid;
        }
    }

    if (!is_mirrored_hover) {
        clear_ui_tooltip_cache_on_ui_thread();
        return;
    }

    const bool same_hovered_icon =
        (hovered == g_last_hovered_mirrored_icon) &&
        (hov_tex == g_last_hovered_mirrored_tex) &&
        ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
        (hov_uid == g_last_hovered_mirrored_uid);

    const bool need_open = !same_hovered_icon || hov_tooltip_mode != kWorldMapTooltipModeChar;
    const bool need_text_reapply = !need_open && (g_custom_tooltip_text_reapply > 0);
    if (need_open || need_text_reapply) {
        const auto lang = static_cast<UiLanguage>(g_ui_language_atomic.load(std::memory_order_acquire));
        std::string title;
        std::string desc;
        resolve_mirrored_icon_tooltip(
            g_server_syms, hov_tex, matched_uid, hov_key.lg_idx,
            hov_pos[0], hov_pos[1], hov_pos[2], lang, title, desc);
        if (seh_show_world_map_custom_tooltip(g_server_syms, wm.obj, title.c_str(), desc.c_str(), !need_open)) {
            g_last_hovered_mirrored_icon = hovered;
            g_last_hovered_mirrored_tex = hov_tex;
            g_last_hovered_mirrored_key = hov_key;
            g_last_hovered_mirrored_uid = hov_uid;
            g_custom_tooltip_active = true;
            g_last_tooltip_refresh_ms = now_ms;
            g_custom_tooltip_text_reapply = need_open ? 3u : static_cast<uint8_t>(g_custom_tooltip_text_reapply - 1u);
        }
    }
}

void __fastcall nax_qh_ui_frame_update_hook(void* self, float dt) {
    HookedUiFrameSlot* slot = find_hooked_ui_frame_slot(self);
    if (!slot) {
        return;
    }
    const uint64_t now_ms = GetTickCount64();
    if (now_ms < g_last_ui_vtable_sync_ms || (now_ms - g_last_ui_vtable_sync_ms) >= 2000u) {
        g_last_ui_vtable_sync_ms = now_ms;
        seh_sync_live_ui_frame_vtable_slots(slot);
    }
    const FnUiMapUpdate orig_upd = seh_resolve_live_ui_frame_update_fn(slot);
    if (orig_upd) {
        orig_upd(self, dt);
    }
    if (self != g_active_ui_frame_obj.load(std::memory_order_acquire)) {
        return;
    }
    slot->last_tick_ms.store(now_ms, std::memory_order_release);
    try {
        run_ui_thread_map_tick(now_ms);
    } catch (...) {
    }
}

struct UiFrameControlProbe {
    void* obj = nullptr;
    bool chained_from_other_asi = false;
    uintptr_t* orig_vt = nullptr;
    uintptr_t orig_rtti_col = 0;
    size_t slot_count = 0;
    size_t hooked_slot = kUiMapVtableSlotUpdate;
    FnUiMapUpdate orig_update = nullptr;
    char rtti_name[96] = {};
};

bool seh_enumerate_ui_map_roots(const ResolvedQuestSymbols& syms, void** out_roots, size_t max_roots, size_t& out_count) noexcept {
    out_count = 0;
    if (!syms.g_ui_map_managers || !out_roots || max_roots == 0) {
        return false;
    }
    __try {
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(syms.g_ui_map_managers + 0x00);
        const uint32_t cap = *reinterpret_cast<const uint32_t*>(syms.g_ui_map_managers + 0x04);
        const auto* tbl = *reinterpret_cast<const uint8_t* const*>(syms.g_ui_map_managers + 0x18);
        if (cnt == 0 || cap == 0 || cap > 256u || !tbl) {
            return false;
        }
        for (uint32_t i = 0; i < cap && out_count < max_roots; ++i) {
            const uint8_t* entry = tbl + static_cast<size_t>(i) * 0x20u;
            void* const* pp = *reinterpret_cast<void* const* const*>(entry + 0x18);
            if (!pp) continue;
            void* root = *pp;
            if (!root) continue;
            bool dup = false;
            for (size_t j = 0; j < out_count; ++j) {
                if (out_roots[j] == root) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                out_roots[out_count++] = root;
            }
        }
        return out_count > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

void seh_read_rtti_class_name(const ResolvedQuestSymbols& syms, uintptr_t col_va, char* out_buf, size_t buf_sz) noexcept {
    if (!out_buf || buf_sz == 0) return;
    out_buf[0] = '\0';
    if (!is_in_module(col_va, syms.module_base, syms.image_size)) return;
    __try {
        const auto* col = reinterpret_cast<const uint32_t*>(col_va);
        if (col[0] != 1u) return;
        const uint32_t td_rva = col[3];
        const uintptr_t name_va = syms.module_base + static_cast<uintptr_t>(td_rva) + 0x10u;
        if (!is_in_module(name_va, syms.module_base, syms.image_size)) return;
        const char* s = reinterpret_cast<const char*>(name_va);
        size_t n = 0;
        while (n + 1 < buf_sz && s[n] != '\0' && static_cast<unsigned char>(s[n]) >= 0x20u && static_cast<unsigned char>(s[n]) < 0x7Fu) {
            out_buf[n] = s[n];
            ++n;
        }
        out_buf[n] = '\0';
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
    }
}

bool seh_is_control_in_ui_root_managers(const ResolvedQuestSymbols& syms, void* target_ctrl) noexcept {
    if (!target_ctrl || !syms.g_game_client) {
        return false;
    }
    __try {
        // Verified in CrimsonDesert.exe (0xC88F83/0xC891F4 + 0xABC8AB + 0x424A2A3 + 0x3AAF9F5):
        // (*g_game_client) + 0x20 -> world_sys + 0x12E0 -> UISystem (+0x78/+0x80 ui_ctx array)
        // -> ui_ctx (+0x30EB8/+0x30EC0 ui_scene array) -> scene + 0xA0 -> +0x28 -> UIControlRootManager.
        const auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) return false;
        const auto* world_sys = *reinterpret_cast<const uint8_t* const*>(game_client + 0x20);
        if (!world_sys) return false;
        const auto* ui_sys = *reinterpret_cast<const uint8_t* const*>(world_sys + 0x12E0);
        if (!ui_sys) return false;
        const auto* const* ctx_arr = *reinterpret_cast<const uint8_t* const* const*>(ui_sys + 0x78);
        const uint32_t ctx_cnt = *reinterpret_cast<const uint32_t*>(ui_sys + 0x80);
        if (!ctx_arr || ctx_cnt == 0 || ctx_cnt > 16u) return false;

        static constexpr size_t kArrOffsets[3] = {0x58, 0x48, 0x18};
        for (uint32_t c = 0; c < ctx_cnt; ++c) {
            const uint8_t* ui_ctx = ctx_arr[c];
            if (!ui_ctx) continue;
            const auto* const* scenes = *reinterpret_cast<const uint8_t* const* const*>(ui_ctx + 0x30EB8);
            const uint32_t scene_cnt = *reinterpret_cast<const uint32_t*>(ui_ctx + 0x30EC0);
            if (!scenes || scene_cnt == 0 || scene_cnt > 32u) continue;
            for (uint32_t s = 0; s < scene_cnt; ++s) {
                const uint8_t* scene = scenes[s];
                if (!scene) continue;
                const uint8_t* a0 = *reinterpret_cast<const uint8_t* const*>(scene + 0xA0);
                if (!a0) continue;
                const uint8_t* mgr = *reinterpret_cast<const uint8_t* const*>(a0 + 0x28);
                if (!mgr) continue;
                for (size_t a = 0; a < 3; ++a) {
                    const size_t off = kArrOffsets[a];
                    void* const* arr = *reinterpret_cast<void* const* const*>(mgr + off);
                    const uint32_t cnt = *reinterpret_cast<const uint32_t*>(mgr + off + 8);
                    if (!arr || cnt == 0 || cnt > 512u) continue;
                    for (uint32_t i = 0; i < cnt; ++i) {
                        if (arr[i] == target_ctrl) {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct UiFrameProbeDiag {
    const void* world_sys = nullptr;
    const void* ui_sys = nullptr;
    const void* singleton_obj = nullptr;
    const void* singleton_vt = nullptr;
    size_t singleton_slots = 0;
    const char* singleton_reject = "ok";
    char singleton_rtti[96] = {};
    uint32_t ctx_cnt = 0;
    uint32_t active_mgrs = 0;
    uint32_t scanned_ctrls = 0;
};

void* seh_read_ui_frame_singleton(const ResolvedQuestSymbols& syms) noexcept {
    if (!syms.g_game_client || syms.world_sys_ui_frame_obj_offset == 0 || syms.ui_frame_vtable_slot == 0) {
        return nullptr;
    }
    __try {
        const auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) return nullptr;
        const auto* world_sys = *reinterpret_cast<const uint8_t* const*>(game_client + 0x20);
        if (!world_sys) return nullptr;
        return *reinterpret_cast<void* const*>(world_sys + syms.world_sys_ui_frame_obj_offset);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool seh_is_tracked_ui_frame_obj_alive(const ResolvedQuestSymbols& syms, void* target_obj) noexcept {
    if (!target_obj) {
        return false;
    }
    void* singleton = seh_read_ui_frame_singleton(syms);
    if (singleton && singleton == target_obj) {
        return true;
    }
    return seh_is_control_in_ui_root_managers(syms, target_obj);
}

bool seh_try_read_uptr(const uintptr_t* ptr, uintptr_t& out_val) noexcept {
    out_val = 0;
    if (!ptr) {
        return false;
    }
    __try {
        out_val = *ptr;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_val = 0;
        return false;
    }
}

// Primary zero-code-patch UI-thread frame target: permanent engine singleton called unconditionally
// on every frame immediately AFTER UISystem::update (WorldMap::update and MiniMap::update) on the
// exact main/UI thread via (*g_game_client + 0x20) + world_sys_ui_frame_obj_offset -> vtable[slot](self, dt).
bool seh_probe_ui_frame_singleton(const ResolvedQuestSymbols& syms,
    const LiveUiMapTarget& wm, const LiveUiMapTarget& mm,
    void* avoid_obj, UiFrameControlProbe& out, UiFrameProbeDiag* diag = nullptr) noexcept {
    out = UiFrameControlProbe{};
    if (!syms.g_game_client || syms.world_sys_ui_frame_obj_offset == 0 ||
        syms.ui_frame_vtable_slot == 0 || syms.ui_frame_vtable_slot >= kMaxVtableSlots) {
        if (diag) diag->singleton_reject = "aob_missing";
        return false;
    }
    __try {
        void* obj = seh_read_ui_frame_singleton(syms);
        if (diag) diag->singleton_obj = obj;
        if (!obj || obj == avoid_obj) {
            if (diag) diag->singleton_reject = obj ? "avoided" : "null_obj";
            return false;
        }
        auto* vt = *reinterpret_cast<uintptr_t**>(obj);
        if (diag) diag->singleton_vt = vt;
        const uintptr_t vt_va = reinterpret_cast<uintptr_t>(vt);
        if (!vt || vt_va < sizeof(uintptr_t)) {
            if (diag) diag->singleton_reject = "null_vt";
            return false;
        }
        if (!is_non_map_ui_frame_candidate(obj, vt, wm.obj, wm.vt, mm.obj, mm.vt)) {
            if (diag) diag->singleton_reject = "map_candidate";
            return false;
        }
        const size_t target_slot = syms.ui_frame_vtable_slot;
        const bool vt_in_exe =
            is_in_module(vt_va, syms.module_base, syms.image_size) &&
            is_in_module(vt_va + (target_slot + 1) * sizeof(uintptr_t) - 1, syms.module_base, syms.image_size);
        if (!vt_in_exe && find_hooked_ui_frame_slot(obj) != nullptr) {
            if (diag) diag->singleton_reject = "already_chained";
            return false;
        }
        // Engine classes outside uiCommonScript are compiled without MSVC RTTI (/GR-); read vt[-1]
        // safely and reject map RTTI names only when valid RTTI metadata is present (WorldMap and
        // MiniMap both carry valid sig==1 MSVC RTTI, so a non-RTTI singleton can never be a map root).
        uintptr_t orig_rtti_col = 0;
        seh_try_read_uptr(vt - 1, orig_rtti_col);
        char rtti_name[96] = {};
        if (is_in_module(orig_rtti_col, syms.module_base, syms.image_size)) {
            seh_read_rtti_class_name(syms, orig_rtti_col, rtti_name, sizeof(rtti_name));
        }
        if (diag) {
            std::memcpy(diag->singleton_rtti, rtti_name, sizeof(diag->singleton_rtti));
        }
        if (rtti_name[0] != '\0' && is_forbidden_map_rtti_name(rtti_name)) {
            if (diag) diag->singleton_reject = "forbidden_rtti";
            return false;
        }
        const uintptr_t fn_upd = vt[target_slot];
        if (fn_upd == reinterpret_cast<uintptr_t>(&nax_qh_ui_frame_update_hook) ||
            (!is_in_range(fn_upd, syms.code_base, syms.code_size) && !is_executable_code_ptr(fn_upd))) {
            if (diag) diag->singleton_reject = "bad_fn_ptr";
            return false;
        }
        size_t exe_code_slots = 0;
        const size_t count = count_ui_map_vtable_slots(
            vt, kMaxVtableSlots,
            [&](uintptr_t entry) noexcept { return is_in_range(entry, syms.code_base, syms.code_size); },
            [&](uintptr_t entry) noexcept { return is_executable_code_ptr(entry); },
            exe_code_slots);
        if (diag) diag->singleton_slots = count;
        if (count <= target_slot) {
            if (diag) diag->singleton_reject = "too_few_slots";
            return false;
        }
        out.obj = obj;
        out.chained_from_other_asi = !vt_in_exe;
        out.orig_vt = vt;
        out.orig_rtti_col = orig_rtti_col;
        out.slot_count = count;
        out.hooked_slot = target_slot;
        out.orig_update = reinterpret_cast<FnUiMapUpdate>(fn_upd);
        if (rtti_name[0] != '\0') {
            std::memcpy(out.rtti_name, rtti_name, sizeof(out.rtti_name));
        } else {
            static constexpr char kNonRttiLabel[] = "<non-rtti-post-ui-singleton>";
            std::memcpy(out.rtti_name, kNonRttiLabel, sizeof(kNonRttiLabel));
        }
        if (diag) diag->singleton_reject = "ok";
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = UiFrameControlProbe{};
        if (diag) diag->singleton_reject = "seh";
        return false;
    }
}

// Finds an active non-map UIGamePlayControlRoot* inside UIControlRootManager (+0x58 always-tick
// array first, preferring the manager that hosts WorldMap/MiniMap and scanning from end to start
// so it executes AFTER WorldMap::update on the UI thread).
// Never selects WorldMap or MiniMap so their vtable pointers stay permanently untouched.
bool seh_find_non_map_ui_frame_control(const ResolvedQuestSymbols& syms,
    const LiveUiMapTarget& wm, const LiveUiMapTarget& mm,
    void* avoid_ctrl, UiFrameControlProbe& out, UiFrameProbeDiag* diag = nullptr) noexcept {
    out = UiFrameControlProbe{};
    if (diag) {
        diag->world_sys = nullptr;
        diag->ui_sys = nullptr;
        diag->ctx_cnt = 0;
        diag->active_mgrs = 0;
        diag->scanned_ctrls = 0;
    }
    if (!syms.g_game_client) {
        return false;
    }
    __try {
        const auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) return false;
        const auto* world_sys = *reinterpret_cast<const uint8_t* const*>(game_client + 0x20);
        if (diag) diag->world_sys = world_sys;
        if (!world_sys) return false;
        const auto* ui_sys = *reinterpret_cast<const uint8_t* const*>(world_sys + 0x12E0);
        if (diag) diag->ui_sys = ui_sys;
        if (!ui_sys) return false;
        const auto* const* ctx_arr = *reinterpret_cast<const uint8_t* const* const*>(ui_sys + 0x78);
        const uint32_t ctx_cnt = *reinterpret_cast<const uint32_t*>(ui_sys + 0x80);
        if (diag) diag->ctx_cnt = ctx_cnt;
        if (!ctx_arr || ctx_cnt == 0 || ctx_cnt > 16u) return false;

        auto mgr_contains_map_root = [&](const uint8_t* mgr) noexcept -> bool {
            static constexpr size_t kOffsets[3] = {0x58, 0x48, 0x18};
            for (size_t k = 0; k < 3; ++k) {
                void* const* arr = *reinterpret_cast<void* const* const*>(mgr + kOffsets[k]);
                const uint32_t cnt = *reinterpret_cast<const uint32_t*>(mgr + kOffsets[k] + 8);
                if (!arr || cnt == 0 || cnt > 512u) continue;
                for (uint32_t i = 0; i < cnt; ++i) {
                    if ((wm.obj && arr[i] == wm.obj) || (mm.obj && arr[i] == mm.obj)) {
                        return true;
                    }
                }
            }
            return false;
        };

        auto try_probe_ctrl = [&](void* ctrl, bool check_vis) noexcept -> bool {
            if (!ctrl || ctrl == avoid_ctrl) {
                return false;
            }
            const auto* cb = reinterpret_cast<const uint8_t*>(ctrl);
            const auto* wrap = *reinterpret_cast<const uint8_t* const*>(cb + 0x08);
            if (!wrap || (wrap[0xBB] & 0x20u) == 0u) {
                return false;
            }
            const uint16_t slot_idx = *reinterpret_cast<const uint16_t*>(wrap + 0x8A);
            if (slot_idx == 0xFFFFu) {
                return false;
            }
            const auto* ctrl_scene = *reinterpret_cast<const uint8_t* const*>(wrap + 0x58);
            if (!ctrl_scene) return false;
            const auto* scene_panel = *reinterpret_cast<const uint8_t* const*>(ctrl_scene + 0xB0);
            if (!scene_panel) return false;
            const auto* slot_tbl = *reinterpret_cast<const uint8_t* const*>(scene_panel + 0xB8);
            if (!slot_tbl) return false;
            const uint32_t slot_cnt = *reinterpret_cast<const uint32_t*>(slot_tbl + 0x08);
            void* const* slot_arr = *reinterpret_cast<void* const* const*>(slot_tbl + 0x00);
            if (!slot_arr || slot_idx >= slot_cnt || slot_arr[slot_idx] == nullptr) {
                return false;
            }
            if (check_vis && ((wrap[0xB8] & 0x60u) != 0x40u)) {
                return false;
            }

            auto* vt = *reinterpret_cast<uintptr_t**>(ctrl);
            const uintptr_t vt_va = reinterpret_cast<uintptr_t>(vt);
            if (!vt || vt_va < sizeof(uintptr_t)) {
                return false;
            }
            if (!is_non_map_ui_frame_candidate(ctrl, vt, wm.obj, wm.vt, mm.obj, mm.vt)) {
                return false;
            }
            const bool vt_in_exe =
                is_in_module(vt_va - sizeof(uintptr_t), syms.module_base, syms.image_size) &&
                is_in_module(vt_va + (kUiMapVtableSlotUpdate + 1) * sizeof(uintptr_t) - 1, syms.module_base, syms.image_size);
            if (!is_in_module(vt[-1], syms.module_base, syms.image_size)) {
                return false;
            }
            // Never hook a control that is already tracked in g_ui_frame_slots with a non-EXE vtable
            // (a sibling mod may have cloned our vtable and wrapped slot 36 -> re-hooking would recurse).
            if (!vt_in_exe && find_hooked_ui_frame_slot(ctrl) != nullptr) {
                return false;
            }
            // Unconditionally reject WorldMap, MiniMap, UIMapManager, and unreadable RTTI names even if
            // MiniMap was transiently absent from g_ui_map_managers.
            char rtti_name[96] = {};
            seh_read_rtti_class_name(syms, vt[-1], rtti_name, sizeof(rtti_name));
            if (is_forbidden_map_rtti_name(rtti_name)) {
                return false;
            }
            const uintptr_t fn_upd = vt[kUiMapVtableSlotUpdate];
            if (fn_upd == reinterpret_cast<uintptr_t>(&nax_qh_ui_frame_update_hook) ||
                (!is_in_range(fn_upd, syms.code_base, syms.code_size) && !is_executable_code_ptr(fn_upd))) {
                return false;
            }
            size_t exe_code_slots = 0;
            const size_t count = count_ui_map_vtable_slots(
                vt, kMaxVtableSlots,
                [&](uintptr_t entry) noexcept { return is_in_range(entry, syms.code_base, syms.code_size); },
                [&](uintptr_t entry) noexcept { return is_executable_code_ptr(entry); },
                exe_code_slots);
            if (count <= kUiMapVtableSlotUpdate || exe_code_slots < 20u) {
                return false;
            }

            out.obj = ctrl;
            out.chained_from_other_asi = !vt_in_exe;
            out.orig_vt = vt;
            out.orig_rtti_col = vt[-1];
            out.slot_count = count;
            out.hooked_slot = kUiMapVtableSlotUpdate;
            out.orig_update = reinterpret_cast<FnUiMapUpdate>(fn_upd);
            std::memcpy(out.rtti_name, rtti_name, sizeof(out.rtti_name));
            return true;
        };

        // Pass 0: +0x58 on the manager hosting WorldMap/MiniMap (same UIControlRootManager tick).
        // Pass 1: +0x58 on any other active manager (unconditional slot 36 update).
        // Pass 2/3: +0x48 and +0x18 visible controls as fallback.
        static constexpr size_t kArrOffsets[4] = {0x58, 0x58, 0x48, 0x18};
        static constexpr bool kCheckVis[4] = {false, false, true, true};
        static constexpr bool kRequireMapMgr[4] = {true, false, false, false};
        for (size_t pass = 0; pass < 4; ++pass) {
            for (uint32_t c = 0; c < ctx_cnt; ++c) {
                const uint8_t* ui_ctx = ctx_arr[c];
                // Match runtime guards in 0x424A2AD and 0x3AAF979/0x3AAF9EF so we never pick a skipped ui_ctx.
                if (!ui_ctx || ui_ctx[0x31384] == 1u || ui_ctx[0x313F9] == 0u || ui_ctx[0x313FD] != 0u) {
                    continue;
                }
                const auto* const* scenes = *reinterpret_cast<const uint8_t* const* const*>(ui_ctx + 0x30EB8);
                const uint32_t scene_cnt = *reinterpret_cast<const uint32_t*>(ui_ctx + 0x30EC0);
                if (!scenes || scene_cnt == 0 || scene_cnt > 32u) continue;
                for (uint32_t s = 0; s < scene_cnt; ++s) {
                    const uint8_t* scene = scenes[s];
                    if (!scene) continue;
                    const uint8_t* a0 = *reinterpret_cast<const uint8_t* const*>(scene + 0xA0);
                    if (!a0) continue;
                    const uint8_t* mgr = *reinterpret_cast<const uint8_t* const*>(a0 + 0x28);
                    // Match runtime guards in 0x3AAFA3F (mgr[0x280] == 0) and 0x4261996 (mgr[0x283] != 0).
                    if (!mgr || mgr[0x280] != 0u || mgr[0x283] == 0u) continue;
                    if (pass == 0 && diag) ++diag->active_mgrs;
                    if (kRequireMapMgr[pass] && !mgr_contains_map_root(mgr)) continue;
                    if (kCheckVis[pass] && (mgr[0x262] == 0u || mgr[0x277] != 0u)) continue;
                    void* const* arr = *reinterpret_cast<void* const* const*>(mgr + kArrOffsets[pass]);
                    const uint32_t cnt = *reinterpret_cast<const uint32_t*>(mgr + kArrOffsets[pass] + 8);
                    if (!arr || cnt == 0 || cnt > 512u) continue;
                    for (uint32_t idx = cnt; idx > 0; --idx) {
                        if (diag) ++diag->scanned_ctrls;
                        if (try_probe_ctrl(arr[idx - 1], kCheckVis[pass])) {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = UiFrameControlProbe{};
        return false;
    }
}

bool seh_install_ui_frame_vtable(const UiFrameControlProbe& probe, uintptr_t* dest_storage) noexcept {
    if (!probe.obj || !probe.orig_vt || !dest_storage || probe.hooked_slot >= probe.slot_count) {
        return false;
    }
    __try {
        dest_storage[0] = probe.orig_rtti_col;
        std::memcpy(dest_storage + 1, probe.orig_vt, probe.slot_count * sizeof(uintptr_t));
        dest_storage[1 + probe.hooked_slot] = reinterpret_cast<uintptr_t>(&nax_qh_ui_frame_update_hook);
        dest_storage[1 + probe.slot_count] = 0;
        void* prev = InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID*>(probe.obj),
            reinterpret_cast<PVOID>(dest_storage + 1),
            reinterpret_cast<PVOID>(probe.orig_vt));
        return prev == reinterpret_cast<PVOID>(probe.orig_vt);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t* seh_read_obj_vtable(void* obj) noexcept {
    if (!obj) return nullptr;
    __try {
        return *reinterpret_cast<uintptr_t**>(obj);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void seh_cas_restore_vtable(void* obj, uintptr_t* orig_vt, uintptr_t* expected_vt) noexcept {
    if (!obj || !orig_vt || !expected_vt) return;
    __try {
        InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID*>(obj),
            reinterpret_cast<PVOID>(orig_vt),
            reinterpret_cast<PVOID>(expected_vt));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool seh_read_knowledge_info_meta(const InfoMgrView& kn_view, uint32_t kn_idx,
    uint32_t& out_key, const uint8_t*& out_name_obj, uint16_t& out_chip_id,
    const uint8_t*& out_loc_title, const uint8_t*& out_loc_desc, uint16_t& out_group_idx) noexcept {
    out_key = 0;
    out_name_obj = nullptr;
    out_chip_id = 0xFFFFu;
    out_loc_title = nullptr;
    out_loc_desc = nullptr;
    out_group_idx = 0xFFFFu;
    const uint8_t* kip = nullptr;
    if (!seh_read_info_entry(kn_view, kn_idx, out_key, out_name_obj, kip)) {
        return false;
    }
    __try {
        // Verified live on Knowledge_Visione_Chip_*: +0x16 = VisioneMemoryKey/chip id,
        // +0x88/+0x90 = KnowledgeGroup index vector, +0x98 -> +0xA8 title loc, +0xC8 desc loc.
        out_chip_id = *reinterpret_cast<const uint16_t*>(kip + 0x16);
        const auto* grp_arr = *reinterpret_cast<const uint16_t* const*>(kip + 0x88);
        const uint32_t grp_cnt = *reinterpret_cast<const uint32_t*>(kip + 0x90);
        if (grp_arr && grp_cnt > 0 && grp_cnt <= 32u) {
            out_group_idx = grp_arr[0];
        }
        const auto* detail_ptr = *reinterpret_cast<const uint8_t* const*>(kip + 0x98);
        if (detail_ptr) {
            out_loc_title = *reinterpret_cast<const uint8_t* const*>(detail_ptr + 0xA8);
            out_loc_desc = *reinterpret_cast<const uint8_t* const*>(detail_ptr + 0xC8);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_knowledge_group_loc(const InfoMgrView& kg_view, uint16_t kg_idx,
    const uint8_t*& out_name_obj, const uint8_t*& out_loc_title) noexcept {
    out_name_obj = nullptr;
    out_loc_title = nullptr;
    uint32_t kkey = 0;
    const uint8_t* kgip = nullptr;
    if (!seh_read_info_entry(kg_view, kg_idx, kkey, out_name_obj, kgip)) {
        return false;
    }
    __try {
        out_loc_title = *reinterpret_cast<const uint8_t* const*>(kgip + 0x20);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_level_gimmick_map_icons(const uint8_t* info_ptr,
    uint16_t& out_tex18, uint16_t& out_tex1e) noexcept {
    out_tex18 = 0xFFFFu;
    out_tex1e = 0xFFFFu;
    if (!info_ptr) return false;
    __try {
        // LevelGimmickSceneObjectInfo: +0x18 = _mapIconTextureInfo, +0x1E = _overAbyssMapIconTextureInfo.
        out_tex18 = *reinterpret_cast<const uint16_t*>(info_ptr + 0x18);
        out_tex1e = *reinterpret_cast<const uint16_t*>(info_ptr + 0x1E);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_tex18 = 0xFFFFu;
        out_tex1e = 0xFFFFu;
        return false;
    }
}

bool seh_write_level_gimmick_map_icons(uint8_t* info_ptr,
    uint16_t tex18, uint16_t tex1e) noexcept {
    if (!info_ptr) return false;
    __try {
        *reinterpret_cast<uint16_t*>(info_ptr + 0x18) = tex18;
        *reinterpret_cast<uint16_t*>(info_ptr + 0x1E) = tex1e;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_level_gimmick_scene_array(const InfoMgrView& lg_view, uint32_t lg_idx,
    const uint8_t*& out_arr, uint32_t& out_cnt) noexcept {
    out_arr = nullptr;
    out_cnt = 0;
    uint32_t lkey = 0;
    const uint8_t* lnp = nullptr;
    const uint8_t* lip = nullptr;
    if (!seh_read_info_entry(lg_view, lg_idx, lkey, lnp, lip)) {
        return false;
    }
    __try {
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(lip + 0x50);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(lip + 0x58);
        if (!arr || cnt == 0 || cnt > 4096u) return false;
        out_arr = arr;
        out_cnt = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_arr = nullptr;
        out_cnt = 0;
        return false;
    }
}

bool seh_read_level_gimmick_teleporter_icons(const uint8_t* info_ptr,
    uint8_t& out_vis0b, uint16_t& out_tex16, uint16_t& out_tex18, uint16_t& out_tex1e, uint16_t& out_tex20) noexcept {
    out_vis0b = 1;
    out_tex16 = out_tex18 = out_tex1e = out_tex20 = 0xFFFFu;
    if (!info_ptr) return false;
    __try {
        out_vis0b = info_ptr[0x0B];
        out_tex16 = *reinterpret_cast<const uint16_t*>(info_ptr + 0x16);
        out_tex18 = *reinterpret_cast<const uint16_t*>(info_ptr + 0x18);
        out_tex1e = *reinterpret_cast<const uint16_t*>(info_ptr + 0x1E);
        out_tex20 = *reinterpret_cast<const uint16_t*>(info_ptr + 0x20);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_level_gimmick_teleporter_entry(const uint8_t* arr, uint32_t idx,
    float& out_x, float& out_y, float& out_z, uint32_t& out_b4, uint16_t& out_gim_idx) noexcept {
    out_x = out_y = out_z = 0.0f;
    out_b4 = 0;
    out_gim_idx = 0xFFFFu;
    if (!arr) return false;
    __try {
        const uint8_t* e = arr + static_cast<size_t>(idx) * kLevelGimmickSceneStride;
        out_x = *reinterpret_cast<const float*>(e + 0x64);
        out_y = *reinterpret_cast<const float*>(e + 0x68);
        out_z = *reinterpret_cast<const float*>(e + 0x6C);
        out_b4 = *reinterpret_cast<const uint32_t*>(e + 0xB4);
        out_gim_idx = *reinterpret_cast<const uint16_t*>(e + 0xB8);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_gimmick_sys_idx(const InfoMgrView& gimmicks, uint16_t gim_idx, uint16_t& out_sys_idx) noexcept {
    out_sys_idx = 0xFFFFu;
    uint32_t gkey = 0;
    const uint8_t* gnp = nullptr;
    const uint8_t* gip = nullptr;
    if (!seh_read_info_entry(gimmicks, gim_idx, gkey, gnp, gip)) {
        return false;
    }
    __try {
        out_sys_idx = *reinterpret_cast<const uint16_t*>(gip + 0x2D8);
        return out_sys_idx != 0xFFFFu;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_sys_idx = 0xFFFFu;
        return false;
    }
}

bool seh_read_sys_gimmick_kn_table(const InfoMgrView& sys_mgr, uint16_t sys_idx,
    const uint8_t*& out_arr, uint32_t& out_cnt) noexcept {
    out_arr = nullptr;
    out_cnt = 0;
    uint32_t skey = 0;
    const uint8_t* snp = nullptr;
    const uint8_t* sip = nullptr;
    if (!seh_read_info_entry(sys_mgr, sys_idx, skey, snp, sip)) {
        return false;
    }
    __try {
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(sip + 0x120);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(sip + 0x128);
        if (!arr || cnt == 0 || cnt > 16384u) return false;
        out_arr = arr;
        out_cnt = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_arr = nullptr;
        out_cnt = 0;
        return false;
    }
}

bool seh_read_sys_gimmick_kn_entry(const uint8_t* arr, uint32_t idx,
    uint32_t& out_b4, uint16_t& out_kn_idx, uint32_t& out_req_lvl) noexcept {
    out_b4 = 0;
    out_kn_idx = 0xFFFFu;
    out_req_lvl = 1;
    if (!arr) return false;
    __try {
        const uint8_t* e = arr + static_cast<size_t>(idx) * 0x28u;
        out_b4 = *reinterpret_cast<const uint32_t*>(e + 0x00);
        out_kn_idx = *reinterpret_cast<const uint16_t*>(e + 0x08);
        out_req_lvl = *reinterpret_cast<const uint32_t*>(e + 0x0C);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_node_pos(const InfoMgrView& nodes, uint32_t node_idx,
    const uint8_t*& out_name_obj, float& out_x, float& out_y, float& out_z) noexcept {
    out_name_obj = nullptr;
    out_x = out_y = out_z = 0.0f;
    uint32_t nkey = 0;
    const uint8_t* nip = nullptr;
    if (!seh_read_info_entry(nodes, node_idx, nkey, out_name_obj, nip)) {
        return false;
    }
    __try {
        out_x = *reinterpret_cast<const float*>(nip + 0x34);
        out_y = *reinterpret_cast<const float*>(nip + 0x38);
        out_z = *reinterpret_cast<const float*>(nip + 0x3C);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_level_gimmick_scene_entry(const uint8_t* arr, uint32_t idx,
    float& out_x, float& out_y, float& out_z, uint16_t& out_chip_id) noexcept {
    out_x = out_y = out_z = 0.0f;
    out_chip_id = 0xFFFFu;
    if (!arr) return false;
    __try {
        const uint8_t* e = arr + static_cast<size_t>(idx) * kLevelGimmickSceneStride;
        out_x = *reinterpret_cast<const float*>(e + 0x64);
        out_y = *reinterpret_cast<const float*>(e + 0x68);
        out_z = *reinterpret_cast<const float*>(e + 0x6C);
        out_chip_id = *reinterpret_cast<const uint16_t*>(e + 0xBA);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Lookup helper for BlackSpace 0x100-byte-bucket open hash maps inside NPCScheduleManager (0x0190B2A4..0x0190B31C).
const uint8_t* seh_lookup_nsm_hashmap(const uint8_t* nsm, size_t map_base_off, uint32_t key) noexcept {
    __try {
        if (!nsm) return nullptr;
        const uint32_t bucket_cnt = *reinterpret_cast<const uint32_t*>(nsm + map_base_off);
        const uint32_t total_cnt = *reinterpret_cast<const uint32_t*>(nsm + map_base_off + 0x04);
        if (bucket_cnt == 0 || total_cnt == 0 || bucket_cnt > 100000u || total_cnt > 262144u) return nullptr;
        const auto* buckets = *reinterpret_cast<const uint8_t* const*>(nsm + map_base_off + 0x10);
        const auto* nodes = *reinterpret_cast<const uint8_t* const* const*>(nsm + map_base_off + 0x18);
        if (!buckets || !nodes) return nullptr;

        const uint8_t* bucket = buckets + static_cast<size_t>(key % bucket_cnt) * 0x100u;
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(bucket);
        if (cnt == 0 || cnt > 31u) return nullptr;

        for (uint32_t i = 0; i < cnt; ++i) {
            const uint32_t slot_hash = *reinterpret_cast<const uint32_t*>(bucket + 8u + static_cast<size_t>(i) * 8u);
            if (slot_hash != key) continue;
            const uint32_t node_idx = *reinterpret_cast<const uint32_t*>(bucket + 12u + static_cast<size_t>(i) * 8u);
            if (node_idx >= total_cnt + 1024u) continue;
            const uint8_t* node = nodes[node_idx];
            if (!node) continue;
            if (*reinterpret_cast<const uint32_t*>(node + 0x04) == key) {
                return node + 0x08;
            }
        }
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool seh_resolve_npc_schedule_coord(void** g_world_mgr, uint32_t e8_key,
    float& out_x, float& out_y, float& out_z) noexcept {
    out_x = out_y = out_z = 0.0f;
    if (!g_world_mgr || e8_key == 0) return false;
    __try {
        const auto* world_mgr = reinterpret_cast<const uint8_t*>(*g_world_mgr);
        if (!world_mgr) return false;
        const auto* nsm = *reinterpret_cast<const uint8_t* const*>(world_mgr + 0x40);
        if (!nsm) return false;

        // Hop 1: NPCScheduleManager +0x30 maps MissionStaticInfo+0xE8 key -> uint32_t schedule id.
        const uint8_t* val2 = seh_lookup_nsm_hashmap(nsm, 0x30u, e8_key);
        if (!val2) return false;
        const uint32_t sched_id = *reinterpret_cast<const uint32_t*>(val2);
        if (sched_id == 0) return false;

        // Hop 2: NPCScheduleManager +0x10 maps schedule id -> schedule entry with world (x, y, z) at +0x54.
        const uint8_t* val1 = seh_lookup_nsm_hashmap(nsm, 0x10u, sched_id);
        if (!val1) return false;
        out_x = *reinterpret_cast<const float*>(val1 + 0x54);
        out_y = *reinterpret_cast<const float*>(val1 + 0x58);
        out_z = *reinterpret_cast<const float*>(val1 + 0x5C);
        return is_coord_nonzero(out_x, out_y, out_z);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_x = out_y = out_z = 0.0f;
        return false;
    }
}

bool seh_lookup_nsm_schedule_pos(
    void* const* g_world_mgr,
    uint32_t sched_key,
    float& out_x,
    float& out_y,
    float& out_z) noexcept {
    out_x = out_y = out_z = 0.0f;
    if (!g_world_mgr || sched_key == 0) {
        return false;
    }
    __try {
        const auto* world_mgr = reinterpret_cast<const uint8_t*>(*g_world_mgr);
        if (!world_mgr) return false;
        const auto* nsm = *reinterpret_cast<const uint8_t* const*>(world_mgr + 0x40);
        if (!nsm) return false;
        const uint8_t* val1 = seh_lookup_nsm_hashmap(nsm, 0x10u, sched_key);
        if (!val1) return false;
        out_x = *reinterpret_cast<const float*>(val1 + 0x54);
        out_y = *reinterpret_cast<const float*>(val1 + 0x58);
        out_z = *reinterpret_cast<const float*>(val1 + 0x5C);
        return is_coord_nonzero(out_x, out_y, out_z);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_x = out_y = out_z = 0.0f;
        return false;
    }
}

bool seh_read_ptr_safe(const uint8_t* addr, const uint8_t*& out_ptr) noexcept {
    out_ptr = nullptr;
    if (!addr) return false;
    __try {
        out_ptr = *reinterpret_cast<const uint8_t* const*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_ptr = nullptr;
        return false;
    }
}

bool seh_read_u16_safe(const uint8_t* addr, uint16_t& out_val) noexcept {
    out_val = 0xFFFFu;
    if (!addr) return false;
    __try {
        out_val = *reinterpret_cast<const uint16_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_val = 0xFFFFu;
        return false;
    }
}

struct RawShopItemEntry {
    uint16_t item_idx = 0xFFFFu;
    int32_t max_stock = -1;
    bool is_buyable = false;
    bool is_sellable = false;
};

bool seh_read_shop_items(
    const InfoMgrView& shop_mgr,
    uint16_t shop_idx,
    std::vector<RawShopItemEntry>& out_items) noexcept {
    out_items.clear();
    if (shop_idx == 0xFFFFu || shop_idx >= shop_mgr.count) {
        return false;
    }
    __try {
        uint32_t skey = 0;
        const uint8_t* sname = nullptr;
        const uint8_t* sinfo = nullptr;
        if (!seh_read_info_entry(shop_mgr, shop_idx, skey, sname, sinfo) || !sinfo) {
            return false;
        }
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(sinfo + 0x50);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(sinfo + 0x58);
        if (!arr || cnt == 0 || cnt > 512u) {
            return false;
        }
        out_items.reserve(cnt);
        for (uint32_t i = 0; i < cnt; ++i) {
            const uint8_t* ent = arr + static_cast<size_t>(i) * 0x68u;
            const bool buyable = (ent[0x35] != 0u);
            const bool sellable = (ent[0x36] != 0u);
            if (!buyable && !sellable) continue;
            const auto* item_sub = *reinterpret_cast<const uint8_t* const*>(ent + 0x38);
            if (!item_sub || item_sub[0x78] != 0u) continue;
            const uint16_t item_idx = *reinterpret_cast<const uint16_t*>(item_sub + 0x50);
            if (item_idx == 0xFFFFu) continue;
            RawShopItemEntry r{};
            r.item_idx = item_idx;
            r.max_stock = *reinterpret_cast<const int32_t*>(ent + 0x24);
            r.is_buyable = buyable;
            r.is_sellable = sellable;
            out_items.push_back(r);
        }
        return !out_items.empty();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_items.clear();
        return false;
    }
}

struct RawLoadedActor {
    uint32_t actor_key = 0;
    uint8_t actor_type = 0;
    uint16_t static_idx = 0xFFFFu;
    bool has_direct_item = false;
    uint16_t direct_item_key = 0xFFFFu;
    int64_t direct_item_count = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

bool seh_get_actor_container(const uint8_t* actor_mgr,
    const uint8_t* const*& out_arr, uint32_t& out_cnt) noexcept {
    out_arr = nullptr;
    out_cnt = 0;
    __try {
        if (!actor_mgr) return false;
        const auto* container = *reinterpret_cast<const uint8_t* const*>(actor_mgr + 0x08);
        if (!container) return false;
        const auto* arr = *reinterpret_cast<const uint8_t* const* const*>(container + 0x58);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(container + 0x60);
        if (!arr || cnt == 0 || cnt > kMaxLoadedActors) return false;
        out_arr = arr;
        out_cnt = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_loaded_actor_entry_ex(const uint8_t* const* arr, uint32_t idx,
    uint32_t self_actor_key, bool allow_dead_or_inactive, RawLoadedActor& out) noexcept {
    out = RawLoadedActor{};
    __try {
        const uint8_t* a = arr[idx];
        if (!a) return false;
        const uint32_t akey = *reinterpret_cast<const uint32_t*>(a + 0x60);
        if (akey == 0 || akey == self_actor_key) return false;
        const auto* info = *reinterpret_cast<const uint8_t* const*>(a + 0x88);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(a + 0x68);
        if (!info || !comps) return false;
        const uint8_t atype = info[1];
        const auto* tf = *reinterpret_cast<const uint8_t* const*>(comps + 0x1A0);
        if (!tf) return false;
        float ax = *reinterpret_cast<const float*>(tf + 0x29C);
        float ay = *reinterpret_cast<const float*>(tf + 0x2A0);
        float az = *reinterpret_cast<const float*>(tf + 0x2A4);
        if (!is_coord_nonzero(ax, ay, az)) {
            ax = *reinterpret_cast<const float*>(tf + 0x1BC);
            ay = *reinterpret_cast<const float*>(tf + 0x1C0);
            az = *reinterpret_cast<const float*>(tf + 0x1C4);
        }
        if (!is_coord_nonzero(ax, ay, az)) return false;

        uint16_t sidx = 0xFFFFu;
        bool has_direct = false;
        uint16_t direct_key = 0xFFFFu;
        int64_t direct_cnt = 0;
        if (atype == kActorTypeGimmick) {
            const auto* gc = *reinterpret_cast<const uint8_t* const*>(comps + 0x30);
            if (!gc) return false;
            const uint8_t flags = gc[0x295];
            const uint32_t holder = *reinterpret_cast<const uint32_t*>(gc + 0x290);
            if (!allow_dead_or_inactive &&
                (holder != 0 || (flags & kGimmickFlagActive) == 0 || (flags & kGimmickFlagBlockedMask) != 0)) {
                return false;
            }
            sidx = *reinterpret_cast<const uint16_t*>(gc + 0x48);
            const auto* item_data = *reinterpret_cast<const uint8_t* const*>(gc + 0xC0);
            if (item_data) {
                const uint16_t ikey = *reinterpret_cast<const uint16_t*>(item_data + 0x08);
                const int64_t icnt = *reinterpret_cast<const int64_t*>(item_data + 0x10);
                if (ikey != 0xFFFFu && icnt > 0 && icnt < 10000000LL) {
                    has_direct = true;
                    direct_key = ikey;
                    direct_cnt = icnt;
                }
            }
        } else {
            const auto* sc = *reinterpret_cast<const uint8_t* const*>(comps + 0x20);
            if (!sc) return false;
            if (!allow_dead_or_inactive) {
                if (sc[0x293] != 0) return false;
                const uint64_t status_flags = *reinterpret_cast<const uint64_t*>(sc + 0x260);
                if ((status_flags & 0x02ULL) != 0ULL) return false;
            }
            sidx = *reinterpret_cast<const uint16_t*>(sc + 0x30);
        }
        if (sidx == 0xFFFFu) return false;

        out.actor_key = akey;
        out.actor_type = atype;
        out.static_idx = sidx;
        out.has_direct_item = has_direct;
        out.direct_item_key = direct_key;
        out.direct_item_count = direct_cnt;
        out.x = ax;
        out.y = ay;
        out.z = az;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_loaded_actor_entry(const uint8_t* const* arr, uint32_t idx,
    uint32_t self_actor_key, RawLoadedActor& out) noexcept {
    return seh_read_loaded_actor_entry_ex(arr, idx, self_actor_key, false, out);
}

bool seh_read_actor_key_fast(const uint8_t* const* arr, uint32_t idx, uint32_t& out_key) noexcept {
    out_key = 0u;
    __try {
        const uint8_t* a = arr[idx];
        if (!a) return false;
        out_key = *reinterpret_cast<const uint32_t*>(a + 0x60);
        return out_key != 0u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_key = 0u;
        return false;
    }
}

bool seh_read_actor_pos_fast(const uint8_t* const* arr, uint32_t idx,
    float& out_x, float& out_y, float& out_z) noexcept {
    out_x = out_y = out_z = 0.0f;
    __try {
        const uint8_t* a = arr[idx];
        if (!a) return false;
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(a + 0x68);
        if (!comps) return false;
        const auto* tf = *reinterpret_cast<const uint8_t* const*>(comps + 0x1A0);
        if (!tf) return false;
        float ax = *reinterpret_cast<const float*>(tf + 0x29C);
        float ay = *reinterpret_cast<const float*>(tf + 0x2A0);
        float az = *reinterpret_cast<const float*>(tf + 0x2A4);
        if (!is_coord_nonzero(ax, ay, az)) {
            ax = *reinterpret_cast<const float*>(tf + 0x1BC);
            ay = *reinterpret_cast<const float*>(tf + 0x1C0);
            az = *reinterpret_cast<const float*>(tf + 0x1C4);
        }
        if (!is_coord_nonzero(ax, ay, az)) return false;
        out_x = ax;
        out_y = ay;
        out_z = az;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool find_live_actor_by_key_for_tooltip(const ResolvedQuestSymbols& syms, uint32_t target_actor_key,
    RawPlayerState& out_ps, RawLoadedActor& out_actor) noexcept {
    out_actor = RawLoadedActor{};
    if (target_actor_key == 0u || !seh_read_player_state(syms, out_ps) || !out_ps.ready) {
        return false;
    }
    const uint8_t* const* actor_arr = nullptr;
    uint32_t total_loaded = 0;
    if (!seh_get_actor_container(out_ps.actor_mgr, actor_arr, total_loaded)) {
        return false;
    }
    for (uint32_t i = 0; i < total_loaded; ++i) {
        uint32_t akey = 0u;
        if (!seh_read_actor_key_fast(actor_arr, i, akey) || akey != target_actor_key) {
            continue;
        }
        RawLoadedActor cand{};
        if (seh_read_loaded_actor_entry_ex(actor_arr, i, out_ps.self_actor_key, true, cand) &&
            cand.actor_key == target_actor_key) {
            out_actor = cand;
            return true;
        }
    }
    return false;
}

void batch_resolve_live_actor_positions(
    const ResolvedQuestSymbols& syms,
    MirrorPosSyncTarget* targets,
    size_t target_count) noexcept {
    if (!targets || target_count == 0) {
        return;
    }
    RawPlayerState ps{};
    if (!seh_read_player_state(syms, ps) || !ps.ready) {
        return;
    }
    const uint8_t* const* actor_arr = nullptr;
    uint32_t total_loaded = 0;
    if (!seh_get_actor_container(ps.actor_mgr, actor_arr, total_loaded)) {
        return;
    }
    size_t remaining = target_count;
    for (uint32_t i = 0; i < total_loaded && remaining > 0; ++i) {
        uint32_t akey = 0u;
        if (!seh_read_actor_key_fast(actor_arr, i, akey) || akey == ps.self_actor_key) {
            continue;
        }
        bool matched_any = false;
        for (size_t t = 0; t < target_count; ++t) {
            if (!targets[t].found && targets[t].actor_key == akey) {
                matched_any = true;
                break;
            }
        }
        if (!matched_any) {
            continue;
        }
        float ax = 0.0f, ay = 0.0f, az = 0.0f;
        if (!seh_read_actor_pos_fast(actor_arr, i, ax, ay, az)) {
            continue;
        }
        for (size_t t = 0; t < target_count; ++t) {
            if (!targets[t].found && targets[t].actor_key == akey) {
                targets[t].found = true;
                targets[t].x = ax;
                targets[t].y = ay;
                targets[t].z = az;
                --remaining;
            }
        }
    }
}

void resolve_mirrored_icon_tooltip(
    const ResolvedQuestSymbols& syms,
    uint16_t tex_id,
    uint32_t uid,
    uint32_t key_lg_idx,
    float icon_x,
    float icon_y,
    float icon_z,
    UiLanguage lang,
    std::string& out_title,
    std::string& out_desc) {

    out_title.clear();
    out_desc.clear();

    RawPlayerState ps{};
    RawLoadedActor actor{};
    bool have_actor = false;
    if (uid != 0u) {
        have_actor = find_live_actor_by_key_for_tooltip(syms, uid, ps, actor);
    }
    if (!have_actor && key_lg_idx != 0u && key_lg_idx != uid) {
        have_actor = find_live_actor_by_key_for_tooltip(syms, key_lg_idx, ps, actor);
    }
    if (!have_actor) {
        seh_read_player_state(syms, ps);
    }

    const float tx = have_actor ? actor.x : icon_x;
    const float ty = have_actor ? actor.y : icon_y;
    const float tz = have_actor ? actor.z : icon_z;

    if (have_actor) {
        L10nPoolView l10n{};
        const bool have_l10n = seh_get_l10n_pool(syms.g_l10n_mgr, l10n);

        if (actor.actor_type == kActorTypeGimmick) {
            if (actor.has_direct_item && have_l10n) {
                InfoMgrView items{};
                if (seh_get_info_mgr_view(syms.g_item_info_mgr, items) && actor.direct_item_key < items.count) {
                    uint32_t ikey = 0;
                    const uint8_t* inp = nullptr;
                    const uint8_t* iloc_name = nullptr;
                    const uint8_t* iloc_hint = nullptr;
                    if (seh_read_item_locs(items, actor.direct_item_key, ikey, inp, iloc_name, iloc_hint)) {
                        std::string loc = read_loc_str(l10n, iloc_name);
                        if (!loc.empty()) {
                            out_title = std::move(loc);
                            if (actor.direct_item_count > 1) {
                                out_title += " (x" + std::to_string(actor.direct_item_count) + ")";
                            }
                        }
                    }
                }
            }
            if (out_title.empty()) {
                InfoMgrView gimmicks{};
                if (seh_get_info_mgr_view(syms.g_gimmick_info_mgr, gimmicks)) {
                    uint32_t gkey = 0;
                    const uint8_t* gnp = nullptr;
                    const uint8_t* gip = nullptr;
                    if (seh_read_info_entry(gimmicks, actor.static_idx, gkey, gnp, gip)) {
                        const std::string internal_name = read_pa_str(gnp);
                        if (!internal_name.empty()) {
                            out_title = format_friendly_gimmick_name(internal_name);
                        }
                    }
                }
            }
        } else {
            InfoMgrView chars{};
            if (seh_get_info_mgr_view(syms.g_character_info_mgr, chars)) {
                uint32_t ckey = 0;
                const uint8_t* cnp = nullptr;
                const uint8_t* cloc = nullptr;
                if (seh_read_character_loc_name(chars, actor.static_idx, ckey, cnp, cloc)) {
                    if (have_l10n) {
                        out_title = read_loc_str(l10n, cloc);
                    }
                    if (out_title.empty()) {
                        const std::string internal_name = read_pa_str(cnp);
                        if (!internal_name.empty()) {
                            out_title = format_friendly_gimmick_name(internal_name);
                        }
                    }
                }
            }
        }
    }

    if (out_title.empty()) {
        out_title = minimap_icon_category_label(tex_id, lang);
    }
    out_desc = build_minimap_tooltip_description(tex_id, lang, ps.px, ps.py, ps.pz, tx, ty, tz);
}

void push_pin_feedback_lockfree(const ServerPinFeedbackItem& item) noexcept {
    auto& ring = pin_feedback_ring();
    const uint32_t w = ring.write_idx.load(std::memory_order_relaxed);
    const uint32_t r = ring.read_idx.load(std::memory_order_acquire);
    if ((w - r) >= kPinFeedbackRingCap) {
        return; // Ring full (16 unconsumed responses)
    }
    ring.items[w & (kPinFeedbackRingCap - 1u)] = item;
    ring.write_idx.store(w + 1u, std::memory_order_release);
}

void seh_execute_pin_on_server_shard(const ResolvedQuestSymbols& syms, const void* server_self_player,
    const NaxServerPinCommandData& cmd, ServerPinFeedbackItem& out_fb) noexcept {
    out_fb.op = cmd.op;
    out_fb.ok = false;
    out_fb.old_pin_removed = false;
    out_fb.is_trace_pin = (cmd.is_trace_pin != 0);
    out_fb.new_pin_uid = kInvalidPinUid;
    out_fb.x = cmd.x;
    out_fb.y = cmd.y;
    out_fb.z = cmd.z;

    __try {
        if (!server_self_player) return;
        const auto* sp = reinterpret_cast<const uint8_t*>(server_self_player);
        // Match official TrocTrCreateOrChangePinMarkerReq / RemovePinMarkerReq player state guards (0x2DFAF74..0x2DFAF88).
        const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(sp + 0x88);
        if (!pinfo || pinfo[1] != 1 || sp[0x96] == 0) {
            return;
        }
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(sp + 0x68);
        if (!comps) return;
        void* misc_comp = *reinterpret_cast<void* const*>(comps + 0x168);
        if (!misc_comp) return;
        const auto* mc = reinterpret_cast<const uint8_t*>(misc_comp);

        auto remove_fn = reinterpret_cast<FnServerRemovePin>(syms.fn_server_remove_pin);
        auto create_fn = reinterpret_cast<FnServerCreateOrChangePin>(syms.fn_server_create_or_change_pin);

        // Before removing our previous pin, verify that the entry matching old_pin_uid still sits at
        // the exact coordinates QuestHelper placed (protects against recycled 0-based bitmap UIDs if
        // the player manually deleted our pin and placed their own pin in-game).
        if ((cmd.op == 2 || cmd.op == 3) && cmd.has_old_pin != 0 && cmd.old_pin_uid != kInvalidPinUid) {
            const size_t old_vec_off = (cmd.old_is_trace_pin != 0) ? 0xD8u : 0xC8u;
            const auto* old_data = *reinterpret_cast<const uint8_t* const*>(mc + old_vec_off);
            const uint32_t old_cnt = *reinterpret_cast<const uint32_t*>(mc + old_vec_off + 8);
            bool still_ours = false;
            if (old_data && old_cnt > 0 && old_cnt <= 512) {
                for (uint32_t i = 0; i < old_cnt; ++i) {
                    const uint8_t* entry = old_data + static_cast<size_t>(i) * kPinVectorEntryStride;
                    const uint64_t uid = *reinterpret_cast<const uint64_t*>(entry + 0x00);
                    if (uid == cmd.old_pin_uid) {
                        const float ex = *reinterpret_cast<const float*>(entry + 0x08);
                        const float ez = *reinterpret_cast<const float*>(entry + 0x10);
                        if (std::fabs(ex - cmd.old_x) < 1.0f && std::fabs(ez - cmd.old_z) < 1.0f) {
                            still_ours = true;
                        }
                        break;
                    }
                }
            }
            if (still_ours) {
                remove_fn(misc_comp, cmd.old_pin_uid, cmd.old_is_trace_pin);
            }
            // Mark old pin gone whether we removed it or the player had already deleted it manually.
            out_fb.old_pin_removed = true;
        }

        if (cmd.op == 2) {
            out_fb.ok = true;
            return;
        }

        if (cmd.op == 1 || cmd.op == 3) {
            const float pos[3] = {cmd.x, cmd.y, cmd.z};
            const uint8_t is_trace = (cmd.is_trace_pin != 0) ? 1u : 0u;
            const uint8_t icon = is_trace ? 0u : ((cmd.icon_type <= kMaxNormalPinIcon) ? cmd.icon_type : 0u);
            const uint8_t color = (cmd.color_index <= kMaxPinColorIndex) ? cmd.color_index : 0u;

            // Enforce native pin vector capacity (20 trace / 500 normal, verified at 0x2CBB87D..0x2CBB90B)
            // so createOrChangePinMarker never evicts a player-owned pin at vec[0].
            const size_t vec_off = is_trace ? 0xD8u : 0xC8u;
            const uint32_t max_pins = is_trace ? 20u : 500u;
            const uint32_t pre_cnt = *reinterpret_cast<const uint32_t*>(mc + vec_off + 8);
            if (pre_cnt >= max_pins) {
                return;
            }

            // 0x2CBB810 allocates 0-based bitmap UIDs starting at 0 and uses UINT64_MAX (-1) as invalid sentinel.
            create_fn(misc_comp, 0ULL, pos, &icon, &color, is_trace);

            const auto* post_data = *reinterpret_cast<const uint8_t* const*>(mc + vec_off);
            const uint32_t post_cnt = *reinterpret_cast<const uint32_t*>(mc + vec_off + 8);
            if (post_data && post_cnt > pre_cnt && post_cnt <= 512) {
                const uint8_t* last_entry = post_data + static_cast<size_t>(post_cnt - 1u) * kPinVectorEntryStride;
                const uint64_t candidate_uid = *reinterpret_cast<const uint64_t*>(last_entry + 0x00);
                const float lx = *reinterpret_cast<const float*>(last_entry + 0x08);
                const float lz = *reinterpret_cast<const float*>(last_entry + 0x10);
                const bool pos_matches = (std::fabs(lx - cmd.x) < 0.5f && std::fabs(lz - cmd.z) < 0.5f);
                if (candidate_uid != kInvalidPinUid && pos_matches) {
                    out_fb.new_pin_uid = candidate_uid;
                    out_fb.ok = true;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_fb.ok = false;
        out_fb.new_pin_uid = kInvalidPinUid;
    }
}

bool is_valid_server_sector_pos(const ServerSectorPos& p) noexcept {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
        return false;
    }
    if (std::fabs(p.x) >= 1000000.0f || std::fabs(p.y) >= 1000000.0f || std::fabs(p.z) >= 1000000.0f) {
        return false;
    }
    if (p.sx == 0 && p.sz == 0 && !is_coord_nonzero(p.x, p.y, p.z)) {
        return false;
    }
    return true;
}

void publish_carried_tp_feedback(uint32_t catchee_key, uint8_t actor_type, uint8_t outcome,
    int16_t sx, int16_t sz, float x, float y, float z) noexcept {
    const uint32_t w = g_carried_tp_fb_ring.write_idx.load(std::memory_order_relaxed);
    const uint32_t r = g_carried_tp_fb_ring.read_idx.load(std::memory_order_acquire);
    if ((w - r) >= kCarriedFbRingCap) {
        return; // Ring full; drop newest log event rather than racing with reader.
    }
    auto& it = g_carried_tp_fb_ring.items[w & (kCarriedFbRingCap - 1u)];
    it.catchee_actor_key = catchee_key;
    it.actor_type = actor_type;
    it.outcome = outcome;
    it.dest_sx = sx;
    it.dest_sz = sz;
    it.dest_x = x;
    it.dest_y = y;
    it.dest_z = z;
    g_carried_tp_fb_ring.write_idx.store(w + 1u, std::memory_order_release);
}

void seh_capture_carried_before_teleport(const ResolvedQuestSymbols& syms, void* server_tf_comp) noexcept {
    __try {
        if (!server_tf_comp || !syms.fn_transform_get_sector_pos) return;
        const auto* tf = reinterpret_cast<const uint8_t*>(server_tf_comp);
        const auto* owner = *reinterpret_cast<const uint8_t* const*>(tf + 0x08);
        if (!owner) return;
        const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(owner + 0x88);
        if (!pinfo || pinfo[1] != 1u) return; // Player only
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(owner + 0x68);
        if (!comps) return;
        const auto* catch_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x70);
        if (!catch_comp) return;
        const uint32_t catchee_key = *reinterpret_cast<const uint32_t*>(catch_comp + 0x38);
        if (catchee_key == 0u) return;

        const uint32_t player_key = *reinterpret_cast<const uint32_t*>(owner + 0x60);
        ServerSectorPos pre_pos{};
        auto get_pos = reinterpret_cast<FnTransformGetSectorPos>(syms.fn_transform_get_sector_pos);
        get_pos(server_tf_comp, &pre_pos);
        if (!is_valid_server_sector_pos(pre_pos)) return;

        // Acquire exclusive writer state (0 -> 1 or 2 -> 1); never preempt an active writer (1) or reader (3).
        uint32_t expected = g_pending_carried_tp.state.load(std::memory_order_acquire);
        if (expected != 0u && expected != 2u) return;
        if (!g_pending_carried_tp.state.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel)) {
            return;
        }
        g_pending_carried_tp.player_actor_key = player_key;
        g_pending_carried_tp.catchee_actor_key = catchee_key;
        g_pending_carried_tp.pre_pos = pre_pos;
        g_pending_carried_tp.captured_ms = GetTickCount64();
        g_last_server_captured_catchee_key.store(catchee_key, std::memory_order_release);
        g_pending_carried_tp.state.store(2u, std::memory_order_release);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void seh_follow_carried_actor_on_shard(const ResolvedQuestSymbols& syms, const void* server_self_player,
    uint32_t fallback_catchee_key) noexcept;

uint8_t __fastcall nax_qh_server_player_slot47_hook(void* self) noexcept {
    // Runs synchronously inside 0x03043090 at 0x03043BDD right after 0x00805D00 writes Kliff's
    // new ServerSectorPos and BEFORE Sector A unloads and despawns cross-region outlaws (e.g. Haldin).
    if (!g_in_carried_tp_sync &&
        g_pending_carried_tp.state.load(std::memory_order_relaxed) == 2u &&
        !g_server_shutdown.load(std::memory_order_acquire) &&
        g_server_syms_ready.load(std::memory_order_acquire) &&
        g_keep_carried_on_tp_atomic.load(std::memory_order_acquire) &&
        self != nullptr) {
        g_in_carried_tp_sync = true;
        seh_follow_carried_actor_on_shard(g_server_syms, self, 0u);
        g_in_carried_tp_sync = false;
    }
    if (auto orig = g_orig_srv_player_slot47.load(std::memory_order_acquire)) {
        return orig(self);
    }
    return 1u;
}

void seh_install_server_player_hook_on_shard(const ResolvedQuestSymbols& syms, const void* server_self_player) noexcept {
    __try {
        if (!server_self_player || !syms.can_preserve_carried_on_teleport()) return;
        void* sp_obj = const_cast<void*>(server_self_player);
        auto* cur_vt = *reinterpret_cast<uintptr_t* const*>(sp_obj);
        if (!cur_vt) return;
        const uintptr_t self_hook_va = reinterpret_cast<uintptr_t>(&nax_qh_server_player_slot47_hook);
        if (cur_vt[kServerPlayerSlotIsPlayer] == self_hook_va) {
            g_hooked_srv_player_obj.store(sp_obj, std::memory_order_release);
            g_hooked_srv_player_vt.store(cur_vt, std::memory_order_release);
            return;
        }

        const uintptr_t vt_va = reinterpret_cast<uintptr_t>(cur_vt);
        const bool vt_in_exe = is_in_module(vt_va, syms.module_base, syms.image_size);
        if (vt_in_exe) {
            if (!is_in_range(cur_vt[kServerPlayerSlotIsPlayer], syms.code_base, syms.code_size)) {
                publish_carried_tp_feedback(1u, 0u, 7u, 0, 0, 0.0f, 0.0f, 0.0f);
                return;
            }
        } else {
            if (!is_executable_code_ptr(cur_vt[kServerPlayerSlotIsPlayer])) {
                publish_carried_tp_feedback(2u, 0u, 7u, 0, 0, 0.0f, 0.0f, 0.0f);
                return;
            }
        }
        for (size_t i = 0; i < kServerPlayerMinVtableSlots; ++i) {
            const uintptr_t entry = cur_vt[i];
            if (!is_in_range(entry, syms.code_base, syms.code_size) && !is_executable_code_ptr(entry)) {
                publish_carried_tp_feedback(static_cast<uint32_t>(i), 3u, 7u, 0, 0, 0.0f, 0.0f, 0.0f);
                return;
            }
        }

        size_t slot_count = kServerPlayerMinVtableSlots;
        for (size_t i = kServerPlayerMinVtableSlots; i < kServerPlayerMaxVtableSlots; ++i) {
            const uintptr_t entry = cur_vt[i];
            if (!is_in_range(entry, syms.code_base, syms.code_size) && !is_executable_code_ptr(entry)) {
                break;
            }
            ++slot_count;
        }
        // Fail closed if ServerPlayer vtable exceeds static pool capacity so we never truncate a vtable.
        if (slot_count >= kServerPlayerMaxVtableSlots) {
            publish_carried_tp_feedback(static_cast<uint32_t>(slot_count), 4u, 7u, 0, 0, 0.0f, 0.0f, 0.0f);
            return;
        }

        size_t prior_chain_count = 0;
        uintptr_t prior_chain[kMaxVtableChainEntries] = {};
        if (!vt_in_exe && cur_vt[slot_count] == 0 && cur_vt[slot_count + 1] == kVtableChainMagic) {
            const size_t cnt = static_cast<size_t>(cur_vt[slot_count + 2]);
            if (cnt <= kMaxVtableChainEntries) {
                for (size_t i = 0; i < cnt; ++i) {
                    const uintptr_t member = cur_vt[slot_count + 3 + i];
                    if (member == self_hook_va) {
                        g_hooked_srv_player_obj.store(sp_obj, std::memory_order_release);
                        g_hooked_srv_player_vt.store(cur_vt, std::memory_order_release);
                        return;
                    }
                    prior_chain[prior_chain_count++] = member;
                }
            }
        }

        uintptr_t* target_vt = nullptr;
        for (uint32_t i = 0; i < kServerPlayerVtablePoolCount; ++i) {
            if (g_srv_player_vtable_pool_orig[i].load(std::memory_order_acquire) == cur_vt) {
                target_vt = g_srv_player_vtable_pool[i] + 1;
                break;
            }
        }

        if (!target_vt) {
            uint32_t pool_idx = g_srv_player_vtable_pool_next.load(std::memory_order_acquire);
            for (;;) {
                if (pool_idx >= kServerPlayerVtablePoolCount) {
                    return;
                }
                if (g_srv_player_vtable_pool_next.compare_exchange_weak(
                        pool_idx, pool_idx + 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    break;
                }
            }
            uintptr_t* dst = g_srv_player_vtable_pool[pool_idx];
            dst[0] = cur_vt[-1];
            std::memcpy(dst + 1, cur_vt, slot_count * sizeof(uintptr_t));
            dst[1 + kServerPlayerSlotIsPlayer] = self_hook_va;
            dst[1 + slot_count] = 0;
            dst[2 + slot_count] = kVtableChainMagic;
            size_t out_chain_cnt = 0;
            for (size_t i = 0; i < prior_chain_count && out_chain_cnt + 1 < kMaxVtableChainEntries; ++i) {
                dst[4 + slot_count + out_chain_cnt++] = prior_chain[i];
            }
            dst[4 + slot_count + out_chain_cnt++] = self_hook_va;
            dst[3 + slot_count] = out_chain_cnt;
            g_srv_player_vtable_pool_orig[pool_idx].store(cur_vt, std::memory_order_release);
            target_vt = dst + 1;
        }

        g_orig_srv_player_slot47.store(
            reinterpret_cast<FnServerPlayerSlot47>(cur_vt[kServerPlayerSlotIsPlayer]),
            std::memory_order_release);

        void* prev = InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID*>(sp_obj),
            reinterpret_cast<PVOID>(target_vt),
            reinterpret_cast<PVOID>(cur_vt));
        if (prev == reinterpret_cast<PVOID>(cur_vt)) {
            g_hooked_srv_player_obj.store(sp_obj, std::memory_order_release);
            g_hooked_srv_player_vt.store(target_vt, std::memory_order_release);
            publish_carried_tp_feedback(static_cast<uint32_t>(slot_count), 0u, 6u, 0, 0, 0.0f, 0.0f, 0.0f);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void __fastcall nax_qh_server_tf_slot42_hook(void* self, uint8_t arg2) noexcept {
    if (!g_server_shutdown.load(std::memory_order_acquire) &&
        g_server_syms_ready.load(std::memory_order_acquire) &&
        g_keep_carried_on_tp_atomic.load(std::memory_order_acquire) &&
        self != nullptr) {
        seh_capture_carried_before_teleport(g_server_syms, self);
    }
    if (auto orig = g_orig_srv_tf_slot42.load(std::memory_order_acquire)) {
        orig(self, arg2);
    }
}

void seh_install_server_tf_hook_on_shard(const ResolvedQuestSymbols& syms, const void* server_self_player) noexcept {
    __try {
        if (!server_self_player || !syms.can_preserve_carried_on_teleport()) return;
        const auto* sp = reinterpret_cast<const uint8_t*>(server_self_player);
        const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(sp + 0x88);
        if (!pinfo || pinfo[1] != 1u || sp[0x96] == 0u) return;
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(sp + 0x68);
        if (!comps) return;
        void* srv_tf = *reinterpret_cast<void* const*>(comps + 0x1A0);
        if (!srv_tf) return;

        auto* cur_vt = *reinterpret_cast<uintptr_t* const*>(srv_tf);
        if (!cur_vt) return;
        const uintptr_t self_hook_va = reinterpret_cast<uintptr_t>(&nax_qh_server_tf_slot42_hook);
        if (cur_vt[kServerTfSlotPreTeleport] == self_hook_va) {
            g_hooked_srv_tf_obj.store(srv_tf, std::memory_order_release);
            g_hooked_srv_tf_vt.store(cur_vt, std::memory_order_release);
            seh_install_server_player_hook_on_shard(syms, server_self_player);
            return;
        }

        const uintptr_t vt_va = reinterpret_cast<uintptr_t>(cur_vt);
        const bool vt_in_exe = is_in_module(vt_va, syms.module_base, syms.image_size);
        if (vt_in_exe) {
            if (cur_vt[kServerTfSlotPreTeleport] != syms.fn_server_transform_slot42 ||
                cur_vt[kServerTfSlotTeleportSectorPos] != syms.fn_server_transform_tp_sector_pos) {
                return;
            }
        } else {
            if (!is_executable_code_ptr(cur_vt[kServerTfSlotPreTeleport]) ||
                cur_vt[kServerTfSlotTeleportSectorPos] != syms.fn_server_transform_tp_sector_pos ||
                !is_in_module(cur_vt[-1], syms.module_base, syms.image_size)) {
                return;
            }
        }

        // Dynamically scan contiguous executable vtable slots so we never truncate past slot 71 or
        // read past a sibling-cloned vtable's trailing zero sentinel.
        size_t slot_count = kServerTfMinVtableSlots;
        for (size_t i = kServerTfMinVtableSlots; i < kServerTfMaxVtableSlots; ++i) {
            const uintptr_t entry = cur_vt[i];
            if (!is_in_range(entry, syms.code_base, syms.code_size) && !is_executable_code_ptr(entry)) {
                break;
            }
            ++slot_count;
        }

        size_t prior_chain_count = 0;
        uintptr_t prior_chain[kMaxVtableChainEntries] = {};
        if (!vt_in_exe && cur_vt[slot_count] == 0 && cur_vt[slot_count + 1] == kVtableChainMagic) {
            const size_t cnt = static_cast<size_t>(cur_vt[slot_count + 2]);
            if (cnt <= kMaxVtableChainEntries) {
                for (size_t i = 0; i < cnt; ++i) {
                    const uintptr_t member = cur_vt[slot_count + 3 + i];
                    if (member == self_hook_va) {
                        g_hooked_srv_tf_obj.store(srv_tf, std::memory_order_release);
                        g_hooked_srv_tf_vt.store(cur_vt, std::memory_order_release);
                        seh_install_server_player_hook_on_shard(syms, server_self_player);
                        return;
                    }
                    prior_chain[prior_chain_count++] = member;
                }
            }
        }

        uintptr_t* target_vt = nullptr;
        for (uint32_t i = 0; i < kServerTfVtablePoolCount; ++i) {
            if (g_srv_tf_vtable_pool_orig[i].load(std::memory_order_acquire) == cur_vt) {
                target_vt = g_srv_tf_vtable_pool[i] + 1;
                break;
            }
        }

        if (!target_vt) {
            // Bounded CAS allocation so g_srv_tf_vtable_pool_next never overflows past kServerTfVtablePoolCount.
            uint32_t pool_idx = g_srv_tf_vtable_pool_next.load(std::memory_order_acquire);
            for (;;) {
                if (pool_idx >= kServerTfVtablePoolCount) {
                    return;
                }
                if (g_srv_tf_vtable_pool_next.compare_exchange_weak(
                        pool_idx, pool_idx + 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    break;
                }
            }
            uintptr_t* dst = g_srv_tf_vtable_pool[pool_idx];
            dst[0] = cur_vt[-1]; // Preserve MSVC RTTI CompleteObjectLocator
            std::memcpy(dst + 1, cur_vt, slot_count * sizeof(uintptr_t));
            dst[1 + kServerTfSlotPreTeleport] = self_hook_va;
            dst[1 + slot_count] = 0; // Trailing sentinel for sibling scanners
            dst[2 + slot_count] = kVtableChainMagic;
            size_t out_chain_cnt = 0;
            for (size_t i = 0; i < prior_chain_count && out_chain_cnt + 1 < kMaxVtableChainEntries; ++i) {
                dst[4 + slot_count + out_chain_cnt++] = prior_chain[i];
            }
            dst[4 + slot_count + out_chain_cnt++] = self_hook_va;
            dst[3 + slot_count] = out_chain_cnt;
            // Publish orig pointer with release ordering only after dst is fully initialized.
            g_srv_tf_vtable_pool_orig[pool_idx].store(cur_vt, std::memory_order_release);
            target_vt = dst + 1;
        }

        g_orig_srv_tf_slot42.store(
            reinterpret_cast<FnServerTransformSlot42>(cur_vt[kServerTfSlotPreTeleport]),
            std::memory_order_release);

        void* prev = InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID*>(srv_tf),
            reinterpret_cast<PVOID>(target_vt),
            reinterpret_cast<PVOID>(cur_vt));
        if (prev == reinterpret_cast<PVOID>(cur_vt)) {
            g_hooked_srv_tf_obj.store(srv_tf, std::memory_order_release);
            g_hooked_srv_tf_vt.store(target_vt, std::memory_order_release);
            publish_carried_tp_feedback(0u, 0u, 5u, 0, 0, 0.0f, 0.0f, 0.0f);
        }
        seh_install_server_player_hook_on_shard(syms, server_self_player);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void seh_teleport_catchee_actor_inner(const ResolvedQuestSymbols& syms, void* catchee_actor,
    uint32_t catchee_key, const ServerSectorPos& now_pos) noexcept {
    __try {
        const auto* ca = reinterpret_cast<const uint8_t*>(catchee_actor);
        const auto* cinfo = *reinterpret_cast<const uint8_t* const*>(ca + 0x88);
        const uint8_t actor_type = cinfo ? cinfo[1] : 0u;
        if (actor_type != 1u && actor_type != 7u && cinfo != nullptr) {
            const auto* ccomps = *reinterpret_cast<const uint8_t* const*>(ca + 0x68);
            void* catchee_tf = ccomps ? *reinterpret_cast<void* const*>(ccomps + 0x1A0) : nullptr;
            if (catchee_tf) {
                const auto* cvt = *reinterpret_cast<const uintptr_t* const*>(catchee_tf);
                if (cvt && cvt[kServerTfSlotTeleportSectorPos] == syms.fn_server_transform_tp_sector_pos) {
                    ServerSectorPos dest_pos = now_pos;
                    dest_pos.y += 0.25f;
                    auto tp_fn = reinterpret_cast<FnServerTransformTeleportSectorPos>(syms.fn_server_transform_tp_sector_pos);
                    tp_fn(catchee_tf, &dest_pos, 0.0f);
                    publish_carried_tp_feedback(
                        catchee_key, actor_type, 1u,
                        dest_pos.sx, dest_pos.sz, dest_pos.x, dest_pos.y, dest_pos.z);
                }
            }
        } else {
            publish_carried_tp_feedback(
                catchee_key, actor_type, 3u,
                now_pos.sx, now_pos.sz, now_pos.x, now_pos.y, now_pos.z);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void seh_follow_carried_actor_on_shard(const ResolvedQuestSymbols& syms, const void* server_self_player,
    uint32_t fallback_catchee_key) noexcept {
    __try {
        if (!server_self_player || !syms.can_preserve_carried_on_teleport()) return;
        const auto* sp = reinterpret_cast<const uint8_t*>(server_self_player);
        const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(sp + 0x88);
        if (!pinfo || pinfo[1] != 1u || sp[0x96] == 0u) return;
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(sp + 0x68);
        if (!comps) return;
        void* player_tf = *reinterpret_cast<void* const*>(comps + 0x1A0);
        if (!player_tf) return;

        auto get_pos = reinterpret_cast<FnTransformGetSectorPos>(syms.fn_transform_get_sector_pos);
        ServerSectorPos now_pos{};
        get_pos(player_tf, &now_pos);
        if (!is_valid_server_sector_pos(now_pos)) return;

        uint32_t catchee_key = 0u;
        bool from_pending = false;
        ServerSectorPos pre_pos{};
        uint64_t captured_ms = 0u;
        const uint32_t live_player_key = *reinterpret_cast<const uint32_t*>(sp + 0x60);

        // Claim exclusive read state (2 -> 3) so a concurrent writer cannot tear fields or be clobbered.
        uint32_t expected_pending = 2u;
        if (g_pending_carried_tp.state.compare_exchange_strong(
                expected_pending, 3u, std::memory_order_acq_rel, std::memory_order_acquire)) {
            const uint32_t pending_player_key = g_pending_carried_tp.player_actor_key;
            if (pending_player_key != 0u && live_player_key != 0u && pending_player_key != live_player_key) {
                // Stale pending teleport from a previous save/character: discard cleanly.
                g_pending_carried_tp.catchee_actor_key = 0u;
                g_pending_carried_tp.player_actor_key = 0u;
                g_pending_carried_tp.state.store(0u, std::memory_order_release);
            } else {
                catchee_key = g_pending_carried_tp.catchee_actor_key;
                pre_pos = g_pending_carried_tp.pre_pos;
                captured_ms = g_pending_carried_tp.captured_ms;
                from_pending = (catchee_key != 0u);
                if (!from_pending) {
                    g_pending_carried_tp.state.store(0u, std::memory_order_release);
                }
            }
        } else if (fallback_catchee_key != 0u) {
            catchee_key = fallback_catchee_key;
        }

        if (catchee_key == 0u) return;

        if (from_pending) {
            const float dx = now_pos.x - pre_pos.x;
            const float dy = now_pos.y - pre_pos.y;
            const float dz = now_pos.z - pre_pos.z;
            const bool moved = (now_pos.sx != pre_pos.sx) ||
                               (now_pos.sz != pre_pos.sz) ||
                               ((dx * dx + dy * dy + dz * dz) >= 100.0f);
            if (!moved) {
                const uint64_t now_ms = GetTickCount64();
                if (now_ms >= captured_ms && (now_ms - captured_ms) >= 8000u) {
                    g_pending_carried_tp.state.store(0u, std::memory_order_release);
                    publish_carried_tp_feedback(catchee_key, 0u, 4u, now_pos.sx, now_pos.sz, now_pos.x, now_pos.y, now_pos.z);
                } else {
                    g_pending_carried_tp.state.store(2u, std::memory_order_release);
                }
                return;
            }
            g_pending_carried_tp.state.store(0u, std::memory_order_release);
        }

        void** sam_holder = *syms.g_server_actor_manager;
        if (!sam_holder || !*sam_holder) return;

        ServerActorRef ref{};
        auto find_fn = reinterpret_cast<FnServerFindActorByKey>(syms.fn_server_find_actor_by_key);
        auto release_fn = reinterpret_cast<FnReleaseActorRef>(syms.fn_release_actor_ref);
        find_fn(*sam_holder, &ref, catchee_key);

        if (ref.valid != 0u && ref.actor != nullptr) {
            // Isolate actor inspection & teleport in an inner SEH guard so release_fn(&ref) always executes.
            seh_teleport_catchee_actor_inner(syms, ref.actor, catchee_key, now_pos);
        } else {
            publish_carried_tp_feedback(
                catchee_key, 0u, 2u,
                now_pos.sx, now_pos.sz, now_pos.x, now_pos.y, now_pos.z);
        }

        ref.vtable = syms.g_actor_ref_dtor_vtable;
        release_fn(&ref);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

uint32_t seh_read_client_catchee_key(const uint8_t* self_comps) noexcept {
    __try {
        if (!self_comps) return 0u;
        const auto* catch_comp = *reinterpret_cast<const uint8_t* const*>(self_comps + 0x70);
        if (!catch_comp) return 0u;
        return *reinterpret_cast<const uint32_t*>(catch_comp + 0x38);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0u;
    }
}

// Custom server worker shard handler matching Crimson Desert's 0x2B39136 ABI:
// reads misaligned ctx ([rbp - 0x19]) via std::memcpy, validates 13-byte wire token,
// returns out_err in rax, never allocates heap memory or throws.
uint32_t* __fastcall nax_server_pin_callback(void* /*handler*/, uint32_t* out_err, const void* ctx) noexcept {
    if (out_err) {
        *out_err = 0;
    }
    if (g_server_shutdown.load(std::memory_order_acquire) ||
        !g_server_syms_ready.load(std::memory_order_acquire) || !ctx) {
        return out_err;
    }

    const void* server_self_player = nullptr;
    NaxServerPinWireToken token{};
    bool parsed = false;
    __try {
        const auto* c = reinterpret_cast<const uint8_t*>(ctx);
        uint16_t payload_size = 0;
        const uint8_t* payload_buf = nullptr;
        std::memcpy(&server_self_player, c + 0x00, sizeof(server_self_player));
        std::memcpy(&payload_size, c + 0x10, sizeof(payload_size));
        std::memcpy(&payload_buf, c + 0x18, sizeof(payload_buf));
        if (server_self_player && payload_buf && payload_size == sizeof(NaxServerPinWireToken)) {
            std::memcpy(&token, payload_buf, sizeof(token));
            parsed = (token.opcode == kOpcodePickUpItemOnceTimer &&
                      token.tag == 0xFEu &&
                      token.magic == 0x5148504Eu &&
                      token.slot_idx < kPinCmdSlotCount);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        parsed = false;
    }
    if (!parsed) {
        return out_err;
    }

    auto& slot = g_pin_cmd_slots[token.slot_idx];
    if (slot.ready_seq.load(std::memory_order_acquire) != token.seq) {
        return out_err;
    }
    const NaxServerPinCommandData cmd = slot.data;
    if (cmd.seq != token.seq) {
        return out_err;
    }

    if (cmd.op == kServerOpInstallCarryHook) {
        seh_install_server_tf_hook_on_shard(g_server_syms, server_self_player);
        return out_err;
    }
    if (cmd.op == kServerOpTeleportCarriedActor) {
        const uint32_t fallback_key = (cmd.old_pin_uid != kInvalidPinUid)
            ? static_cast<uint32_t>(cmd.old_pin_uid & 0xFFFFFFFFu)
            : 0u;
        seh_follow_carried_actor_on_shard(g_server_syms, server_self_player, fallback_key);
        return out_err;
    }

    ServerPinFeedbackItem fb{};
    seh_execute_pin_on_server_shard(g_server_syms, server_self_player, cmd, fb);
    push_pin_feedback_lockfree(fb);
    return out_err;
}

bool seh_init_pin_server_handler(const ResolvedQuestSymbols& syms) noexcept {
    if (g_pin_handler_ready.load(std::memory_order_acquire)) {
        return true;
    }
    __try {
        if (!syms.can_manage_pins()) return false;
        auto get_mgr = reinterpret_cast<FnGetTrocHandlerMgr>(syms.fn_get_troc_handler_mgr);
        auto find_handler = reinterpret_cast<FnFindTrocHandler>(syms.fn_find_troc_handler);
        void* mgr = get_mgr();
        const uint32_t table_ver = *syms.g_troc_handler_table_ver;
        void* real_handler = find_handler(mgr, kOpcodePickUpItemOnceTimer, table_ver);
        if (!real_handler) return false;

        const auto* real_vt = *reinterpret_cast<const uintptr_t* const*>(real_handler);
        const uintptr_t real_vt_va = reinterpret_cast<uintptr_t>(real_vt);
        // Allow sibling ASI hooks (e.g. Glint Spotter's pickup listener) already patched into
        // real_vt[2] in .rdata; we overwrite slot 2 on our private clone with nax_server_pin_callback.
        const bool slot2_valid =
            is_in_range(real_vt[2], syms.code_base, syms.code_size) ||
            is_executable_code_ptr(real_vt[2]);
        if (!real_vt || real_vt_va < sizeof(uintptr_t) ||
            !is_in_module(real_vt_va - sizeof(uintptr_t), syms.module_base, syms.image_size) ||
            !is_in_module(real_vt_va + kServerHandlerVtableSlots * sizeof(uintptr_t) - 1, syms.module_base, syms.image_size) ||
            !is_in_range(real_vt[0], syms.code_base, syms.code_size) ||
            !slot2_valid) {
            return false;
        }

        // Preserve MSVC RTTI CompleteObjectLocator at vtable[-1] in storage slot [0].
        g_pin_handler_vtable_storage[0] = real_vt[-1];
        std::memcpy(g_pin_handler_vtable_storage + 1, real_vt, kServerHandlerVtableSlots * sizeof(uintptr_t));
        g_pin_handler_vtable_storage[1 + 2] = reinterpret_cast<uintptr_t>(&nax_server_pin_callback);

        std::memcpy(g_pin_handler_storage, real_handler, sizeof(g_pin_handler_storage));
        const uintptr_t custom_vt_va = reinterpret_cast<uintptr_t>(g_pin_handler_vtable_storage + 1);
        std::memcpy(g_pin_handler_storage, &custom_vt_va, sizeof(custom_vt_va));

        g_pin_handler_ready.store(true, std::memory_order_release);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Posts an exact 13-byte (0x0D) ServerTimerTask matching Crimson Desert's verified layout (src/autoloot/game_api.cpp:1660).
bool seh_post_pin_task(const ResolvedQuestSymbols& syms, uint32_t self_actor_key, uint32_t self_session_id,
    const NaxServerPinCommandData& cmd) noexcept {
    __try {
        if (!syms.can_manage_pins() || self_actor_key == 0 || self_session_id == 0) {
            return false;
        }
        if (!has_valid_engine_tls()) {
            return false;
        }
        if (!seh_init_pin_server_handler(syms)) {
            return false;
        }
        void* server_net = *syms.g_server_net;
        if (!server_net) return false;

        const uint32_t seq = g_pin_cmd_seq.fetch_add(1u, std::memory_order_relaxed);
        const uint16_t slot_idx = static_cast<uint16_t>(seq & (kPinCmdSlotCount - 1u));
        auto& slot = g_pin_cmd_slots[slot_idx];
        slot.data = cmd;
        slot.data.seq = seq;
        slot.ready_seq.store(seq, std::memory_order_release);

        NaxServerPinWireToken token{};
        token.seq = seq;
        token.slot_idx = slot_idx;

        auto alloc_task = reinterpret_cast<FnAllocServerTimerTask>(syms.fn_alloc_server_timer_task);
        auto post_pkt = reinterpret_cast<FnPostServerTimerPacket>(syms.fn_post_server_timer_packet);

        void* task = alloc_task(nullptr, static_cast<uint32_t>(sizeof(token)));
        if (!task) return false;

        auto* t = reinterpret_cast<uint8_t*>(task);
        void* payload_buf = *reinterpret_cast<void**>(t + 0x70);
        if (!payload_buf) return false;

        void* custom_handler = g_pin_handler_storage;
        *reinterpret_cast<uint32_t*>(t + 0x30) = 1;
        *reinterpret_cast<uint32_t*>(t + 0x40) = 0;
        *reinterpret_cast<uint64_t*>(t + 0x48) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x50) = self_actor_key;
        *reinterpret_cast<uint32_t*>(t + 0x54) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x58) = self_session_id;
        *reinterpret_cast<void**>(t + 0x60) = custom_handler;
        *reinterpret_cast<uint16_t*>(t + 0x68) = static_cast<uint16_t>(sizeof(token));
        t[0x78] = 1;

        std::memcpy(payload_buf, &token, sizeof(token));

        // Force-queue (arg4 = 1) onto the player's server shard (0x90100000).
        post_pkt(server_net, task, custom_handler, 1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

void QuestGameBridge::notify_shutdown() noexcept {
    g_server_shutdown.store(true, std::memory_order_release);
    g_world_map_is_open_atomic.store(false, std::memory_order_release);
}

bool QuestGameBridge::initialize(uintptr_t module_base) {
    syms_ = ResolvedQuestSymbols{};
    syms_.module_base = module_base;
    g_server_syms_ready.store(false, std::memory_order_release);

    nax::SectionSpan srdata{};
    if (!nax::find_loaded_pe_primary_code_section(module_base, srdata)) {
        nax::Logger::instance().error("Could not locate primary executable code section in CrimsonDesert.exe.");
        return false;
    }
    nax::Logger::instance().info(
        "Scanning primary code section '%s': base=0x%llX rva=0x%X size=0x%zX imageSize=0x%X",
        srdata.name,
        static_cast<unsigned long long>(srdata.base_va),
        srdata.rva,
        srdata.size,
        srdata.image_size);
    syms_.image_size = srdata.image_size;
    syms_.code_base = srdata.base_va;
    syms_.code_size = srdata.size;

    auto find_unique_pat = [&](const char* label, const char* pat, size_t& out_off) -> bool {
        const auto parsed = nax::parse_aob(pat);
        if (!parsed.valid() || !nax::find_aob_unique_readable(srdata.data, srdata.size, parsed, out_off)) {
            nax::Logger::instance().warn("AOB failed for %s.", label);
            return false;
        }
        return true;
    };

    auto resolve_global = [&](const char* label, size_t off, const uint8_t* prefix, size_t plen, void**& out_ptr) -> bool {
        if (off + 7 > srdata.size) {
            nax::Logger::instance().warn("RIP global offset out of .srdata bounds for %s.", label);
            return false;
        }
        uintptr_t va = 0;
        if (!seh_resolve_rip_checked(srdata.data + off, srdata.base_va + off, prefix, plen, 3, 7, va) ||
            !is_in_module(va, syms_.module_base, syms_.image_size)) {
            nax::Logger::instance().warn("RIP global resolve failed for %s.", label);
            return false;
        }
        out_ptr = reinterpret_cast<void**>(va);
        return true;
    };

    auto resolve_call = [&](const char* label, size_t off, uintptr_t& out_fn) -> bool {
        static constexpr uint8_t kCall = 0xE8;
        if (off + 5 > srdata.size) {
            nax::Logger::instance().warn("RIP call offset out of .srdata bounds for %s.", label);
            return false;
        }
        uintptr_t va = 0;
        if (!seh_resolve_rip_checked(srdata.data + off, srdata.base_va + off, &kCall, 1, 1, 5, va) ||
            !is_in_range(va, syms_.code_base, syms_.code_size)) {
            nax::Logger::instance().warn("RIP call resolve failed for %s.", label);
            return false;
        }
        out_fn = va;
        return true;
    };

    static constexpr uint8_t kMovRaxRip[3] = {0x48, 0x8B, 0x05};
    static constexpr uint8_t kMovRcxRip[3] = {0x48, 0x8B, 0x0D};
    static constexpr uint8_t kMovR8dRip[3] = {0x44, 0x8B, 0x05};
    static constexpr uint8_t kLeaRaxRip[3] = {0x48, 0x8D, 0x05};

    size_t off = 0;

    // 1. g_game_client (0x73F0D50)
    if (find_unique_pat("g_game_client",
            "48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00 48 8B 01 48 8D 4D 80 48 89 4C 24 70 C7 44 24 78 00 00 00 00",
            off)) {
        resolve_global("g_game_client", off, kMovRaxRip, 3, syms_.g_game_client);
    }

    // 2. g_client_net (v1.0.0.3999: 0x70A64D0)
    if (find_unique_pat("g_client_net",
            "B9 14 0B 00 00 66 89 4D 90 88 45 92 0F B7 45 93 66 83 C0 05 48 8B 0D ?? ?? ?? ?? 80 B9 12 01 00 00 00",
            off)) {
        resolve_global("g_client_net", off + 0x14, kMovRcxRip, 3, syms_.g_client_net);
    }

    // 3. Server timer dispatch + g_server_net + g_troc_handler_table_ver
    if (find_unique_pat("server_timer_0x80e",
            "41 BC 0E 08 00 00 66 44 89 65 AF C6 45 B1 FF 44 88 7D B2 48 8B 43 08 8B 48 60 89 4D B3 66 C7 45 B7 01 01 C6 45 B9 00",
            off)) {
        resolve_call("fn_get_troc_handler_mgr", off + 0x30, syms_.fn_get_troc_handler_mgr);
        if (off + 0x38 + 7 <= srdata.size) {
            uintptr_t ver_va = 0;
            if (seh_resolve_rip_checked(srdata.data + off + 0x38, srdata.base_va + off + 0x38, kMovR8dRip, 3, 3, 7, ver_va) &&
                is_in_module(ver_va, syms_.module_base, syms_.image_size)) {
                syms_.g_troc_handler_table_ver = reinterpret_cast<uint32_t*>(ver_va);
            }
        }
        resolve_call("fn_find_troc_handler", off + 0x3F, syms_.fn_find_troc_handler);
        resolve_global("g_server_net", off + 0x47, kMovRaxRip, 3, syms_.g_server_net);
        resolve_call("fn_alloc_server_timer_task", off + 0x5B, syms_.fn_alloc_server_timer_task);
    }

    // 4. fn_post_server_timer_packet (0x2B38B00)
    if (find_unique_pat("fn_post_server_timer_packet",
            "48 89 5C 24 08 48 89 74 24 20 57 48 83 EC 20 48 8B 7A 38 65 48 8B 04 25 58 00 00 00 48 8B 30 45 8B 50 1C",
            off)) {
        syms_.fn_post_server_timer_packet = srdata.base_va + off;
    }

    // 5. g_server_actor_manager + findActorByKey + releaseActorRef + dtor vtable
    if (find_unique_pat("server_actor_mgr",
            "44 8B 45 80 48 8D 55 D8 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ?? 90 80 7D E8 00",
            off)) {
        void** tmp = nullptr;
        if (resolve_global("g_server_actor_manager", off + 0x08, kMovRcxRip, 3, tmp)) {
            syms_.g_server_actor_manager = reinterpret_cast<void***>(tmp);
        }
        resolve_call("fn_server_find_actor_by_key", off + 0x12, syms_.fn_server_find_actor_by_key);
        if (off + 0xEA + 7 <= srdata.size) {
            uintptr_t vt_va = 0;
            if (seh_resolve_rip_checked(srdata.data + off + 0xEA, srdata.base_va + off + 0xEA, kLeaRaxRip, 3, 3, 7, vt_va) &&
                is_in_module(vt_va, syms_.module_base, syms_.image_size)) {
                syms_.g_actor_ref_dtor_vtable = vt_va;
            }
        }
        resolve_call("fn_release_actor_ref", off + 0xF9, syms_.fn_release_actor_ref);
    }

    // 6. g_l10n_mgr (0x730A0E8)
    if (find_unique_pat("g_l10n_mgr",
            "8B 41 18 48 8B 0D ?? ?? ?? ?? 3B 41 60 72 08 48 8D 05 ?? ?? ?? ?? C3",
            off)) {
        resolve_global("g_l10n_mgr", off + 3, kMovRcxRip, 3, syms_.g_l10n_mgr);
    }

    // 7. g_mission_info_mgr (0x73F3BF0)
    if (find_unique_pat("g_mission_info_mgr",
            "8B A9 E8 02 00 00 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F",
            off)) {
        resolve_global("g_mission_info_mgr", off + 8, kMovRcxRip, 3, syms_.g_mission_info_mgr);
    }

    // 8. g_quest_info_mgr (0x73F77C8)
    if (find_unique_pat("g_quest_info_mgr",
            "08 01 00 00 74 73 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 C0",
            off)) {
        resolve_global("g_quest_info_mgr", off + 6, kMovRcxRip, 3, syms_.g_quest_info_mgr);
    }

    // 9. g_stage_info_mgr (0x73F3E88)
    if (find_unique_pat("g_stage_info_mgr",
            "C4 00 00 00 41 8B 56 50 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F",
            off)) {
        resolve_global("g_stage_info_mgr", off + 8, kMovRcxRip, 3, syms_.g_stage_info_mgr);
    }

    // 10. g_item_info_mgr (v1.0.0.3999: 0x70A70B0)
    if (find_unique_pat("g_item_info_mgr",
            "0F B7 51 08 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 C0 48 0F 45 D0 39 5A 7C",
            off)) {
        resolve_global("g_item_info_mgr", off + 4, kMovRcxRip, 3, syms_.g_item_info_mgr);
    }

    // 11. g_gimmick_info_mgr (0x73F2200)
    if (find_unique_pat("g_gimmick_info_mgr",
            "0F B7 53 48 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 E8 ?? ?? ?? ?? 48 8B 18 8B 40 08 48 8D 3C C3",
            off)) {
        resolve_global("g_gimmick_info_mgr", off + 4, kMovRcxRip, 3, syms_.g_gimmick_info_mgr);
    }

    // 12. g_dropset_info_mgr (0x73F6468)
    if (find_unique_pat("g_dropset_info_mgr",
            "FE 74 4F 0F B7 17 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 05 ?? ?? ?? ?? 48 85 C0",
            off)) {
        resolve_global("g_dropset_info_mgr", off + 6, kMovRcxRip, 3, syms_.g_dropset_info_mgr);
    }

    // 13. g_character_info_mgr (0x73F2178)
    if (find_unique_pat("g_character_info_mgr",
            "8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B7 41 70 66 89 85 D0 01 00 00 B9 FF FF 00 00",
            off)) {
        resolve_global("g_character_info_mgr", off + 2, kMovRcxRip, 3, syms_.g_character_info_mgr);
    }

    // 14. g_npc_info_mgr (v1.0.0.3999: 0x70AFD70)
    if (find_unique_pat("g_npc_info_mgr",
            "7C 24 70 E9 ?? ?? 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F",
            off)) {
        resolve_global("g_npc_info_mgr", off + 8, kMovRcxRip, 3, syms_.g_npc_info_mgr);
    }

    // 15. fn_server_create_or_change_pin (0x2CBB810)
    if (find_unique_pat("fn_server_create_or_change_pin",
            "80 B9 96 00 00 00 00 74 29 48 8B 49 68 0F B6 45 50 88 44 24 28 48 8D 45 58 48 89 44 24 20 4C 8D 4D 80 4C 8D 45 B8 48 8B 89 68 01 00 00 E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_server_create_or_change_pin", off + 45, syms_.fn_server_create_or_change_pin);
    }

    // 16. fn_server_remove_pin (0x2CBBCE0)
    if (find_unique_pat("fn_server_remove_pin",
            "80 B9 96 00 00 00 00 74 19 48 8B 49 68 44 0F B6 45 77 48 8B 55 7F 48 8B 89 68 01 00 00 E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_server_remove_pin", off + 29, syms_.fn_server_remove_pin);
    }

    // 17. g_knowledge_info_mgr (UIGamePlayControlRoot_VisioneLibrary)
    if (find_unique_pat("g_knowledge_info_mgr",
            "0F B7 97 88 01 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 0D ?? ?? ?? ?? 48 85 C0 4C 0F 45 C8",
            off)) {
        resolve_global("g_knowledge_info_mgr", off + 7, kMovRcxRip, 3, syms_.g_knowledge_info_mgr);
    }

    // 18. g_knowledge_group_info_mgr
    if (find_unique_pat("g_knowledge_group_info_mgr",
            "0F B7 56 0E 41 3B D6 74 35 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F",
            off)) {
        resolve_global("g_knowledge_group_info_mgr", off + 9, kMovRcxRip, 3, syms_.g_knowledge_group_info_mgr);
    }

    // 19. g_level_gimmick_info_mgr (Visione_Chip / Visione_Chip_Sector world placements)
    if (find_unique_pat("g_level_gimmick_info_mgr",
            "0F 84 ?? ?? 00 00 8B D6 48 8B 0D ?? ?? ?? ?? C5 F8 77 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85",
            off)) {
        resolve_global("g_level_gimmick_info_mgr", off + 8, kMovRcxRip, 3, syms_.g_level_gimmick_info_mgr);
    }

    // 20. g_world_mgr (+0x40 -> NPCScheduleManager for Bounty outlaw positions)
    if (find_unique_pat("g_world_mgr",
            "4C 8B 08 B9 FB 01 00 00 48 8B 05 ?? ?? ?? ?? 46 38 24 09 48 0F 45 05 ?? ?? ?? ?? 4C 8B 48 40",
            off)) {
        resolve_global("g_world_mgr", off + 8, kMovRaxRip, 3, syms_.g_world_mgr);
    }

    // 21. g_sys_gimmick_info_mgr (SystemGimmick knowledge table for Abyss Nexus teleporters)
    if (find_unique_pat("g_sys_gimmick_info_mgr",
            "03 CA FF E1 41 83 BE B4 00 00 00 00 0F 84 ?? ?? ?? ?? 41 0F B7 96 B8 00 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 41 8B 9E B4 00 00 00 0F B7 91 D8 02 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ??",
            off)) {
        resolve_global("g_sys_gimmick_info_mgr", off + 66, kMovRcxRip, 3, syms_.g_sys_gimmick_info_mgr);
    }

    // 22. g_node_info_mgr (NodeInfoManager landmark coordinates for naming Abyss Nexus pads)
    if (find_unique_pat("g_node_info_mgr",
            "C8 8B 01 89 45 B7 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 8B 01",
            off)) {
        resolve_global("g_node_info_mgr", off + 8, kMovRcxRip, 3, syms_.g_node_info_mgr);
    }

    // 23. g_ui_map_managers (UIMapManager global hash-set holding WorldMap and MiniMap roots, RVA 0x70D3710)
    if (find_unique_pat("g_ui_map_managers",
            "48 8D 05 ?? ?? ?? ?? 48 89 01 33 D2 E8 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 48 89 5C 24 48 BA 08 00 00 00 48 8D 4C 24 48 E8 ?? ?? ?? ?? 44 8B C8 8B 0D",
            off)) {
        static constexpr uint8_t kCmpDwordRip[2] = {0x83, 0x3D};
        uintptr_t mgr_va = 0;
        if (off + 0x11 + 7 <= srdata.size &&
            seh_resolve_rip_checked(srdata.data + off + 0x11, srdata.base_va + off + 0x11, kCmpDwordRip, 2, 2, 7, mgr_va) &&
            is_in_module(mgr_va, syms_.module_base, syms_.image_size)) {
            syms_.g_ui_map_managers = reinterpret_cast<uint8_t*>(mgr_va);
        }
    }

    // 24. fn_update_lg_map_icon (UIMapManager::updateLevelGimmickIcon, RVA 0x01043310)
    if (find_unique_pat("fn_update_lg_map_icon",
            "48 89 5C 24 08 44 89 4C 24 20 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 A0 48 81 EC 60 01 00 00 45 8B F9 41 8B F8 48 8B F2 4C 8B E9 48 8D 4D A0 E8",
            off)) {
        syms_.fn_update_lg_map_icon = srdata.base_va + off;
    }

    // 25. WorldMap CharacterTooltip position/show & tooltip-mode helpers (v1.0.0.3999: 0x100FE22)
    if (find_unique_pat("wm_char_tooltip_show",
            "48 8B 8E F0 05 00 00 66 44 89 ?? D0 00 00 00 C6 81 10 01 00 00 00 66 89 99 D2 00 00 00 E8 ?? ?? ?? ?? 48 8B 96 F0 05 00 00 48 8B CE E8 ?? ?? ?? ?? B2 04 48 8B CE E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_ui_control_show", off + 0x1D, syms_.fn_ui_control_show);
        resolve_call("fn_wm_position_show_tooltip", off + 0x2C, syms_.fn_wm_position_show_tooltip);
        resolve_call("fn_wm_set_tooltip_mode", off + 0x36, syms_.fn_wm_set_tooltip_mode);
    }

    // 25b. WorldMap hide-all-tooltips helper (0x14100842C: mov byte [r14+0xB5C], 0x0A; call fn_wm_hide_all_tooltips)
    if (find_unique_pat("wm_hide_all_tooltips",
            "41 C6 86 5C 0B 00 00 0A 49 8B CE E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_wm_hide_all_tooltips", off + 0x0B, syms_.fn_wm_hide_all_tooltips);
    }

    // 25c. WorldMap camera focus / center on world position (0x140FEE010)
    if (find_unique_pat("wm_focus_world_pos",
            "48 89 5C 24 10 57 48 83 EC 20 C5 FA 10 02 C5 FA 10 4A 08 C5 FA 11 44 24 30 C5 FA 10 81 B8 0A 00 00",
            off)) {
        syms_.fn_wm_focus_world_pos = srdata.base_va + off;
    }

    // 26. UI rich text setter used by UIGamePlayControlCharacterTooltip (0x011A9106)
    if (find_unique_pat("char_tooltip_set_text_and_unhide",
            "C6 44 24 28 00 45 33 C9 4C 8B 86 E0 00 00 00 48 8D 4D C0 E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_ui_set_rich_text", off + 0x13, syms_.fn_ui_set_rich_text);
    }

    // 27. UI hidden-class remover used to unhide CharacterTooltip description (0x011A9342)
    if (find_unique_pat("char_tooltip_unhide_desc",
            "48 8B 8E E8 00 00 00 48 8D 15 ?? ?? ?? ?? 48 8B 49 20 E8 ?? ?? ?? ?? EB",
            off)) {
        static constexpr uint8_t kLeaRdxRip[3] = {0x48, 0x8D, 0x15};
        if (off + 0x07 + 7 <= srdata.size) {
            uintptr_t hash_va = 0;
            if (seh_resolve_rip_checked(
                    srdata.data + off + 0x07, srdata.base_va + off + 0x07,
                    kLeaRdxRip, sizeof(kLeaRdxRip), 3, 7, hash_va) &&
                is_in_module(hash_va, syms_.module_base, syms_.image_size)) {
                syms_.g_ui_hide_class_hash = reinterpret_cast<const uint32_t*>(hash_va);
            }
        }
        resolve_call("fn_ui_remove_class", off + 0x12, syms_.fn_ui_remove_class);
    }

    // 28. g_ui_map_tex_info_mgr & g_ui_string_table (v1.0.0.3999: 0x00FF00C6)
    if (find_unique_pat("ui_map_tex_and_string_table",
            "41 8B D7 66 39 ?? 3E 48 8B 0D ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B7 51 3A 48 8B 0D ?? ?? ?? ??",
            off)) {
        resolve_global("g_ui_map_tex_info_mgr", off + 0x07, kMovRcxRip, 3, syms_.g_ui_map_tex_info_mgr);
        resolve_global("g_ui_string_table", off + 0x2B, kMovRcxRip, 3, syms_.g_ui_string_table);
    }

    // 29. Post-UI main-thread singleton frame vcall in 0x0ABBC80 (v1.0.0.4014: 0x0ABBF01, [world_sys+0x12C8]->vtable[24](dt))
    if (find_unique_pat("post_ui_main_thread_vcall",
            "48 8B 8F ?? ?? 00 00 C5 CA 59 8F ?? ?? 00 00 48 8B 01 FF 90 ?? ?? 00 00",
            off)) {
        if (off + 24 <= srdata.size) {
            const uint32_t obj_off = *reinterpret_cast<const uint32_t*>(srdata.data + off + 3);
            const uint32_t vt_off = *reinterpret_cast<const uint32_t*>(srdata.data + off + 20);
            if (obj_off >= 0x100u && obj_off < 0x4000u && (obj_off % 8u) == 0u &&
                vt_off >= 8u && vt_off < kMaxVtableSlots * sizeof(uintptr_t) && (vt_off % sizeof(uintptr_t)) == 0u) {
                syms_.world_sys_ui_frame_obj_offset = obj_off;
                syms_.ui_frame_vtable_slot = vt_off / static_cast<uint32_t>(sizeof(uintptr_t));
            } else {
                nax::Logger::instance().warn(
                    "AOB post_ui_main_thread_vcall resolved out-of-range offsets: obj_off=0x%X vt_off=0x%X.",
                    obj_off, vt_off);
            }
        }
    }

    // 30. TransformComponent::getSectorPos (0x00623A80)
    if (find_unique_pat("fn_transform_get_sector_pos",
            "40 53 48 81 EC 80 00 00 00 8B 81 BC 00 00 00 48 8B DA C5 FB 10 81 B4 00 00 00 C5 FB 10 89 F0 00 00 00",
            off)) {
        syms_.fn_transform_get_sector_pos = srdata.base_va + off;
    }

    // 31. ServerTransformActorComponent::slot[42] pre-teleport hook target (0x03041290)
    if (find_unique_pat("fn_server_transform_slot42",
            "48 89 5C 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 D0 FE FF FF 48 81 EC 30 02 00 00 44 0F B6 E2 48 8B F9 45 33 ED 48 8D 54 24 58 E8 ?? ?? ?? ?? 90 B9 FB 01 00 00 65 48 8B 04 25 58 00",
            off)) {
        syms_.fn_server_transform_slot42 = srdata.base_va + off;
    }

    // 32. ServerTransformActorComponent::slot[51] teleportToSectorPos (0x03040D90)
    if (find_unique_pat("fn_server_transform_tp_sector_pos",
            "48 89 5C 24 08 57 48 81 EC 20 01 00 00 C5 F8 29 B4 24 10 01 00 00 48 8B F9 4C 8B C2 48 8D 4C 24 30 C5 F8 28 F2 E8 ?? ?? ?? ??",
            off)) {
        syms_.fn_server_transform_tp_sector_pos = srdata.base_va + off;
    }

    // 33. UIStyle::getProperty & resolveStyleValue for DefaultIcon background-image (prop 0x26) (0x0101A07F)
    if (find_unique_pat("ui_style_get_prop_bg_image",
            "C6 85 C8 00 00 00 26 4C 8D 85 C8 00 00 00 48 8D 55 00 48 8B 4E 20 E8 ?? ?? ?? ?? 48 8D 4D 00 E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_ui_style_get_property", off + 0x16, syms_.fn_ui_style_get_property);
        resolve_call("fn_ui_style_resolve_value", off + 0x1F, syms_.fn_ui_style_resolve_value);
    }

    // 34. UIStyle::setPropertyString & UIStyle::clearProperty for DefaultIcon background-image (prop 0x26) (0x0078A67D)
    if (find_unique_pat("ui_style_set_prop_bg_image",
            "48 8B 4B 20 84 C0 74 20 C6 44 24 78 00 C6 44 24 70 26 4C 8D 4C 24 78 4C 8D 44 24 30 48 8D 54 24 70 E8 ?? ?? ?? ?? EB 0F C6 44 24 78 26 48 8D 54 24 78 E8 ?? ?? ?? ??",
            off)) {
        resolve_call("fn_ui_style_set_property_str", off + 0x21, syms_.fn_ui_style_set_property_str);
        resolve_call("fn_ui_style_clear_property", off + 0x32, syms_.fn_ui_style_clear_property);
    }

    // 35. g_npc_schedule_info_mgr (0x01017B60) for mapping World Map NPC icons -> CharacterStaticInfo -> real shop category icon
    if (find_unique_pat("g_npc_schedule_info_mgr",
            "BB FF FF FF FF 48 8B 45 A0 3B C3 0F 45 D8 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 83 79 58 00 74",
            off)) {
        resolve_global("g_npc_schedule_info_mgr", off + 16, kMovRcxRip, 3, syms_.g_npc_schedule_info_mgr);
    }

    // 36. cpp-grayscale-flag class hash + UIStyle class add/commit/markDirty (0x010357BC)
    if (find_unique_pat("ui_grayscale_and_class_add",
            "48 85 FF 75 47 48 8B 58 20 48 8B 03 48 8B 88 A0 00 00 00 48 85 C9 74 06 48 39 79 08 75 2E 83 3D ?? ?? ?? ?? 00 74 25 48 8D 15 ?? ?? ?? ?? 48 8B 4B 08 E8 ?? ?? ?? ?? 84 C0 74 11 48 8B 4B 08 E8 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ??",
            off)) {
        static constexpr uint8_t kLeaRdxRip[3] = {0x48, 0x8D, 0x15};
        if (off + 0x27 + 7 <= srdata.size) {
            uintptr_t hash_va = 0;
            if (seh_resolve_rip_checked(
                    srdata.data + off + 0x27, srdata.base_va + off + 0x27,
                    kLeaRdxRip, sizeof(kLeaRdxRip), 3, 7, hash_va) &&
                is_in_module(hash_va, syms_.module_base, syms_.image_size)) {
                syms_.g_cpp_grayscale_flag_hash = reinterpret_cast<const uint32_t*>(hash_va);
            }
        }
        resolve_call("fn_ui_class_add", off + 0x32, syms_.fn_ui_class_add);
        resolve_call("fn_ui_class_commit", off + 0x3F, syms_.fn_ui_class_commit);
        resolve_call("fn_ui_style_mark_dirty", off + 0x47, syms_.fn_ui_style_mark_dirty);
    }

    // 37. WorldMapIcon DefaultIcon background-image string setup (0x00FE7412)
    if (find_unique_pat("worldmap_icon_default_img_setup",
            "48 C7 45 D0 00 00 00 00 48 8D 05 ?? ?? ?? ?? 48 89 45 D0 C6 45 D8 06 C6 45 D8 02 48 8D 4D D0 E8 ?? ?? ?? ?? 48 8D 4D D0 E8 ?? ?? ?? ?? 48 8D 4D D0 E8 ?? ?? ?? ?? 90 48 8B 07 48 8B CF FF 90 18 01 00 00 48 8D 55 D0 48 8B 88 A8 12 03 00 E8 ?? ?? ?? ?? 84 C0 74 25 48 8B 87 18 01 00 00 48 8B 48 20 C6 45 20 00 C6 45 28 26 4C 8D 4D 20 4C 8D 45 D0 48 8D 55 28 E8 ?? ?? ?? ?? 90 48 8D 4D D0 E8 ?? ?? ?? ??",
            off)) {
        static constexpr uint8_t kLeaRaxRipEmpty[3] = {0x48, 0x8D, 0x05};
        if (off + 0x08 + 7 <= srdata.size) {
            uintptr_t empty_va = 0;
            if (seh_resolve_rip_checked(
                    srdata.data + off + 0x08, srdata.base_va + off + 0x08,
                    kLeaRaxRipEmpty, sizeof(kLeaRaxRipEmpty), 3, 7, empty_va) &&
                is_in_module(empty_va, syms_.module_base, syms_.image_size)) {
                syms_.g_empty_pa_str_buf = reinterpret_cast<void*>(empty_va);
            }
        }
        resolve_call("fn_pa_str_assign", off + 0x1F, syms_.fn_pa_str_assign);
        resolve_call("fn_pa_str_norm1", off + 0x28, syms_.fn_pa_str_norm1);
        resolve_call("fn_pa_str_norm2", off + 0x31, syms_.fn_pa_str_norm2);
        resolve_call("fn_pa_str_dtor", off + 0x80, syms_.fn_pa_str_dtor);
    }

    // 38. g_npc_info_mgr & g_shop_info_mgr via CharacterStaticInfo+0xA4 -> NpcInfo+0x12 -> ShopInfo (0x00FE6A57)
    if (find_unique_pat("npc_and_shop_info_mgrs",
            "0F B7 B9 A4 00 00 00 8B D7 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 F7 41 18 00 02 00 00",
            off)) {
        if (!syms_.g_npc_info_mgr) {
            resolve_global("g_npc_info_mgr", off + 0x09, kMovRcxRip, 3, syms_.g_npc_info_mgr);
        }
        resolve_global("g_shop_info_mgr", off + 0x73, kMovRcxRip, 3, syms_.g_shop_info_mgr);
    }

    g_server_syms = syms_;
    g_server_syms_ready.store(syms_.can_manage_pins(), std::memory_order_release);

    nax::Logger::instance().info(
        "QuestHelper symbols resolved: quests=%d nearby=%d pins=%d memories=%d bounties=%d teleporters=%d mapHooks=%d uiFrameSingleton=%d mapTooltips=%d iconArtCopy=%d merchantIcons=%d carryTeleport=%d",
        syms_.can_read_quests() ? 1 : 0,
        syms_.can_scan_nearby_world() ? 1 : 0,
        syms_.can_manage_pins() ? 1 : 0,
        syms_.can_read_memory_fragments() ? 1 : 0,
        syms_.can_read_bounties() ? 1 : 0,
        syms_.can_read_teleporters() ? 1 : 0,
        (syms_.g_ui_map_managers != nullptr && syms_.g_game_client != nullptr) ? 1 : 0,
        (syms_.world_sys_ui_frame_obj_offset != 0u && syms_.ui_frame_vtable_slot != 0u) ? 1 : 0,
        syms_.can_show_world_map_tooltips() ? 1 : 0,
        syms_.can_copy_ui_style_image() ? 1 : 0,
        syms_.can_reveal_unknown_merchants() ? 1 : 0,
        syms_.can_preserve_carried_on_teleport() ? 1 : 0);

    return syms_.can_read_quests();
}

bool QuestGameBridge::ensure_tick_vtable_hook(SimulationTickFn hook_fn, std::atomic<SimulationTickFn>& out_orig_fn) {
    TickObjProbe probe{};
    bool already_hooked = false;
    if (!seh_probe_tick_obj(syms_, hooked_tick_obj_, hooked_vtable_ptr_, hook_fn, probe, already_hooked)) {
        return false;
    }
    if (already_hooked) {
        return true;
    }

    // Allocate [0]=RTTI COL, [1..slot_count]=vtable, [1+slot_count]=0 sentinel,
    // [2+slot_count]=chain magic, [3+slot_count]=chain count, [4+slot_count..]=chain entries.
    auto storage = std::make_unique<uintptr_t[]>(probe.slot_count + 4 + kMaxVtableChainEntries);
    const SimulationTickFn prev_orig = out_orig_fn.load(std::memory_order_acquire);
    out_orig_fn.store(reinterpret_cast<SimulationTickFn>(probe.orig_fn_va), std::memory_order_release);

    if (!seh_copy_and_cas_vtable(probe, storage.get(), reinterpret_cast<uintptr_t>(hook_fn))) {
        out_orig_fn.store(prev_orig, std::memory_order_release);
        return false;
    }

    hooked_tick_obj_ = probe.tick_obj;
    hooked_vtable_ptr_ = storage.get() + 1;
    retired_vtables_.push_back(std::move(storage));

    nax::Logger::instance().info(
        "Installed QuestHelper simulation tick hook on tick_obj=0x%llX (slots=%zu, chained=%d).",
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hooked_tick_obj_)),
        probe.slot_count,
        probe.chained_from_other_asi ? 1 : 0);
    return true;
}

bool QuestGameBridge::ensure_ui_map_vtable_hooks() {
    if (!syms_.g_ui_map_managers || !syms_.g_game_client || g_server_shutdown.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(ui_map_hook_mutex_);

    LiveUiMapTarget wm{};
    LiveUiMapTarget mm{};
    if (!seh_discover_live_ui_map_targets(syms_, wm, mm) || !wm.obj) {
        g_ui_map_hooks_active.store(false, std::memory_order_release);
        g_ui_map_world_hook_active.store(false, std::memory_order_release);
        return false;
    }

    // Check if our active non-map UI-thread frame control hook is already live and ticking.
    const uint64_t now_ms = GetTickCount64();
    void* cur_obj = g_active_ui_frame_obj.load(std::memory_order_acquire);
    HookedUiFrameSlot* cur_slot = find_hooked_ui_frame_slot(cur_obj);
    void* stale_ctrl_to_avoid = nullptr;
    if (cur_slot) {
        uintptr_t* cur_our_vt = cur_slot->our_vt.load(std::memory_order_acquire);
        const size_t cur_hooked_slot = cur_slot->hooked_slot.load(std::memory_order_acquire);
        if (cur_our_vt &&
            seh_is_tracked_ui_frame_obj_alive(syms_, cur_obj) &&
            is_non_map_ui_frame_candidate(cur_obj, cur_our_vt, wm.obj, wm.vt, mm.obj, mm.vt)) {
            uintptr_t* live_vt = seh_read_obj_vtable(cur_obj);
            const uint64_t last_ms = cur_slot->last_tick_ms.load(std::memory_order_acquire);
            const bool ticking_recently = (last_ms == 0 || now_ms < last_ms || (now_ms - last_ms) <= 5000u);
            const bool our_vt_present = live_vt &&
                (live_vt == cur_our_vt || seh_ui_frame_vtable_has_our_hook(live_vt, cur_hooked_slot));
            const bool is_primary_singleton = (cur_obj == seh_read_ui_frame_singleton(syms_));
            // If our hook is still ticking (including when a sibling mod cloned our vtable and wrapped
            // our hooked slot to call through to us), keep it active and never re-hook it into a recursion cycle.
            if (ticking_recently && (our_vt_present || last_ms != 0)) {
                g_ui_map_hooks_active.store(true, std::memory_order_release);
                g_ui_map_world_hook_active.store(true, std::memory_order_release);
                return true;
            }
            // Never downgrade the permanent post-UI singleton on a >5s main-thread stall (e.g. shader hitch or alt-tab).
            if (our_vt_present && (is_primary_singleton || !g_world_ready_atomic.load(std::memory_order_acquire))) {
                g_ui_map_hooks_active.store(true, std::memory_order_release);
                g_ui_map_world_hook_active.store(true, std::memory_order_release);
                return true;
            }
            stale_ctrl_to_avoid = cur_obj;
        }
    }

    UiFrameControlProbe probe{};
    UiFrameProbeDiag probe_diag{};
    bool found_target = seh_probe_ui_frame_singleton(syms_, wm, mm, stale_ctrl_to_avoid, probe, &probe_diag);
    if (!found_target && stale_ctrl_to_avoid != nullptr) {
        found_target = seh_probe_ui_frame_singleton(syms_, wm, mm, nullptr, probe, &probe_diag);
    }
    if (!found_target) {
        found_target = seh_find_non_map_ui_frame_control(syms_, wm, mm, stale_ctrl_to_avoid, probe, &probe_diag);
        if (!found_target && stale_ctrl_to_avoid != nullptr) {
            found_target = seh_find_non_map_ui_frame_control(syms_, wm, mm, nullptr, probe, &probe_diag);
        }
    }
    if (!found_target) {
        static bool logged_probe_fail = false;
        if (!logged_probe_fail) {
            logged_probe_fail = true;
            nax::Logger::instance().info(
                "Non-map UI frame hook probe deferred: singleton=0x%llX (vt=0x%llX slots=%zu rtti='%s' reason=%s) world_sys=0x%llX ui_sys=0x%llX ctx_cnt=%u active_mgrs=%u scanned_ctrls=%u",
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe_diag.singleton_obj)),
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe_diag.singleton_vt)),
                probe_diag.singleton_slots,
                probe_diag.singleton_rtti[0] ? probe_diag.singleton_rtti : "<none>",
                probe_diag.singleton_reject ? probe_diag.singleton_reject : "?",
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe_diag.world_sys)),
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe_diag.ui_sys)),
                probe_diag.ctx_cnt,
                probe_diag.active_mgrs,
                probe_diag.scanned_ctrls);
        }
        g_ui_map_hooks_active.store(false, std::memory_order_release);
        g_ui_map_world_hook_active.store(false, std::memory_order_release);
        return false;
    }

    // Reuse an existing slot for probe.obj if we previously hooked it, otherwise claim a free slot,
    // or reclaim a slot whose target is no longer live and has been idle for >30s.
    HookedUiFrameSlot* target_slot = find_hooked_ui_frame_slot(probe.obj);
    if (!target_slot) {
        for (size_t i = 0; i < kMaxUiFrameHooks; ++i) {
            if (g_ui_frame_slots[i].obj.load(std::memory_order_acquire) == nullptr) {
                target_slot = &g_ui_frame_slots[i];
                break;
            }
        }
    }
    if (!target_slot) {
        for (size_t i = 0; i < kMaxUiFrameHooks; ++i) {
            void* old_obj = g_ui_frame_slots[i].obj.load(std::memory_order_acquire);
            const uint64_t old_tick = g_ui_frame_slots[i].last_tick_ms.load(std::memory_order_acquire);
            if (old_obj && old_obj != cur_obj &&
                !seh_is_tracked_ui_frame_obj_alive(syms_, old_obj) &&
                now_ms >= old_tick && (now_ms - old_tick) > 30000u) {
                target_slot = &g_ui_frame_slots[i];
                break;
            }
        }
    }
    if (!target_slot) {
        g_ui_map_hooks_active.store(false, std::memory_order_release);
        g_ui_map_world_hook_active.store(false, std::memory_order_release);
        return false;
    }

    auto storage = std::make_unique<uintptr_t[]>(probe.slot_count + 2);
    uintptr_t* new_vt_ptr = storage.get() + 1;

    void* prev_obj = target_slot->obj.load(std::memory_order_acquire);
    uintptr_t* prev_orig_vt = target_slot->orig_vt.load(std::memory_order_acquire);
    uintptr_t* prev_our_vt = target_slot->our_vt.load(std::memory_order_acquire);
    size_t prev_slot_count = target_slot->slot_count.load(std::memory_order_acquire);
    size_t prev_hooked_slot = target_slot->hooked_slot.load(std::memory_order_acquire);
    FnUiMapUpdate prev_upd = target_slot->orig_update.load(std::memory_order_acquire);
    uint64_t prev_tick = target_slot->last_tick_ms.load(std::memory_order_acquire);

    // Unpublish obj before mutating slot fields if reclaiming a dead slot from another object.
    if (prev_obj != probe.obj) {
        target_slot->obj.store(nullptr, std::memory_order_release);
    }
    target_slot->our_vt.store(nullptr, std::memory_order_release);
    target_slot->orig_vt.store(probe.orig_vt, std::memory_order_release);
    target_slot->slot_count.store(probe.slot_count, std::memory_order_release);
    target_slot->hooked_slot.store(probe.hooked_slot, std::memory_order_release);
    target_slot->orig_update.store(probe.orig_update, std::memory_order_release);
    target_slot->last_tick_ms.store(now_ms, std::memory_order_release);
    target_slot->obj.store(probe.obj, std::memory_order_release);

    // Pre-reserve retired_ui_map_vtables_ before CAS-publishing storage so push_back cannot throw
    // and destroy storage while probe.obj's vtable pointer already points to storage.get() + 1.
    retired_ui_map_vtables_.reserve(retired_ui_map_vtables_.size() + 1u);

    // Install the new target's vtable BEFORE restoring any previous target so a failed CAS
    // never leaves us unhooked with inconsistent active flags.
    if (!seh_install_ui_frame_vtable(probe, storage.get())) {
        target_slot->obj.store(nullptr, std::memory_order_release);
        target_slot->our_vt.store(prev_our_vt, std::memory_order_release);
        target_slot->orig_vt.store(prev_orig_vt, std::memory_order_release);
        target_slot->slot_count.store(prev_slot_count, std::memory_order_release);
        target_slot->hooked_slot.store(prev_hooked_slot, std::memory_order_release);
        target_slot->orig_update.store(prev_upd, std::memory_order_release);
        target_slot->last_tick_ms.store(prev_tick, std::memory_order_release);
        target_slot->obj.store(prev_obj, std::memory_order_release);
        return false;
    }

    target_slot->our_vt.store(new_vt_ptr, std::memory_order_release);
    g_active_ui_frame_obj.store(probe.obj, std::memory_order_release);
    retired_ui_map_vtables_.push_back(std::move(storage));

    if (cur_slot && cur_obj != probe.obj && seh_is_tracked_ui_frame_obj_alive(syms_, cur_obj)) {
        uintptr_t* old_orig = cur_slot->orig_vt.load(std::memory_order_acquire);
        uintptr_t* old_our = cur_slot->our_vt.load(std::memory_order_acquire);
        seh_cas_restore_vtable(cur_obj, old_orig, old_our);
    }
    g_ui_map_hooks_active.store(true, std::memory_order_release);
    g_ui_map_world_hook_active.store(true, std::memory_order_release);
    g_tp_sync_requested.store(true, std::memory_order_release);
    g_mirror_sync_requested.store(true, std::memory_order_release);

    nax::Logger::instance().info(
        "Installed non-map UI-thread frame hook on obj=0x%llX (class='%s', hook_slot=%zu, slots=%zu, chained=%d, orig_vt=0x%llX); WorldMap/MiniMap vtables left untouched.",
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe.obj)),
        probe.rtti_name[0] ? probe.rtti_name : "<unknown>",
        probe.hooked_slot,
        probe.slot_count,
        probe.chained_from_other_asi ? 1 : 0,
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe.orig_vt)));
    return true;
}

void QuestGameBridge::restore_ui_map_vtable_hooks() noexcept {
    std::lock_guard<std::mutex> lock(ui_map_hook_mutex_);
    g_ui_map_hooks_active.store(false, std::memory_order_release);
    g_ui_map_world_hook_active.store(false, std::memory_order_release);
    g_active_ui_frame_obj.store(nullptr, std::memory_order_release);

    for (size_t i = 0; i < kMaxUiFrameHooks; ++i) {
        void* ctrl = g_ui_frame_slots[i].obj.load(std::memory_order_acquire);
        uintptr_t* orig_vt = g_ui_frame_slots[i].orig_vt.load(std::memory_order_acquire);
        uintptr_t* our_vt = g_ui_frame_slots[i].our_vt.load(std::memory_order_acquire);
        if (!ctrl || !orig_vt || !our_vt) {
            continue;
        }
        if (!seh_is_tracked_ui_frame_obj_alive(syms_, ctrl)) {
            continue;
        }
        seh_cas_restore_vtable(ctrl, orig_vt, our_vt);
    }
}

void QuestGameBridge::reset_active_pin_on_reload() noexcept {
    reset_all_ui_map_drawn_states();
    clear_pending_tp_locks();
    const bool was_ready = g_world_ready_atomic.exchange(false, std::memory_order_acq_rel);
    if (was_ready) {
        g_tooltip_reset_requested.store(true, std::memory_order_release);
        g_reload_cleanup_requested.store(true, std::memory_order_release);
        g_tp_sync_requested.store(true, std::memory_order_release);
        uint32_t exp_tp = 2u;
        if (g_pending_carried_tp.state.compare_exchange_strong(
                exp_tp, 3u, std::memory_order_acq_rel, std::memory_order_acquire)) {
            g_pending_carried_tp.catchee_actor_key = 0u;
            g_pending_carried_tp.player_actor_key = 0u;
            g_pending_carried_tp.state.store(0u, std::memory_order_release);
        }
        last_quest_map_sync_ms_ = 0;
        item_name_cache_.clear();
        gimmick_drop_cache_.clear();
        char_drop_cache_.clear();
    }
    std::unique_lock<std::mutex> lock(pin_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return;
    }
    if (active_pin_.has_mod_pin || pin_in_flight_) {
        active_pin_ = ActivePinStatus{};
        pending_pin_label_.clear();
        pin_in_flight_ = false;
        pin_in_flight_since_ms_ = 0;
        publish_desired_mod_pin(false, 0.0f, 0.0f, 0.0f, {});
    }
}

bool QuestGameBridge::update_world_readiness(uint64_t now_ms, bool& out_world_ready) noexcept {
    RawPlayerState ps{};
    if (!seh_read_player_state(syms_, ps) || !ps.ready) {
        world_ready_since_ms_ = 0;
        out_world_ready = false;
        reset_active_pin_on_reload();
        return false;
    }
    if (world_ready_since_ms_ == 0 || now_ms < world_ready_since_ms_) {
        world_ready_since_ms_ = now_ms;
    }
    out_world_ready = ((now_ms - world_ready_since_ms_) >= kPostLoadSettleMs);
    const bool prev_ready = g_world_ready_atomic.exchange(out_world_ready, std::memory_order_acq_rel);
    if (!prev_ready && out_world_ready) {
        g_mirror_sync_requested.store(true, std::memory_order_release);
    }
    return true;
}

bool QuestGameBridge::build_static_caches_once() {
    if (caches_built_) {
        return true;
    }
    InfoMgrView missions{};
    if (!seh_get_info_mgr_view(syms_.g_mission_info_mgr, missions)) {
        return false;
    }
    mission_key_to_idx_.clear();
    const uint32_t limit = std::min<uint32_t>(missions.count, 0xFFFFu);
    mission_key_to_idx_.reserve(limit);
    for (uint32_t i = 0; i < limit; ++i) {
        uint32_t mkey = 0;
        const uint8_t* np = nullptr;
        const uint8_t* ip = nullptr;
        if (seh_read_info_entry(missions, i, mkey, np, ip)) {
            mission_key_to_idx_[mkey] = static_cast<uint16_t>(i);
        }
    }
    caches_built_ = !mission_key_to_idx_.empty();
    return caches_built_;
}

void QuestGameBridge::build_memory_fragment_cache_once() {
    if (memory_cache_built_ || !syms_.can_read_memory_fragments()) {
        return;
    }
    L10nPoolView l10n{};
    InfoMgrView kn_view{};
    InfoMgrView kg_view{};
    InfoMgrView lg_view{};
    if (!seh_get_l10n_pool(syms_.g_l10n_mgr, l10n) ||
        !seh_get_info_mgr_view(syms_.g_knowledge_info_mgr, kn_view) ||
        !seh_get_info_mgr_view(syms_.g_knowledge_group_info_mgr, kg_view) ||
        !seh_get_info_mgr_view(syms_.g_level_gimmick_info_mgr, lg_view)) {
        return;
    }

    struct KnMeta {
        uint16_t kn_idx = 0xFFFFu;
        uint32_t kn_key = 0;
        std::string internal_name;
        std::string title;
        std::string desc;
        std::string group_label;
        WorldRegion region = WorldRegion::All;
    };

    std::unordered_map<uint16_t, KnMeta> kn_by_chip_id;
    kn_by_chip_id.reserve(512);
    const uint32_t kn_limit = std::min<uint32_t>(kn_view.count, 0xFFFFu);
    for (uint32_t i = 0; i < kn_limit; ++i) {
        uint32_t kkey = 0;
        const uint8_t* knp = nullptr;
        uint16_t chip_id = 0xFFFFu;
        const uint8_t* loc_title = nullptr;
        const uint8_t* loc_desc = nullptr;
        uint16_t grp_idx = 0xFFFFu;
        if (!seh_read_knowledge_info_meta(kn_view, i, kkey, knp, chip_id, loc_title, loc_desc, grp_idx)) {
            continue;
        }
        if (chip_id == 0xFFFFu) {
            continue;
        }
        KnMeta meta{};
        meta.kn_idx = static_cast<uint16_t>(i);
        meta.kn_key = kkey;
        meta.internal_name = read_pa_str(knp);
        meta.title = read_loc_str(l10n, loc_title);
        if (meta.title.empty()) {
            meta.title = meta.internal_name;
        }
        meta.desc = read_loc_str(l10n, loc_desc);
        std::string grp_internal;
        if (grp_idx != 0xFFFFu && grp_idx < kg_view.count) {
            const uint8_t* gnp = nullptr;
            const uint8_t* gloc = nullptr;
            if (seh_read_knowledge_group_loc(kg_view, grp_idx, gnp, gloc)) {
                grp_internal = read_pa_str(gnp);
                meta.group_label = read_loc_str(l10n, gloc);
                meta.region = classify_region_from_identifier(grp_internal);
            }
        }
        const bool is_visione_memory =
            contains_icase(grp_internal, "VisioneReadMemory") ||
            contains_icase(meta.internal_name, "Visione_Chip") ||
            contains_icase(meta.internal_name, "Readmemory");
        if (!is_visione_memory) {
            continue;
        }
        if (meta.region == WorldRegion::All) {
            meta.region = classify_region_from_identifier(meta.internal_name);
        }
        kn_by_chip_id.emplace(chip_id, std::move(meta));
    }

    cached_memory_fragments_.clear();
    cached_memory_fragments_.reserve(300);
    std::unordered_set<uint16_t> seen_kn_idxs;

    for (uint32_t li = 0; li < lg_view.count; ++li) {
        uint32_t lkey = 0;
        const uint8_t* lnp = nullptr;
        const uint8_t* lip = nullptr;
        if (!seh_read_info_entry(lg_view, li, lkey, lnp, lip)) {
            continue;
        }
        const std::string lname = read_pa_str(lnp);
        if (!is_hideable_learned_memory_level_gimmick(lname)) {
            continue;
        }
        const uint8_t* arr = nullptr;
        uint32_t cnt = 0;
        if (!seh_read_level_gimmick_scene_array(lg_view, li, arr, cnt)) {
            continue;
        }
        for (uint32_t j = 0; j < cnt; ++j) {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            uint16_t chip_id = 0xFFFFu;
            if (!seh_read_level_gimmick_scene_entry(arr, j, x, y, z, chip_id)) {
                continue;
            }
            if (chip_id == 0xFFFFu || !is_coord_nonzero(x, y, z)) {
                continue;
            }
            const auto it = kn_by_chip_id.find(chip_id);
            if (it == kn_by_chip_id.end()) {
                continue;
            }
            if (!seen_kn_idxs.insert(it->second.kn_idx).second) {
                continue;
            }
            MemoryFragmentEntry mf{};
            mf.knowledge_idx = it->second.kn_idx;
            mf.knowledge_key = it->second.kn_key;
            mf.vision_chip_id = chip_id;
            mf.internal_name = it->second.internal_name;
            mf.title = it->second.title;
            mf.description = it->second.desc;
            mf.group_label = it->second.group_label;
            mf.region = it->second.region;
            mf.x = x;
            mf.y = y;
            mf.z = z;
            cached_memory_fragments_.push_back(std::move(mf));
        }
    }

    if (!cached_memory_fragments_.empty()) {
        memory_cache_built_ = true;
        nax::Logger::instance().info(
            "QuestHelper cached %zu Visione Memory Fragments from LevelGimmickSceneObjectInfoManager.",
            cached_memory_fragments_.size());
    }
}

bool QuestGameBridge::ensure_vanilla_map_icon_backups_locked() {
    if (!vanilla_map_icon_backups_.empty() || !vanilla_map_teleporter_backups_.empty()) {
        return true;
    }
    if (!syms_.g_level_gimmick_info_mgr) {
        return false;
    }
    InfoMgrView lg_view{};
    if (!seh_get_info_mgr_view(syms_.g_level_gimmick_info_mgr, lg_view)) {
        return false;
    }
    for (uint32_t li = 0; li < lg_view.count; ++li) {
        uint32_t lkey = 0;
        const uint8_t* lnp = nullptr;
        const uint8_t* lip = nullptr;
        if (!seh_read_info_entry(lg_view, li, lkey, lnp, lip)) {
            continue;
        }
        const std::string lname = read_pa_str(lnp);
        if (is_hideable_learned_memory_level_gimmick(lname)) {
            uint16_t tex18 = 0xFFFFu;
            uint16_t tex1e = 0xFFFFu;
            if (seh_read_level_gimmick_map_icons(lip, tex18, tex1e) &&
                (tex18 != 0xFFFFu || tex1e != 0xFFFFu)) {
                VanillaMapIconBackup bak{};
                bak.info_ptr = const_cast<uint8_t*>(lip);
                bak.orig_tex18 = tex18;
                bak.orig_tex1e = tex1e;
                bak.hidden = false;
                vanilla_map_icon_backups_.push_back(bak);
            }
        } else if (lname == "AbyssRuins_Field" || lname == "AbyssRuins_Field_DLC01" ||
                   lname == "AbyssRuins_Housing" || lname == "AbyssRuins_AbyssIsland" ||
                   lname == "AbyssRuins_AbyssIsland_BossRush" || lname == "AbyssRuins_AbyssIsland_Quest") {
            uint8_t vis0b = 1;
            uint16_t t16 = 0xFFFFu, t18 = 0xFFFFu, t1e = 0xFFFFu, t20 = 0xFFFFu;
            if (seh_read_level_gimmick_teleporter_icons(lip, vis0b, t16, t18, t1e, t20) &&
                (t18 != 0xFFFFu || t1e != 0xFFFFu)) {
                VanillaMapTeleporterBackup tb{};
                tb.lg_idx = li;
                tb.info_ptr = const_cast<uint8_t*>(lip);
                tb.orig_vis0b = vis0b;
                tb.orig_tex16 = t16;
                tb.orig_tex18 = t18;
                tb.orig_tex1e = t1e;
                tb.orig_tex20 = t20;
                tb.is_sky_island = (t18 == 0xFFFFu && t1e != 0xFFFFu);
                tb.is_open_world = (lname == "AbyssRuins_Field" || lname == "AbyssRuins_Field_DLC01" ||
                                    lname == "AbyssRuins_AbyssIsland" || lname == "AbyssRuins_Housing");
                tb.revealed = false;
                vanilla_map_teleporter_backups_.push_back(tb);
            }
        }
    }
    ensure_early_teleporter_kn_table_locked();
    return !vanilla_map_icon_backups_.empty() || !vanilla_map_teleporter_backups_.empty();
}

void QuestGameBridge::ensure_early_teleporter_kn_table_locked() {
    if (early_tp_kn_table_built_ || vanilla_map_teleporter_backups_.empty()) {
        return;
    }
    if (!syms_.g_level_gimmick_info_mgr || !syms_.g_gimmick_info_mgr || !syms_.g_sys_gimmick_info_mgr) {
        return;
    }
    InfoMgrView lg_view{};
    InfoMgrView gim_view{};
    InfoMgrView sys_view{};
    if (!seh_get_info_mgr_view(syms_.g_level_gimmick_info_mgr, lg_view) ||
        !seh_get_info_mgr_view(syms_.g_gimmick_info_mgr, gim_view) ||
        !seh_get_info_mgr_view(syms_.g_sys_gimmick_info_mgr, sys_view)) {
        return;
    }

    std::unordered_map<uint16_t, std::unordered_map<uint32_t, std::pair<uint16_t, uint32_t>>> sys_cache;
    auto resolve_kn = [&](uint16_t gim_idx, uint32_t b4, uint16_t& out_kn, uint32_t& out_req) -> bool {
        auto it = sys_cache.find(gim_idx);
        if (it == sys_cache.end()) {
            std::unordered_map<uint32_t, std::pair<uint16_t, uint32_t>> tbl;
            uint16_t sys_idx = 0xFFFFu;
            const uint8_t* sarr = nullptr;
            uint32_t scnt = 0;
            if (seh_read_gimmick_sys_idx(gim_view, gim_idx, sys_idx) &&
                seh_read_sys_gimmick_kn_table(sys_view, sys_idx, sarr, scnt)) {
                tbl.reserve(scnt);
                for (uint32_t k = 0; k < scnt; ++k) {
                    uint32_t eb4 = 0, ereq = 1;
                    uint16_t ekn = 0xFFFFu;
                    if (seh_read_sys_gimmick_kn_entry(sarr, k, eb4, ekn, ereq) && ekn != 0xFFFFu) {
                        tbl[eb4] = {ekn, ereq};
                    }
                }
            }
            it = sys_cache.emplace(gim_idx, std::move(tbl)).first;
        }
        const auto kit = it->second.find(b4);
        if (kit == it->second.end()) {
            return false;
        }
        out_kn = kit->second.first;
        out_req = kit->second.second;
        return true;
    };

    auto table = std::make_unique<TpKnLookupTable>();
    table->rows.reserve(320);

    for (const auto& tb : vanilla_map_teleporter_backups_) {
        const uint8_t* arr = nullptr;
        uint32_t cnt = 0;
        if (!seh_read_level_gimmick_scene_array(lg_view, tb.lg_idx, arr, cnt)) {
            continue;
        }
        for (uint32_t j = 0; j < cnt; ++j) {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            uint32_t b4 = 0;
            uint16_t gim_idx = 0xFFFFu;
            if (!seh_read_level_gimmick_teleporter_entry(arr, j, x, y, z, b4, gim_idx) ||
                !is_coord_nonzero(x, y, z) || b4 == 0 || gim_idx == 0xFFFFu) {
                continue;
            }
            uint16_t kn_idx = 0xFFFFu;
            uint32_t req_lvl = 1;
            if (!resolve_kn(gim_idx, b4, kn_idx, req_lvl) || kn_idx == 0xFFFFu) {
                continue;
            }
            TpKnLookupRow row{};
            row.lg_scene_key = (static_cast<uint64_t>(tb.lg_idx) << 32) | static_cast<uint64_t>(j);
            row.lg_idx = tb.lg_idx;
            row.scene_idx = j;
            row.kn_idx = kn_idx;
            row.req_level = req_lvl;
            row.x = x;
            row.y = y;
            row.z = z;
            row.is_sky_island = tb.is_sky_island;
            row.is_open_world = tb.is_open_world;
            table->rows.push_back(row);
        }
    }

    if (table->rows.empty()) {
        return;
    }

    std::sort(table->rows.begin(), table->rows.end(),
        [](const TpKnLookupRow& a, const TpKnLookupRow& b) {
            return a.lg_scene_key < b.lg_scene_key;
        });

    const size_t count = table->rows.size();
    g_tp_kn_table_owner = std::move(table);
    g_tp_kn_table_ptr.store(g_tp_kn_table_owner.get(), std::memory_order_release);
    early_tp_kn_table_built_ = true;
    nax::Logger::instance().info(
        "Built immutable Abyss Nexus (lg_idx, scene_idx) -> knowledge lookup table (%zu pads) for map icon differentiation.",
        count);
}

void QuestGameBridge::apply_vanilla_map_filters_locked(bool hide_memories, bool reveal_teleporters) {
    uint32_t mem_changed = 0;
    for (auto& bak : vanilla_map_icon_backups_) {
        if (bak.hidden == hide_memories || !bak.info_ptr) {
            continue;
        }
        const uint16_t t18 = hide_memories ? 0xFFFFu : bak.orig_tex18;
        const uint16_t t1e = hide_memories ? 0xFFFFu : bak.orig_tex1e;
        if (seh_write_level_gimmick_map_icons(bak.info_ptr, t18, t1e)) {
            bak.hidden = hide_memories;
            ++mem_changed;
        }
    }
    if (mem_changed > 0) {
        nax::Logger::instance().info(
            "Vanilla World Map & Minimap learned Visione Memory icons %s (%u LevelGimmick rows updated).",
            hide_memories ? "hidden" : "restored",
            mem_changed);
    }

    // Leave LevelGimmickSceneObjectInfo+0x0B at vanilla (1) so the engine natively spawns only
    // already-unlocked Abyss Nexus pads in Blue (0x0100/0x0101). Unenabled pads are added solely
    // as Grey/Disabled (0x0103/0x0104) with WorldMapIcon+0x2A6=0 on the UI thread inside
    // nax_qh_ui_frame_update_hook, so unenabled pads can never spawn as fast-travelable Blue.
    const bool prev_reveal = g_reveal_teleporters_atomic.exchange(reveal_teleporters, std::memory_order_acq_rel);
    if (prev_reveal != reveal_teleporters) {
        g_tp_sync_requested.store(true, std::memory_order_release);
    }
    g_logged_reveal_deferred.store(false, std::memory_order_release);
}

bool QuestGameBridge::prepare_vanilla_map_filters(bool hide_memories, bool reveal_teleporters) {
    std::lock_guard<std::mutex> lock(vanilla_map_mutex_);
    if (!ensure_vanilla_map_icon_backups_locked()) {
        return false;
    }
    ensure_early_teleporter_kn_table_locked();
    apply_vanilla_map_filters_locked(hide_memories, reveal_teleporters);
    const bool can_build_tp_table =
        (syms_.g_gimmick_info_mgr != nullptr && syms_.g_sys_gimmick_info_mgr != nullptr &&
         !vanilla_map_teleporter_backups_.empty());
    if (!can_build_tp_table) {
        return true;
    }
    return early_tp_kn_table_built_;
}

void QuestGameBridge::apply_vanilla_map_filters(bool hide_memories, bool reveal_teleporters) {
    std::lock_guard<std::mutex> lock(vanilla_map_mutex_);
    if (!ensure_vanilla_map_icon_backups_locked()) {
        return;
    }
    ensure_early_teleporter_kn_table_locked();
    apply_vanilla_map_filters_locked(hide_memories, reveal_teleporters);
}

void QuestGameBridge::sync_live_teleporter_map_icons(bool reveal_teleporters) {
    if (g_server_shutdown.load(std::memory_order_acquire)) {
        return;
    }
    const bool prev_reveal = g_reveal_teleporters_atomic.exchange(reveal_teleporters, std::memory_order_acq_rel);
    if (prev_reveal != reveal_teleporters) {
        g_tp_sync_requested.store(true, std::memory_order_release);
    }
    // Keep the non-map UI-thread frame hook active; all WorldMap & MiniMap icon additions,
    // removals, and isTeleportable=0 locks execute exclusively on the UI thread.
    ensure_ui_map_vtable_hooks();
}

void QuestGameBridge::set_minimap_mirror_options(bool enable_mirror, UiLanguage lang) noexcept {
    g_mirror_minimap_icons_atomic.store(enable_mirror, std::memory_order_release);
    g_ui_language_atomic.store(static_cast<uint8_t>(lang), std::memory_order_release);
}

void QuestGameBridge::sync_mirrored_minimap_icons(bool enable_mirror) {
    g_mirror_minimap_icons_atomic.store(enable_mirror, std::memory_order_release);
    if (g_server_shutdown.load(std::memory_order_acquire)) {
        return;
    }

    ensure_ui_map_vtable_hooks();
    // Delegate all WorldMap/MiniMap container seeding, addIcon, removeIcon, and +0x2A8 writes
    // exclusively to the UI thread inside nax_qh_ui_frame_update_hook to avoid cross-thread races.
    if (enable_mirror) {
        g_mirror_disable_requested.store(false, std::memory_order_release);
        g_mirror_sync_requested.store(true, std::memory_order_release);
    } else {
        g_mirror_sync_requested.store(false, std::memory_order_release);
        g_mirror_disable_requested.store(true, std::memory_order_release);
        g_tooltip_reset_requested.store(true, std::memory_order_release);
    }
}

void QuestGameBridge::sync_unknown_merchant_map_icons(bool reveal_unknown_merchants) noexcept {
    const bool prev = g_reveal_unknown_merchants_atomic.exchange(reveal_unknown_merchants, std::memory_order_acq_rel);
    if (g_server_shutdown.load(std::memory_order_acquire)) {
        return;
    }
    if (reveal_unknown_merchants) {
        g_merchant_disable_requested.store(false, std::memory_order_release);
        if (!prev) {
            g_merchant_sync_requested.store(true, std::memory_order_release);
        }
    } else if (prev) {
        g_merchant_sync_requested.store(false, std::memory_order_release);
        g_merchant_disable_requested.store(true, std::memory_order_release);
        g_tooltip_reset_requested.store(true, std::memory_order_release);
    }
}

void QuestGameBridge::build_bounty_cache_once() {
    if (bounty_cache_built_ || !syms_.can_read_bounties()) {
        return;
    }
    L10nPoolView l10n{};
    InfoMgrView missions{};
    InfoMgrView quests{};
    InfoMgrView stages{};
    if (!seh_get_l10n_pool(syms_.g_l10n_mgr, l10n) ||
        !seh_get_info_mgr_view(syms_.g_mission_info_mgr, missions) ||
        !seh_get_info_mgr_view(syms_.g_quest_info_mgr, quests) ||
        !seh_get_info_mgr_view(syms_.g_stage_info_mgr, stages)) {
        return;
    }

    // Identify regional Wanted / Bounty parent quests (e.g. Quest_Node_Her_HernandCastle_Wanted).
    struct WantedQuestMeta {
        std::string internal_name;
        std::string title;
        WorldRegion region = WorldRegion::All;
    };
    std::unordered_map<uint16_t, WantedQuestMeta> wanted_quests;
    const uint32_t q_limit = std::min<uint32_t>(quests.count, 0xFFFFu);
    for (uint32_t qi = 0; qi < q_limit; ++qi) {
        const uint8_t* qnp = nullptr;
        const uint8_t* qloc = nullptr;
        if (!seh_read_quest_title_loc(quests, static_cast<uint16_t>(qi), qnp, qloc)) {
            continue;
        }
        const std::string qname = read_pa_str(qnp);
        if (qname.size() < 7 || qname.compare(qname.size() - 7, 7, "_Wanted") != 0) {
            continue;
        }
        if (contains_icase(qname, "GreymaneCamp")) {
            continue;
        }
        WantedQuestMeta meta{};
        meta.internal_name = qname;
        meta.title = read_loc_str(l10n, qloc);
        meta.region = classify_region_from_identifier(qname);
        wanted_quests[static_cast<uint16_t>(qi)] = std::move(meta);
    }

    if (wanted_quests.empty()) {
        return;
    }

    cached_bounties_.clear();
    cached_bounties_.reserve(64);
    const uint32_t m_limit = std::min<uint32_t>(missions.count, 0xFFFFu);
    for (uint32_t mi = 0; mi < m_limit; ++mi) {
        uint32_t mkey = 0;
        const uint8_t* mnp = nullptr;
        const uint8_t* mip = nullptr;
        if (!seh_read_info_entry(missions, mi, mkey, mnp, mip)) {
            continue;
        }
        RawMissionStatic ms{};
        if (!read_mission_static_safe(mip, ms) || ms.parent_mission_idx != 0xFFFFu) {
            continue;
        }
        const auto qit = wanted_quests.find(ms.parent_quest_idx);
        if (qit == wanted_quests.end()) {
            continue;
        }
        const std::string title = read_loc_str(l10n, ms.loc_title);
        if (title.empty()) {
            continue;
        }

        CachedBountyMeta entry{};
        entry.base.mission_idx = static_cast<uint16_t>(mi);
        entry.base.mission_key = mkey;
        entry.base.parent_quest_idx = ms.parent_quest_idx;
        entry.base.internal_name = read_pa_str(mnp);
        entry.base.title = title;
        entry.base.description = read_loc_str(l10n, ms.loc_desc);
        entry.base.region_title = qit->second.title;
        entry.base.region = qit->second.region;

        auto inspect_for_coords = [&](const RawMissionStatic& cand) {
            if (!entry.base.outlaw_coord.valid) {
                for (uint32_t k = 0; k < cand.npc_sched_count; ++k) {
                    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                    if (seh_resolve_npc_schedule_coord(syms_.g_world_mgr, cand.npc_sched_keys[k], sx, sy, sz)) {
                        entry.base.outlaw_coord.valid = true;
                        entry.base.outlaw_coord.x = sx;
                        entry.base.outlaw_coord.y = sy;
                        entry.base.outlaw_coord.z = sz;
                        entry.base.outlaw_coord.source = CoordSource::NpcSchedule;
                        break;
                    }
                }
            }
            if (!entry.base.turnin_coord.valid) {
                for (uint32_t k = 0; k < cand.stage_d8_count; ++k) {
                    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                    const uint8_t* snp = nullptr;
                    if (seh_read_stage_coords(stages, cand.stage_d8_idxs[k], sx, sy, sz, snp) &&
                        is_coord_nonzero(sx, sy, sz)) {
                        entry.base.turnin_coord.valid = true;
                        entry.base.turnin_coord.x = sx;
                        entry.base.turnin_coord.y = sy;
                        entry.base.turnin_coord.z = sz;
                        entry.base.turnin_coord.source = CoordSource::StageStatic;
                        entry.base.turnin_coord.stage_name = read_pa_str(snp);
                        break;
                    }
                }
            }
        };

        inspect_for_coords(ms);
        for (uint32_t s = 0; s < ms.sub_count; ++s) {
            const uint16_t sidx = ms.sub_idxs[s];
            uint32_t skey = 0;
            const uint8_t* snp = nullptr;
            const uint8_t* sip = nullptr;
            if (!seh_read_info_entry(missions, sidx, skey, snp, sip)) {
                continue;
            }
            entry.sub_mission_keys.push_back(skey);
            RawMissionStatic sms{};
            if (read_mission_static_safe(sip, sms)) {
                inspect_for_coords(sms);
            }
        }

        if (entry.base.outlaw_coord.valid) {
            cached_bounties_.push_back(std::move(entry));
        }
    }

    if (!cached_bounties_.empty()) {
        bounty_cache_built_ = true;
        nax::Logger::instance().info(
            "QuestHelper cached %zu regional Bounty targets via NPCScheduleManager.",
            cached_bounties_.size());
    }
}

void QuestGameBridge::build_landmark_cache_once() {
    if (landmark_cache_built_) {
        return;
    }
    if (!syms_.g_node_info_mgr || !syms_.g_knowledge_info_mgr || !syms_.g_l10n_mgr) {
        return;
    }
    InfoMgrView node_view{};
    InfoMgrView kn_view{};
    L10nPoolView l10n{};
    if (!seh_get_info_mgr_view(syms_.g_node_info_mgr, node_view) ||
        !seh_get_info_mgr_view(syms_.g_knowledge_info_mgr, kn_view) ||
        !seh_get_l10n_pool(syms_.g_l10n_mgr, l10n)) {
        return;
    }

    std::unordered_map<std::string, std::string> node_loc_by_id;
    node_loc_by_id.reserve(1500);
    const uint32_t kn_limit = std::min<uint32_t>(kn_view.count, 0xFFFFu);
    for (uint32_t ki = 0; ki < kn_limit; ++ki) {
        uint32_t kkey = 0;
        const uint8_t* knp = nullptr;
        uint16_t chip = 0xFFFFu;
        const uint8_t* ltitle = nullptr;
        const uint8_t* ldesc = nullptr;
        uint16_t gidx = 0xFFFFu;
        if (!seh_read_knowledge_info_meta(kn_view, ki, kkey, knp, chip, ltitle, ldesc, gidx)) {
            continue;
        }
        const std::string kname = read_pa_str(knp);
        if (kname.rfind("Knowledge_Node_", 0) == 0) {
            const std::string title = read_loc_str(l10n, ltitle);
            if (!title.empty()) {
                node_loc_by_id.emplace(kname.substr(10), title); // strip "Knowledge_" -> "Node_..."
            }
        }
    }

    std::vector<NamedLandmarkEntry> built;
    built.reserve(node_view.count);
    for (uint32_t ni = 0; ni < node_view.count; ++ni) {
        const uint8_t* nnp = nullptr;
        float nx = 0.0f, ny = 0.0f, nz = 0.0f;
        if (!seh_read_node_pos(node_view, ni, nnp, nx, ny, nz) || !is_coord_nonzero(nx, ny, nz)) {
            continue;
        }
        const std::string nname = read_pa_str(nnp);
        const auto it = node_loc_by_id.find(nname);
        NamedLandmarkEntry lm{};
        lm.x = nx;
        lm.y = ny;
        lm.z = nz;
        lm.internal_id = nname;
        lm.region = classify_region_from_identifier(nname);
        if (it != node_loc_by_id.end()) {
            lm.name = it->second;
        } else {
            // Keep NodeInfo rows that lack a Knowledge_Node_* entry by formatting their internal ID.
            std::string_view tail = nname;
            if (tail.size() > 5u && tail.substr(0, 5) == "Node_") {
                tail.remove_prefix(5);
                const size_t us = tail.find('_');
                if (us != std::string_view::npos && us <= 4u && us + 1u < tail.size()) {
                    tail.remove_prefix(us + 1u);
                }
            }
            lm.name = format_friendly_gimmick_name(tail);
            if (lm.name.empty()) {
                continue;
            }
        }
        built.push_back(std::move(lm));
    }

    if (!built.empty()) {
        auto lm_copy = std::make_unique<std::vector<NamedLandmarkEntry>>(built);
        g_landmark_tooltip_list_owner = std::move(lm_copy);
        g_landmark_tooltip_list_ptr.store(g_landmark_tooltip_list_owner.get(), std::memory_order_release);
        landmark_cache_ = std::move(built);
        landmark_cache_built_ = true;
    }
}

void QuestGameBridge::build_teleporter_cache_once() {
    if (teleporter_cache_built_ || !syms_.can_read_teleporters()) {
        return;
    }
    L10nPoolView l10n{};
    InfoMgrView kn_view{};
    InfoMgrView lg_view{};
    InfoMgrView gim_view{};
    InfoMgrView sys_view{};
    if (!seh_get_l10n_pool(syms_.g_l10n_mgr, l10n) ||
        !seh_get_info_mgr_view(syms_.g_knowledge_info_mgr, kn_view) ||
        !seh_get_info_mgr_view(syms_.g_level_gimmick_info_mgr, lg_view) ||
        !seh_get_info_mgr_view(syms_.g_gimmick_info_mgr, gim_view) ||
        !seh_get_info_mgr_view(syms_.g_sys_gimmick_info_mgr, sys_view)) {
        return;
    }

    // Reuse cached NodeInfoManager landmarks (coords + localized Knowledge_Node_* names)
    // so every Abyss Nexus pad gets a readable nearest-landmark name.
    build_landmark_cache_once();
    const auto& landmarks = landmark_cache_;

    // Cache SystemGimmick b4 -> (kn_idx, req_level) maps per gimmick index.
    std::unordered_map<uint16_t, std::unordered_map<uint32_t, std::pair<uint16_t, uint32_t>>> sys_cache;
    auto resolve_kn = [&](uint16_t gim_idx, uint32_t b4, uint16_t& out_kn, uint32_t& out_req) -> bool {
        auto it = sys_cache.find(gim_idx);
        if (it == sys_cache.end()) {
            std::unordered_map<uint32_t, std::pair<uint16_t, uint32_t>> tbl;
            uint16_t sys_idx = 0xFFFFu;
            const uint8_t* sarr = nullptr;
            uint32_t scnt = 0;
            if (seh_read_gimmick_sys_idx(gim_view, gim_idx, sys_idx) &&
                seh_read_sys_gimmick_kn_table(sys_view, sys_idx, sarr, scnt)) {
                tbl.reserve(scnt);
                for (uint32_t k = 0; k < scnt; ++k) {
                    uint32_t eb4 = 0, ereq = 1;
                    uint16_t ekn = 0xFFFFu;
                    if (seh_read_sys_gimmick_kn_entry(sarr, k, eb4, ekn, ereq) && ekn != 0xFFFFu) {
                        tbl[eb4] = {ekn, ereq};
                    }
                }
            }
            it = sys_cache.emplace(gim_idx, std::move(tbl)).first;
        }
        const auto kit = it->second.find(b4);
        if (kit == it->second.end()) {
            return false;
        }
        out_kn = kit->second.first;
        out_req = kit->second.second;
        return true;
    };

    cached_teleporters_.clear();
    cached_teleporters_.reserve(320);
    std::unordered_set<uint16_t> seen_kn_idxs;

    for (uint32_t li = 0; li < lg_view.count; ++li) {
        uint32_t lkey = 0;
        const uint8_t* lnp = nullptr;
        const uint8_t* lip = nullptr;
        if (!seh_read_info_entry(lg_view, li, lkey, lnp, lip)) {
            continue;
        }
        const std::string lname = read_pa_str(lnp);
        TeleporterKind kind = TeleporterKind::Field;
        if (lname == "AbyssRuins_Field" || lname == "AbyssRuins_Field_DLC01") {
            kind = TeleporterKind::Field;
        } else if (lname == "AbyssRuins_AbyssIsland") {
            kind = TeleporterKind::SkyIsland;
        } else if (lname == "AbyssRuins_Housing") {
            kind = TeleporterKind::Housing;
        } else if (lname == "AbyssRuins_AbyssIsland_Quest") {
            kind = TeleporterKind::Quest;
        } else if (lname == "AbyssRuins_AbyssIsland_BossRush") {
            kind = TeleporterKind::BossRush;
        } else {
            continue;
        }

        const uint8_t* arr = nullptr;
        uint32_t cnt = 0;
        if (!seh_read_level_gimmick_scene_array(lg_view, li, arr, cnt)) {
            continue;
        }

        for (uint32_t j = 0; j < cnt; ++j) {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            uint32_t b4 = 0;
            uint16_t gim_idx = 0xFFFFu;
            if (!seh_read_level_gimmick_teleporter_entry(arr, j, x, y, z, b4, gim_idx) ||
                !is_coord_nonzero(x, y, z) || b4 == 0 || gim_idx == 0xFFFFu) {
                continue;
            }
            uint16_t kn_idx = 0xFFFFu;
            uint32_t req_lvl = 1;
            if (!resolve_kn(gim_idx, b4, kn_idx, req_lvl) || kn_idx == 0xFFFFu) {
                continue;
            }
            if (!seen_kn_idxs.insert(kn_idx).second) {
                continue;
            }

            uint32_t kkey = 0;
            const uint8_t* knp = nullptr;
            uint16_t chip = 0xFFFFu;
            const uint8_t* ltitle = nullptr;
            const uint8_t* ldesc = nullptr;
            uint16_t gidx = 0xFFFFu;
            std::string kn_internal;
            std::string base_title = "Abyss Nexus";
            if (seh_read_knowledge_info_meta(kn_view, kn_idx, kkey, knp, chip, ltitle, ldesc, gidx)) {
                kn_internal = read_pa_str(knp);
                const std::string t = read_loc_str(l10n, ltitle);
                if (!t.empty()) {
                    base_title = t;
                }
            }

            TeleporterEntry tp{};
            tp.knowledge_idx = kn_idx;
            tp.knowledge_key = kkey != 0 ? kkey : (0x90000000u + static_cast<uint32_t>(kn_idx));
            tp.req_level = req_lvl;
            tp.lg_idx = li;
            tp.scene_index = j;
            tp.kind = kind;
            tp.internal_name = kn_internal;
            tp.x = x;
            tp.y = y;
            tp.z = z;

            if (kind == TeleporterKind::SkyIsland || kind == TeleporterKind::Quest || kind == TeleporterKind::BossRush) {
                tp.region = WorldRegion::Abyss;
            } else {
                tp.region = classify_region_from_identifier(kn_internal);
            }

            // Find nearest named landmark for field/housing pads so rows are immediately identifiable.
            if (!landmarks.empty()) {
                float best_d = 900.0f;
                const NamedLandmarkEntry* best_lm = nullptr;
                for (const auto& lm : landmarks) {
                    const float d = horizontal_distance(x, z, lm.x, lm.z);
                    if (d < best_d) {
                        best_d = d;
                        best_lm = &lm;
                    }
                }
                if (best_lm) {
                    tp.near_landmark = best_lm->name;
                    if (tp.region == WorldRegion::All && best_lm->region != WorldRegion::All) {
                        tp.region = best_lm->region;
                    }
                }
            }

            if (kind == TeleporterKind::SkyIsland) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Sky Island Nexus #%02u", static_cast<unsigned>(j + 1u));
                tp.title = !tp.near_landmark.empty() ? (std::string(buf) + " (" + tp.near_landmark + ")") : std::string(buf);
            } else if (kind == TeleporterKind::Housing) {
                tp.title = !tp.near_landmark.empty() ? ("Housing Nexus - " + tp.near_landmark) : (base_title + " (Housing)");
            } else if (kind == TeleporterKind::BossRush) {
                tp.title = "Boss Rush Abyss Nexus";
            } else if (kind == TeleporterKind::Quest) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Quest Sky Nexus #%02u", static_cast<unsigned>(j + 1u));
                tp.title = buf;
            } else if (!tp.near_landmark.empty()) {
                tp.title = tp.near_landmark;
            } else {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "%s #%03u", base_title.c_str(), static_cast<unsigned>(j + 1u));
                tp.title = buf;
            }

            cached_teleporters_.push_back(std::move(tp));
        }
    }

    if (!cached_teleporters_.empty()) {
        auto tp_map = std::make_unique<std::unordered_map<uint64_t, TeleporterEntry>>();
        tp_map->reserve(cached_teleporters_.size() * 2u);
        for (const auto& tp : cached_teleporters_) {
            const uint64_t tkey = (static_cast<uint64_t>(tp.lg_idx) << 32) | static_cast<uint64_t>(tp.scene_index);
            (*tp_map)[tkey] = tp;
        }
        g_tp_tooltip_map_owner = std::move(tp_map);
        g_tp_tooltip_map_ptr.store(g_tp_tooltip_map_owner.get(), std::memory_order_release);
        teleporter_cache_built_ = true;
        nax::Logger::instance().info(
            "QuestHelper cached %zu Abyss Nexus teleporters from LevelGimmickSceneObjectInfoManager.",
            cached_teleporters_.size());
    }
}

void QuestGameBridge::build_completion_poi_cache_once() {
    if (completion_poi_cache_built_) {
        return;
    }
    if (!syms_.g_knowledge_info_mgr || !syms_.g_knowledge_group_info_mgr || !syms_.g_l10n_mgr) {
        return;
    }
    build_landmark_cache_once();
    build_memory_fragment_cache_once();
    build_teleporter_cache_once();

    InfoMgrView kn_view{};
    InfoMgrView kg_view{};
    L10nPoolView l10n{};
    if (!seh_get_info_mgr_view(syms_.g_knowledge_info_mgr, kn_view) ||
        !seh_get_info_mgr_view(syms_.g_knowledge_group_info_mgr, kg_view) ||
        !seh_get_l10n_pool(syms_.g_l10n_mgr, l10n)) {
        return;
    }

    // Build set of knowledge indices already tracked in Memories or Teleporters to avoid double-counting.
    std::unordered_set<uint16_t> excluded_kn;
    excluded_kn.reserve(cached_memory_fragments_.size() + cached_teleporters_.size() + 16u);
    for (const auto& mf : cached_memory_fragments_) {
        if (mf.knowledge_idx != 0xFFFFu) excluded_kn.insert(mf.knowledge_idx);
    }
    for (const auto& tp : cached_teleporters_) {
        if (tp.knowledge_idx != 0xFFFFu) excluded_kn.insert(tp.knowledge_idx);
    }

    // Map Node internal ID ("Node_...") -> NamedLandmarkEntry for exact coordinates & regions.
    std::unordered_map<std::string, const NamedLandmarkEntry*> lm_by_id;
    lm_by_id.reserve(landmark_cache_.size() * 2u + 1u);
    for (const auto& lm : landmark_cache_) {
        if (!lm.internal_id.empty()) {
            lm_by_id[lm.internal_id] = &lm;
        }
    }

    // Cache KnowledgeGroup names (internal + localized).
    std::unordered_map<uint16_t, std::pair<std::string, std::string>> group_names;
    const uint32_t kg_limit = std::min<uint32_t>(kg_view.count, 4096u);
    for (uint32_t gi = 0; gi < kg_limit; ++gi) {
        uint32_t gkey = 0;
        const uint8_t* gnp = nullptr;
        const uint8_t* ginfo = nullptr;
        if (!seh_read_info_entry(kg_view, gi, gkey, gnp, ginfo) || !ginfo) continue;
        std::string g_int = read_pa_str(gnp);
        std::string g_loc;
        const uint8_t* gnp2 = nullptr;
        const uint8_t* gloc_ptr = nullptr;
        if (seh_read_knowledge_group_loc(kg_view, static_cast<uint16_t>(gi), gnp2, gloc_ptr) && gloc_ptr) {
            g_loc = read_loc_str(l10n, gloc_ptr);
        }
        group_names[static_cast<uint16_t>(gi)] = {std::move(g_int), std::move(g_loc)};
    }

    cached_completion_pois_.clear();
    const uint32_t kn_limit = std::min<uint32_t>(kn_view.count, 0xFFFFu);
    cached_completion_pois_.reserve(2048);
    for (uint32_t ki = 0; ki < kn_limit; ++ki) {
        if (excluded_kn.find(static_cast<uint16_t>(ki)) != excluded_kn.end()) {
            continue;
        }
        uint32_t kkey = 0;
        const uint8_t* knp = nullptr;
        uint16_t chip = 0xFFFFu;
        const uint8_t* ltitle = nullptr;
        const uint8_t* ldesc = nullptr;
        uint16_t gidx = 0xFFFFu;
        if (!seh_read_knowledge_info_meta(kn_view, ki, kkey, knp, chip, ltitle, ldesc, gidx)) {
            continue;
        }
        if (chip != 0xFFFFu) {
            continue; // Visione Memory Fragment
        }
        const std::string kname = read_pa_str(knp);
        if (kname.empty()) continue;
        if (contains_icase(kname, "Visione") || contains_icase(kname, "Abyss_Ruins") ||
            contains_icase(kname, "Teleport") || contains_icase(kname, "Debug") ||
            contains_icase(kname, "Test_")) {
            continue;
        }
        const std::string title = read_loc_str(l10n, ltitle);
        if (title.empty() || title == "???") {
            continue;
        }

        std::string g_int;
        std::string g_loc;
        const auto git = group_names.find(gidx);
        if (git != group_names.end()) {
            g_int = git->second.first;
            g_loc = git->second.second;
        }

        const bool is_node_kn = (kname.rfind("Knowledge_Node_", 0) == 0);
        const CompletionPoiKind kind = is_node_kn
            ? CompletionPoiKind::LandmarkPoi
            : classify_completion_poi_kind(kname, g_int + " " + g_loc);

        // Keep Knowledge_Node_* (all POIs/Landmarks) plus non-generic Knowledge/Books, Mounts, Factions, Puzzles.
        if (!is_node_kn && kind == CompletionPoiKind::LandmarkPoi) {
            if (!contains_icase(g_int, "Region") && !contains_icase(g_int, "Area") &&
                !contains_icase(g_int, "Landmark") && !contains_icase(g_int, "Place") &&
                !contains_icase(g_int, "Facility") && !contains_icase(kname, "Landmark")) {
                continue;
            }
        }

        CompletionPoiEntry e{};
        e.unique_id = (kkey != 0) ? kkey : (0x80000000u | ki);
        e.knowledge_idx = static_cast<uint16_t>(ki);
        e.kind = kind;
        e.internal_name = kname;
        e.title = title;
        e.subtitle = !g_loc.empty() ? g_loc : format_friendly_gimmick_name(g_int);
        if (ldesc) {
            e.description = read_loc_str(l10n, ldesc);
        }
        e.region = classify_region_from_identifier(kname);
        if (e.region == WorldRegion::All && !g_int.empty()) {
            e.region = classify_region_from_identifier(g_int);
        }

        if (is_node_kn && kname.size() > 10u) {
            const auto lmit = lm_by_id.find(kname.substr(10));
            if (lmit != lm_by_id.end() && lmit->second != nullptr) {
                e.has_coord = true;
                e.x = lmit->second->x;
                e.y = lmit->second->y;
                e.z = lmit->second->z;
                if (e.region == WorldRegion::All) {
                    e.region = lmit->second->region;
                }
            }
        }
        cached_completion_pois_.push_back(std::move(e));
    }

    completion_poi_cache_built_ = true;
    nax::Logger::instance().info(
        "QuestHelper cached %zu expanded 100%% completion entries (POIs, Knowledge, Mounts, Factions, Puzzles).",
        cached_completion_pois_.size());
}

void QuestGameBridge::build_vendor_catalog_once() {
    if (vendor_catalog_built_) {
        return;
    }
    if (!syms_.g_npc_schedule_info_mgr || !syms_.g_character_info_mgr ||
        !syms_.g_npc_info_mgr || !syms_.g_shop_info_mgr ||
        !syms_.g_item_info_mgr || !syms_.g_l10n_mgr) {
        return;
    }
    build_landmark_cache_once();

    InfoMgrView sched_mgr{};
    InfoMgrView char_mgr{};
    InfoMgrView npc_mgr{};
    InfoMgrView shop_mgr{};
    InfoMgrView item_mgr{};
    L10nPoolView l10n{};
    if (!seh_get_info_mgr_view(syms_.g_npc_schedule_info_mgr, sched_mgr) ||
        !seh_get_info_mgr_view(syms_.g_character_info_mgr, char_mgr) ||
        !seh_get_info_mgr_view(syms_.g_npc_info_mgr, npc_mgr) ||
        !seh_get_info_mgr_view(syms_.g_shop_info_mgr, shop_mgr) ||
        !seh_get_info_mgr_view(syms_.g_item_info_mgr, item_mgr) ||
        !seh_get_l10n_pool(syms_.g_l10n_mgr, l10n)) {
        return;
    }

    auto find_nearest_landmark_region = [&](float x, float z) -> WorldRegion {
        if (landmark_cache_.empty()) return WorldRegion::All;
        float best_d = 1e30f;
        WorldRegion best_r = WorldRegion::All;
        for (const auto& lm : landmark_cache_) {
            if (lm.region == WorldRegion::All) continue;
            const float d = horizontal_distance(x, z, lm.x, lm.z);
            if (d < best_d) {
                best_d = d;
                best_r = lm.region;
            }
        }
        return best_r;
    };

    // Cache ItemInfo display + internal names once to avoid repeated SEH reads per shop.
    std::unordered_map<uint16_t, std::pair<std::string, std::string>> item_cache;
    item_cache.reserve(2048);
    auto get_item_names = [&](uint16_t item_idx) -> const std::pair<std::string, std::string>* {
        auto it = item_cache.find(item_idx);
        if (it != item_cache.end()) return &it->second;
        if (item_idx >= item_mgr.count) return nullptr;
        uint32_t ikey = 0;
        const uint8_t* iname_obj = nullptr;
        const uint8_t* iinfo = nullptr;
        if (!seh_read_info_entry(item_mgr, item_idx, ikey, iname_obj, iinfo) || !iinfo) {
            return nullptr;
        }
        std::string i_int = read_pa_str(iname_obj);
        std::string i_loc;
        const uint8_t* iloc = nullptr;
        if (seh_read_ptr_safe(iinfo + 0x90, iloc) && iloc) {
            i_loc = read_loc_str(l10n, iloc);
        }
        if (i_loc.empty()) {
            i_loc = format_friendly_gimmick_name(i_int);
        }
        auto [ins_it, _] = item_cache.emplace(item_idx, std::make_pair(std::move(i_loc), std::move(i_int)));
        return &ins_it->second;
    };

    cached_vendor_offers_.clear();
    std::unordered_set<uint64_t> seen_vendor_item;
    seen_vendor_item.reserve(4096);
    std::vector<RawShopItemEntry> shop_items;
    uint32_t vendor_count = 0;
    uint32_t diag_char = 0;
    uint32_t diag_npc = 0;
    uint32_t diag_shop = 0;

    const uint32_t sched_limit = std::min<uint32_t>(sched_mgr.count, 262144u);
    for (uint32_t si = 0; si < sched_limit; ++si) {
        uint32_t skey = 0;
        const uint8_t* sname_obj = nullptr;
        const uint8_t* sinfo = nullptr;
        if (!seh_read_info_entry(sched_mgr, si, skey, sname_obj, sinfo) || !sinfo) {
            continue;
        }
        const uint8_t* sched_sub = nullptr;
        if (!seh_read_ptr_safe(sinfo + 0x58, sched_sub) || !sched_sub) {
            continue;
        }
        uint16_t char_idx = 0xFFFFu;
        if (!seh_read_u16_safe(sched_sub + 0x78, char_idx) || char_idx == 0xFFFFu || char_idx >= char_mgr.count) {
            continue;
        }
        ++diag_char;
        uint32_t ckey = 0;
        const uint8_t* cname_obj = nullptr;
        const uint8_t* cinfo = nullptr;
        if (!seh_read_info_entry(char_mgr, char_idx, ckey, cname_obj, cinfo) || !cinfo) {
            continue;
        }
        uint16_t npc_info_idx = 0xFFFFu;
        if (!seh_read_u16_safe(cinfo + 0xA4, npc_info_idx) || npc_info_idx == 0xFFFFu || npc_info_idx >= npc_mgr.count) {
            continue;
        }
        ++diag_npc;
        uint32_t nkey = 0;
        const uint8_t* nname_obj = nullptr;
        const uint8_t* ninfo = nullptr;
        if (!seh_read_info_entry(npc_mgr, npc_info_idx, nkey, nname_obj, ninfo) || !ninfo) {
            continue;
        }
        uint16_t shop_idx = 0xFFFFu;
        if (!seh_read_u16_safe(ninfo + 0x12, shop_idx) || shop_idx == 0xFFFFu || shop_idx >= shop_mgr.count) {
            continue;
        }
        ++diag_shop;
        if (!seh_read_shop_items(shop_mgr, shop_idx, shop_items)) {
            continue;
        }

        ++vendor_count;
        std::string merch_name;
        const uint8_t* loc_cname = nullptr;
        if (seh_read_ptr_safe(cinfo + 0x110, loc_cname) && loc_cname) {
            merch_name = read_loc_str(l10n, loc_cname);
        }
        std::string merch_role;
        const uint8_t* loc_role = nullptr;
        if (seh_read_ptr_safe(ninfo + 0x48, loc_role) && loc_role) {
            merch_role = read_loc_str(l10n, loc_role);
        }
        const std::string sched_int = read_pa_str(sname_obj);
        const std::string char_int = read_pa_str(cname_obj);
        const std::string npc_int = read_pa_str(nname_obj);
        if (merch_name.empty()) {
            merch_name = !merch_role.empty() ? merch_role : format_friendly_gimmick_name(char_int);
        }
        const MerchantCategory mcat = classify_merchant_category(merch_role + " " + npc_int + " " + char_int);

        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        bool has_pos = seh_lookup_nsm_schedule_pos(syms_.g_world_mgr, skey, vx, vy, vz);
        if (!has_pos && si != 0u) {
            has_pos = seh_lookup_nsm_schedule_pos(syms_.g_world_mgr, si, vx, vy, vz);
        }
        WorldRegion vreg = classify_region_from_identifier(merch_role);
        if (vreg == WorldRegion::All) vreg = classify_region_from_identifier(sched_int);
        if (vreg == WorldRegion::All) vreg = classify_region_from_identifier(char_int);
        if (vreg == WorldRegion::All && has_pos) vreg = find_nearest_landmark_region(vx, vz);

        for (const auto& si_ent : shop_items) {
            const uint64_t dedup = (static_cast<uint64_t>(si) << 16) | static_cast<uint64_t>(si_ent.item_idx);
            if (!seen_vendor_item.insert(dedup).second) continue;
            const auto* inames = get_item_names(si_ent.item_idx);
            if (!inames || inames->first.empty()) continue;

            VendorItemOffer offer{};
            offer.npc_sched_idx = si;
            offer.shop_idx = shop_idx;
            offer.item_idx = si_ent.item_idx;
            offer.category = mcat;
            offer.region = vreg;
            offer.item_name = inames->first;
            offer.item_internal = inames->second;
            offer.merchant_name = merch_name;
            offer.merchant_role = merch_role;
            offer.max_stock = si_ent.max_stock;
            offer.is_buyable = si_ent.is_buyable;
            offer.is_sellable = si_ent.is_sellable;
            offer.has_coord = has_pos;
            offer.x = vx;
            offer.y = vy;
            offer.z = vz;
            if (si_ent.max_stock > 0) {
                char hbuf[64];
                std::snprintf(hbuf, sizeof(hbuf), "Stock: %d", si_ent.max_stock);
                offer.unlock_hint = hbuf;
            } else {
                offer.unlock_hint = "Unlimited stock";
            }
            cached_vendor_offers_.push_back(std::move(offer));
        }
    }

    vendor_catalog_built_ = true;
    nax::Logger::instance().info(
        "QuestHelper cached %zu Item-to-Vendor offers across %u merchants (sched=%u char=%u npc=%u shop=%u).",
        cached_vendor_offers_.size(), vendor_count, sched_limit, diag_char, diag_npc, diag_shop);
}

void QuestGameBridge::build_quest_map_catalog_once() {
    if (quest_map_catalog_built_ || !syms_.can_read_quests()) {
        return;
    }
    L10nPoolView l10n{};
    InfoMgrView missions{};
    InfoMgrView quests{};
    InfoMgrView stages{};
    if (!seh_get_l10n_pool(syms_.g_l10n_mgr, l10n) ||
        !seh_get_info_mgr_view(syms_.g_mission_info_mgr, missions) ||
        !seh_get_info_mgr_view(syms_.g_quest_info_mgr, quests) ||
        !seh_get_info_mgr_view(syms_.g_stage_info_mgr, stages)) {
        return;
    }

    auto resolve_exact_coord = [&](const RawMissionStatic& ms) -> ObjectiveCoord {
        ObjectiveCoord c{};
        if (is_coord_nonzero(ms.direct_x, ms.direct_y, ms.direct_z)) {
            c.valid = true;
            c.x = ms.direct_x;
            c.y = ms.direct_y;
            c.z = ms.direct_z;
            c.source = CoordSource::DirectMission;
            return c;
        }
        for (uint32_t i = 0; i < ms.stage_d8_count; ++i) {
            float sx = 0.0f, sy = 0.0f, sz = 0.0f;
            const uint8_t* snp = nullptr;
            if (seh_read_stage_coords(stages, ms.stage_d8_idxs[i], sx, sy, sz, snp) &&
                is_coord_nonzero(sx, sy, sz)) {
                c.valid = true;
                c.x = sx;
                c.y = sy;
                c.z = sz;
                c.source = CoordSource::StageStatic;
                return c;
            }
        }
        for (uint32_t i = 0; i < ms.stage_40_count; ++i) {
            float sx = 0.0f, sy = 0.0f, sz = 0.0f;
            const uint8_t* snp = nullptr;
            if (seh_read_stage_coords(stages, ms.stage_40_idxs[i], sx, sy, sz, snp) &&
                is_coord_nonzero(sx, sy, sz)) {
                c.valid = true;
                c.x = sx;
                c.y = sy;
                c.z = sz;
                c.source = CoordSource::StageStatic;
                return c;
            }
        }
        if (syms_.g_world_mgr) {
            for (uint32_t i = 0; i < ms.npc_sched_count; ++i) {
                float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                if (seh_resolve_npc_schedule_coord(syms_.g_world_mgr, ms.npc_sched_keys[i], sx, sy, sz) &&
                    is_coord_nonzero(sx, sy, sz)) {
                    c.valid = true;
                    c.x = sx;
                    c.y = sy;
                    c.z = sz;
                    c.source = CoordSource::NpcSchedule;
                    return c;
                }
            }
        }
        return c;
    };

    cached_quest_map_catalog_.clear();
    cached_quest_map_catalog_.reserve(1024);
    const uint32_t m_limit = std::min<uint32_t>(missions.count, 0xFFFFu);
    for (uint32_t mi = 0; mi < m_limit; ++mi) {
        uint32_t mkey = 0;
        const uint8_t* mnp = nullptr;
        const uint8_t* mip = nullptr;
        if (!seh_read_info_entry(missions, mi, mkey, mnp, mip)) {
            continue;
        }
        RawMissionStatic ms{};
        if (!read_mission_static_safe(mip, ms) || ms.parent_mission_idx != 0xFFFFu) {
            continue;
        }
        const std::string title = read_loc_str(l10n, ms.loc_title);
        if (title.empty()) {
            continue;
        }

        const std::string internal_name = read_pa_str(mnp);
        std::string parent_quest_internal;
        if (ms.parent_quest_idx != 0xFFFFu && ms.parent_quest_idx < quests.count) {
            const uint8_t* qnp = nullptr;
            const uint8_t* qloc = nullptr;
            if (seh_read_quest_title_loc(quests, ms.parent_quest_idx, qnp, qloc)) {
                parent_quest_internal = read_pa_str(qnp);
            }
        }

        CachedQuestMapCatalogEntry entry{};
        entry.mission_idx = static_cast<uint16_t>(mi);
        entry.mission_key = mkey;
        entry.category = classify_quest_category(internal_name, parent_quest_internal, ms.mission_group_flag);
        entry.is_world_start_stub =
            internal_name.size() >= 6 &&
            internal_name.compare(internal_name.size() - 6, 6, "_Start") == 0;
        entry.title = title;
        entry.summary = read_loc_str(l10n, ms.loc_desc);
        entry.start_coord = resolve_exact_coord(ms);

        bool any_exact = entry.start_coord.valid;
        if (ms.sub_count > 0) {
            entry.sub_mission_keys.reserve(ms.sub_count);
            entry.sub_coords.reserve(ms.sub_count);
            entry.sub_titles.reserve(ms.sub_count);
            for (uint32_t s = 0; s < ms.sub_count; ++s) {
                const uint16_t sidx = ms.sub_idxs[s];
                uint32_t skey = 0;
                const uint8_t* snp = nullptr;
                const uint8_t* sip = nullptr;
                if (!seh_read_info_entry(missions, sidx, skey, snp, sip)) {
                    continue;
                }
                RawMissionStatic sms{};
                ObjectiveCoord sc{};
                std::string stitle;
                if (read_mission_static_safe(sip, sms)) {
                    sc = resolve_exact_coord(sms);
                    stitle = read_loc_str(l10n, sms.loc_title);
                    if (stitle.empty()) {
                        stitle = read_loc_str(l10n, sms.loc_desc);
                    }
                }
                if (!entry.start_coord.valid && sc.valid) {
                    entry.start_coord = sc;
                }
                if (sc.valid) {
                    any_exact = true;
                }
                entry.sub_mission_keys.push_back(skey);
                entry.sub_coords.push_back(sc);
                entry.sub_titles.push_back(std::move(stitle));
            }
        }

        if (any_exact) {
            cached_quest_map_catalog_.push_back(std::move(entry));
        }
    }

    if (!cached_quest_map_catalog_.empty()) {
        quest_map_catalog_built_ = true;
        nax::Logger::instance().info(
            "QuestHelper cached %zu exact-coordinate quests for World Map markers.",
            cached_quest_map_catalog_.size());
    }
}

void QuestGameBridge::sync_quest_map_markers(const QuestHelperConfig& cfg, uint64_t now_ms, bool force) {
    const uint32_t cfg_sig =
        (cfg.show_quests_on_map ? 1u : 0u) |
        (cfg.map_show_not_started_quests ? 2u : 0u) |
        (cfg.map_show_in_progress_quests ? 4u : 0u) |
        (cfg.map_show_completed_quests ? 8u : 0u) |
        (cfg.map_quests_nearby_only ? 16u : 0u) |
        (cfg.map_show_challenge_quests ? 32u : 0u) |
        (static_cast<uint32_t>(cfg.resource_scan_radius_meters) << 8u);

    const bool cfg_changed = (cfg_sig != last_quest_map_cfg_sig_);
    if (!force && !cfg_changed && now_ms >= last_quest_map_sync_ms_ &&
        (now_ms - last_quest_map_sync_ms_) < 1000u) {
        return;
    }
    last_quest_map_sync_ms_ = now_ms;
    last_quest_map_cfg_sig_ = cfg_sig;

    if (!cfg.show_quests_on_map) {
        bool had_any = false;
        {
            std::lock_guard<std::mutex> lock(g_quest_map_mutex);
            had_any = !g_desired_quest_map_markers.empty();
            g_desired_quest_map_markers.clear();
        }
        if (had_any || cfg_changed) {
            g_quest_map_sync_requested.store(true, std::memory_order_release);
        }
        return;
    }

    if (!g_world_ready_atomic.load(std::memory_order_acquire)) {
        return;
    }
    build_quest_map_catalog_once();
    if (!quest_map_catalog_built_) {
        return;
    }

    RawPlayerState ps{};
    if (!seh_read_player_state(syms_, ps) || !ps.ready) {
        return;
    }
    const uint8_t* const* tbl_entries = nullptr;
    uint32_t tbl_cnt = 0;
    if (!seh_get_mission_table_header(ps.self_comps, tbl_entries, tbl_cnt)) {
        return;
    }

    std::unordered_map<uint32_t, uint16_t> state_by_key;
    state_by_key.reserve(static_cast<size_t>(tbl_cnt) * 2u);
    for (uint32_t i = 0; i < tbl_cnt; ++i) {
        RawMissionStateRow r{};
        if (seh_read_mission_state_entry(tbl_entries, i, r)) {
            state_by_key[r.mission_key] = r.state;
        }
    }

    const bool have_player_pos = is_coord_nonzero(ps.px, ps.py, ps.pz);
    std::vector<QuestMapMarkerDesired> next_desired;
    next_desired.reserve(std::min<size_t>(cached_quest_map_catalog_.size(), kMaxQuestMapIcons));

    for (const auto& item : cached_quest_map_catalog_) {
        const auto pit = state_by_key.find(item.mission_key);
        if (pit == state_by_key.end()) {
            continue; // Absent / locked quests not yet unlocked in ClientQuestManager
        }
        const uint16_t st = pit->second;
        QuestLifecycleStatus lifecycle = QuestLifecycleStatus::NotStarted;
        ObjectiveCoord chosen = item.start_coord;
        std::string active_sub_title;

        if (st == kMissionStateCompleted1 || st == kMissionStateCompleted2) {
            lifecycle = QuestLifecycleStatus::Completed;
        } else if (st == kMissionStateAvailable1 || st == kMissionStateAvailable2) {
            lifecycle = QuestLifecycleStatus::NotStarted;
        } else if (st == kMissionStateActive) {
            bool has_active_sub = false;
            bool has_comp_sub = false;
            ObjectiveCoord active_sub_coord{};
            for (size_t s = 0; s < item.sub_mission_keys.size(); ++s) {
                const auto sit = state_by_key.find(item.sub_mission_keys[s]);
                if (sit != state_by_key.end()) {
                    if (sit->second == kMissionStateActive) {
                        has_active_sub = true;
                        if (s < item.sub_coords.size() && item.sub_coords[s].valid) {
                            active_sub_coord = item.sub_coords[s];
                        }
                        if (active_sub_title.empty() && s < item.sub_titles.size() && !item.sub_titles[s].empty()) {
                            active_sub_title = item.sub_titles[s];
                        }
                    } else if (sit->second == kMissionStateCompleted1) {
                        has_comp_sub = true;
                    }
                }
            }
            const bool is_journal = item.sub_mission_keys.empty()
                ? !item.is_world_start_stub
                : (has_active_sub || has_comp_sub);
            lifecycle = is_journal ? QuestLifecycleStatus::InProgress : QuestLifecycleStatus::NotStarted;
            if (is_journal && active_sub_coord.valid) {
                chosen = active_sub_coord;
            }
        } else {
            continue;
        }

        if (!chosen.valid || !is_exact_coord_source(chosen.source)) {
            continue;
        }
        const float dist = have_player_pos
            ? horizontal_distance(ps.px, ps.pz, chosen.x, chosen.z)
            : -1.0f;
        const QuestMapIconDecision dec = decide_quest_map_icon(
            lifecycle,
            item.category,
            true,
            cfg.show_quests_on_map,
            cfg.map_show_not_started_quests,
            cfg.map_show_in_progress_quests,
            cfg.map_show_completed_quests,
            cfg.map_show_challenge_quests,
            cfg.map_quests_nearby_only,
            dist,
            cfg.resource_scan_radius_meters);
        if (!dec.should_show) {
            continue;
        }

        QuestMapMarkerDesired m{};
        m.mission_key = item.mission_key;
        m.status = lifecycle;
        m.category = item.category;
        m.texture_id = dec.texture_id;
        m.title = item.title;
        if (!active_sub_title.empty()) {
            m.explanation = active_sub_title;
        } else if (!item.summary.empty()) {
            m.explanation = item.summary;
        } else if (!item.sub_titles.empty() && !item.sub_titles[0].empty()) {
            m.explanation = item.sub_titles[0];
        }
        m.fallback_template = dec.fallback_template ? dec.fallback_template : "";
        m.x = chosen.x;
        m.y = chosen.y;
        m.z = chosen.z;
        next_desired.push_back(std::move(m));
    }

    // If over cap, keep closest quests to the player so nearby quests are never truncated.
    if (next_desired.size() > kMaxQuestMapIcons && have_player_pos) {
        std::nth_element(
            next_desired.begin(),
            next_desired.begin() + static_cast<ptrdiff_t>(kMaxQuestMapIcons),
            next_desired.end(),
            [&](const QuestMapMarkerDesired& a, const QuestMapMarkerDesired& b) {
                return horizontal_distance(ps.px, ps.pz, a.x, a.z) <
                       horizontal_distance(ps.px, ps.pz, b.x, b.z);
            });
        next_desired.resize(kMaxQuestMapIcons);
    } else if (next_desired.size() > kMaxQuestMapIcons) {
        next_desired.resize(kMaxQuestMapIcons);
    }

    {
        std::lock_guard<std::mutex> lock(g_quest_map_mutex);
        g_desired_quest_map_markers.swap(next_desired);
    }
    g_quest_map_sync_requested.store(true, std::memory_order_release);
}

void QuestGameBridge::sync_background_map_state(const QuestHelperConfig& cfg) {
    ensure_ui_map_vtable_hooks();
    if (cfg.reveal_teleporters_on_map && !teleporter_cache_built_) {
        build_teleporter_cache_once();
    }
    set_minimap_mirror_options(cfg.show_minimap_icons_on_world_map, cfg.language);
    apply_vanilla_map_filters(cfg.hide_learned_memories_on_map, cfg.reveal_teleporters_on_map);
    sync_live_teleporter_map_icons(cfg.reveal_teleporters_on_map);
    sync_unknown_merchant_map_icons(cfg.reveal_unknown_merchants_on_map);
    sync_mirrored_minimap_icons(cfg.show_minimap_icons_on_world_map);
    sync_quest_map_markers(cfg, GetTickCount64(), false);
}

bool QuestGameBridge::capture_quest_snapshot(
    const QuestHelperConfig& cfg,
    uint64_t now_ms,
    uint32_t focus_mission_key,
    const std::string& nearby_search_query,
    QuestWorldSnapshot& out_snapshot,
    bool include_vendor_offers) {

    out_snapshot = QuestWorldSnapshot{};
    out_snapshot.snapshot_tick_ms = now_ms;
    out_snapshot.pin_api_ready = syms_.can_manage_pins();
    out_snapshot.active_pin = active_pin_status();

    bool world_ready = false;
    if (!update_world_readiness(now_ms, world_ready) || !world_ready) {
        out_snapshot.world_ready = false;
        return false;
    }
    if (!build_static_caches_once()) {
        return false;
    }
    build_memory_fragment_cache_once();
    build_bounty_cache_once();
    build_landmark_cache_once();
    build_teleporter_cache_once();
    build_completion_poi_cache_once();
    build_vendor_catalog_once();
    out_snapshot.memory_fragments_ready = memory_cache_built_;
    out_snapshot.bounties_ready = bounty_cache_built_;
    out_snapshot.teleporters_ready = teleporter_cache_built_;
    out_snapshot.completion_pois_ready = completion_poi_cache_built_;
    out_snapshot.vendor_catalog_ready = vendor_catalog_built_;

    RawPlayerState ps{};
    if (!seh_read_player_state(syms_, ps) || !ps.ready) {
        return false;
    }
    out_snapshot.world_ready = true;
    out_snapshot.player_x = ps.px;
    out_snapshot.player_y = ps.py;
    out_snapshot.player_z = ps.pz;

    L10nPoolView l10n{};
    InfoMgrView missions{};
    InfoMgrView quests{};
    InfoMgrView stages{};
    InfoMgrView items{};
    if (!seh_get_l10n_pool(syms_.g_l10n_mgr, l10n) ||
        !seh_get_info_mgr_view(syms_.g_mission_info_mgr, missions) ||
        !seh_get_info_mgr_view(syms_.g_quest_info_mgr, quests) ||
        !seh_get_info_mgr_view(syms_.g_stage_info_mgr, stages) ||
        !seh_get_info_mgr_view(syms_.g_item_info_mgr, items)) {
        return false;
    }

    // 1. Collect live inventory counts across Main (1), Quest/Key (4), and Special (0) bags by uint16_t item_idx.
    std::vector<uint16_t> inv_idxs(kMaxSaneInventorySlots * 4u);
    std::vector<int64_t> inv_cnts(kMaxSaneInventorySlots * 4u);
    size_t inv_n = 0;
    std::unordered_map<uint16_t, uint64_t> owned_by_idx;
    if (seh_collect_inventory_counts(ps.self_comps, inv_idxs.data(), inv_cnts.data(), inv_idxs.size(), inv_n)) {
        for (size_t i = 0; i < inv_n; ++i) {
            if (inv_cnts[i] > 0) {
                owned_by_idx[inv_idxs[i]] += static_cast<uint64_t>(inv_cnts[i]);
            }
        }
    }

    // 2. Collect mission states from ClientQuestManager tbl_68 with per-entry SEH protection.
    const uint8_t* const* tbl_entries = nullptr;
    uint32_t tbl_cnt = 0;
    if (!seh_get_mission_table_header(ps.self_comps, tbl_entries, tbl_cnt)) {
        return false;
    }

    std::vector<RawMissionStateRow> rows;
    rows.reserve(tbl_cnt);
    std::unordered_map<uint32_t, RawMissionStateRow> state_by_key;
    state_by_key.reserve(static_cast<size_t>(tbl_cnt) * 2u);
    for (uint32_t i = 0; i < tbl_cnt; ++i) {
        RawMissionStateRow r{};
        if (seh_read_mission_state_entry(tbl_entries, i, r)) {
            state_by_key[r.mission_key] = r;
            if (r.state == kMissionStateActive ||
                r.state == kMissionStateAvailable1 ||
                r.state == kMissionStateAvailable2 ||
                r.state == kMissionStateCompleted1 ||
                r.state == kMissionStateCompleted2) {
                rows.push_back(r);
            }
        }
    }

    auto resolve_step_coord = [&](const RawMissionStatic& ms) -> ObjectiveCoord {
        ObjectiveCoord c{};
        if (is_coord_nonzero(ms.direct_x, ms.direct_y, ms.direct_z)) {
            c.valid = true;
            c.x = ms.direct_x;
            c.y = ms.direct_y;
            c.z = ms.direct_z;
            c.radius_m = (std::isfinite(ms.direct_radius) && ms.direct_radius > 0.0f) ? ms.direct_radius : 10.0f;
            c.source = CoordSource::DirectMission;
            return c;
        }
        for (uint32_t i = 0; i < ms.stage_d8_count; ++i) {
            float sx = 0, sy = 0, sz = 0;
            const uint8_t* snp = nullptr;
            if (seh_read_stage_coords(stages, ms.stage_d8_idxs[i], sx, sy, sz, snp)) {
                if (c.stage_name.empty()) {
                    c.stage_name = read_pa_str(snp);
                }
                if (is_coord_nonzero(sx, sy, sz)) {
                    c.valid = true;
                    c.x = sx;
                    c.y = sy;
                    c.z = sz;
                    c.source = CoordSource::StageStatic;
                    c.stage_name = read_pa_str(snp);
                    return c;
                }
            }
        }
        for (uint32_t i = 0; i < ms.stage_40_count; ++i) {
            float sx = 0, sy = 0, sz = 0;
            const uint8_t* snp = nullptr;
            if (seh_read_stage_coords(stages, ms.stage_40_idxs[i], sx, sy, sz, snp)) {
                if (c.stage_name.empty()) {
                    c.stage_name = read_pa_str(snp);
                }
                if (is_coord_nonzero(sx, sy, sz)) {
                    c.valid = true;
                    c.x = sx;
                    c.y = sy;
                    c.z = sz;
                    c.source = CoordSource::StageStatic;
                    c.stage_name = read_pa_str(snp);
                    return c;
                }
            }
        }
        if (syms_.g_world_mgr) {
            for (uint32_t i = 0; i < ms.npc_sched_count; ++i) {
                float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                if (seh_resolve_npc_schedule_coord(syms_.g_world_mgr, ms.npc_sched_keys[i], sx, sy, sz)) {
                    c.valid = true;
                    c.x = sx;
                    c.y = sy;
                    c.z = sz;
                    c.source = CoordSource::NpcSchedule;
                    return c;
                }
            }
        }
        return c;
    };

    auto populate_required_items = [&](const RawMissionStatic& src, QuestStepInfo& dst) {
        for (uint32_t r = 0; r < src.req_item_count; ++r) {
            const uint16_t item_idx = src.req_item_idxs[r];
            uint32_t item_key = 0;
            const uint8_t* inp = nullptr;
            const uint8_t* iloc_name = nullptr;
            const uint8_t* iloc_hint = nullptr;
            if (!seh_read_item_locs(items, item_idx, item_key, inp, iloc_name, iloc_hint)) {
                continue;
            }
            RequiredItemInfo req{};
            req.item_idx = item_idx;
            req.item_key = item_key;
            req.internal_name = read_pa_str(inp);
            req.display_name = read_loc_str(l10n, iloc_name);
            if (req.display_name.empty()) {
                req.display_name = req.internal_name;
            }
            req.hint_text = read_loc_str(l10n, iloc_hint);
            req.required_count = src.req_item_counts[r];
            const auto own_it = owned_by_idx.find(item_idx);
            req.owned_count = (own_it != owned_by_idx.end()) ? own_it->second : 0;
            dst.required_items.push_back(std::move(req));
        }
    };

    // 3. Build QuestEntry list for all active top-level missions.
    out_snapshot.quests.reserve(128);
    const QuestEntry* focus_entry_ptr = nullptr;

    for (const auto& row : rows) {
        const auto it = mission_key_to_idx_.find(row.mission_key);
        if (it == mission_key_to_idx_.end()) {
            continue;
        }
        const uint16_t midx = it->second;
        uint32_t mkey = 0;
        const uint8_t* mnp = nullptr;
        const uint8_t* mip = nullptr;
        if (!seh_read_info_entry(missions, midx, mkey, mnp, mip)) {
            continue;
        }
        RawMissionStatic ms{};
        if (!read_mission_static_safe(mip, ms)) {
            continue;
        }
        if (ms.parent_mission_idx != 0xFFFFu) {
            continue;
        }

        const std::string title = read_loc_str(l10n, ms.loc_title);
        if (title.empty()) {
            continue;
        }

        QuestEntry qe{};
        qe.mission_idx = midx;
        qe.mission_key = mkey;
        qe.parent_quest_idx = ms.parent_quest_idx;
        qe.internal_name = read_pa_str(mnp);
        qe.title = title;
        qe.description = read_loc_str(l10n, ms.loc_desc);
        qe.accept_timestamp = row.accept_ts;

        std::string parent_quest_internal;
        if (ms.parent_quest_idx != 0xFFFFu && ms.parent_quest_idx < quests.count) {
            const uint8_t* qnp = nullptr;
            const uint8_t* qloc = nullptr;
            if (seh_read_quest_title_loc(quests, ms.parent_quest_idx, qnp, qloc)) {
                parent_quest_internal = read_pa_str(qnp);
                qe.parent_quest_title = read_loc_str(l10n, qloc);
            }
        }
        qe.category = classify_quest_category(qe.internal_name, parent_quest_internal, ms.mission_group_flag);
        qe.region = classify_region_from_identifier(qe.internal_name);
        if (qe.region == WorldRegion::All && !parent_quest_internal.empty()) {
            qe.region = classify_region_from_identifier(parent_quest_internal);
        }

        const bool is_available_row =
            (row.state == kMissionStateAvailable1 || row.state == kMissionStateAvailable2);
        const bool is_completed_row =
            (row.state == kMissionStateCompleted1 || row.state == kMissionStateCompleted2);

        bool has_completed_journal_sub = false;
        if (ms.sub_count > 0) {
            for (uint32_t s = 0; s < ms.sub_count; ++s) {
                const uint16_t sidx = ms.sub_idxs[s];
                uint32_t skey = 0;
                const uint8_t* snp = nullptr;
                const uint8_t* sip = nullptr;
                if (!seh_read_info_entry(missions, sidx, skey, snp, sip)) {
                    continue;
                }
                RawMissionStatic sms{};
                if (!read_mission_static_safe(sip, sms)) {
                    continue;
                }

                QuestStepInfo step{};
                step.mission_idx = sidx;
                step.mission_key = skey;
                step.internal_name = read_pa_str(snp);
                step.objective_text = read_loc_str(l10n, sms.loc_title);
                if (step.objective_text.empty()) {
                    step.objective_text = step.internal_name;
                }

                const auto st_it = state_by_key.find(skey);
                if (is_completed_row) {
                    step.status = StepStatus::Completed;
                } else if (st_it != state_by_key.end()) {
                    if (st_it->second.state == kMissionStateActive) {
                        step.status = StepStatus::Active;
                        qe.has_active_sub = true;
                        qe.active_step_index = static_cast<int32_t>(qe.steps.size());
                    } else if (st_it->second.state == kMissionStateCompleted1 ||
                               st_it->second.state == kMissionStateCompleted2) {
                        step.status = StepStatus::Completed;
                        if (st_it->second.state == kMissionStateCompleted1) {
                            has_completed_journal_sub = true;
                        }
                    }
                }

                step.coord = resolve_step_coord(sms);
                populate_required_items(sms, step);
                qe.steps.push_back(std::move(step));
            }
            if (is_completed_row) {
                qe.lifecycle = QuestLifecycleStatus::Completed;
                qe.is_active_journal_quest = false;
                qe.is_available_quest = false;
            } else if (is_available_row) {
                qe.lifecycle = QuestLifecycleStatus::NotStarted;
                qe.is_active_journal_quest = false;
                qe.is_available_quest = true;
            } else {
                // Only quests with an accepted/active (0x0102) or journal-progressed (0x0105) sub-mission
                // belong in the player's active Quest Journal; world encounters have 0x0002 or 0x0202 subs.
                qe.is_active_journal_quest = qe.has_active_sub || has_completed_journal_sub;
                qe.is_available_quest = false;
                qe.lifecycle = qe.is_active_journal_quest
                    ? QuestLifecycleStatus::InProgress
                    : QuestLifecycleStatus::NotStarted;
            }
        } else {
            QuestStepInfo step{};
            step.mission_idx = midx;
            step.mission_key = mkey;
            step.internal_name = qe.internal_name;
            step.objective_text = qe.title;
            step.status = is_completed_row ? StepStatus::Completed
                                           : (is_available_row ? StepStatus::Upcoming : StepStatus::Active);
            step.coord = resolve_step_coord(ms);
            populate_required_items(ms, step);
            qe.active_step_index = 0;
            const bool is_world_start_stub =
                qe.internal_name.size() >= 6 &&
                qe.internal_name.compare(qe.internal_name.size() - 6, 6, "_Start") == 0;
            if (is_completed_row) {
                qe.lifecycle = QuestLifecycleStatus::Completed;
                qe.is_active_journal_quest = false;
                qe.is_available_quest = false;
            } else if (is_available_row) {
                qe.lifecycle = QuestLifecycleStatus::NotStarted;
                qe.is_active_journal_quest = false;
                qe.is_available_quest = true;
            } else {
                qe.is_active_journal_quest = !is_world_start_stub;
                qe.is_available_quest = false;
                qe.lifecycle = qe.is_active_journal_quest
                    ? QuestLifecycleStatus::InProgress
                    : QuestLifecycleStatus::NotStarted;
            }
            qe.has_active_sub = qe.is_active_journal_quest;
            qe.steps.push_back(std::move(step));
        }

        if (qe.active_step_index > 0) {
            for (int32_t k = 0; k < qe.active_step_index; ++k) {
                if (qe.steps[static_cast<size_t>(k)].status == StepStatus::Upcoming) {
                    qe.steps[static_cast<size_t>(k)].status = StepStatus::Completed;
                }
            }
        }

        // Only run approximate landmark text matching for active journal quests; skipping 1,100+ unaccepted
        // world stubs and completed quests eliminates >95% of per-refresh CPU cost on the simulation thread.
        if (qe.is_active_journal_quest && !landmark_cache_.empty()) {
            for (auto& st : qe.steps) {
                if (!st.coord.valid) {
                    match_dynamic_quest_landmark(
                        landmark_cache_,
                        st.objective_text,
                        qe.title,
                        "",
                        qe.description,
                        st.coord.stage_name,
                        st.coord);
                }
            }
        }

        resolve_best_objective(qe, ps.px, ps.pz);
        out_snapshot.quests.push_back(std::move(qe));
    }

    // 3b. Ensure UIMapManager hooks are active before applying vanilla map filters and refreshing live icons.
    ensure_ui_map_vtable_hooks();
    set_minimap_mirror_options(cfg.show_minimap_icons_on_world_map, cfg.language);
    apply_vanilla_map_filters(cfg.hide_learned_memories_on_map, cfg.reveal_teleporters_on_map);
    sync_live_teleporter_map_icons(cfg.reveal_teleporters_on_map);
    sync_unknown_merchant_map_icons(cfg.reveal_unknown_merchants_on_map);
    sync_mirrored_minimap_icons(cfg.show_minimap_icons_on_world_map);
    sync_quest_map_markers(cfg, now_ms, false);
    const uint8_t* kn_state_arr = nullptr;
    uint32_t kn_state_cnt = 0;
    const bool have_kn_state = seh_read_knowledge_learned_array(ps.self_comps, kn_state_arr, kn_state_cnt);
    const bool have_player_pos_live = is_coord_nonzero(ps.px, ps.py, ps.pz);

    if (memory_cache_built_) {
        out_snapshot.memory_fragments.reserve(cached_memory_fragments_.size());
        uint32_t learned_total = 0;
        for (const auto& base_mf : cached_memory_fragments_) {
            MemoryFragmentEntry mf = base_mf;
            mf.is_learned = have_kn_state && seh_is_knowledge_learned(kn_state_arr, kn_state_cnt, mf.knowledge_idx);
            if (mf.is_learned) {
                ++learned_total;
            }
            if (have_player_pos_live) {
                mf.distance_m = horizontal_distance(ps.px, ps.pz, mf.x, mf.z);
                mf.bearing_deg = compute_bearing_deg(ps.px, ps.pz, mf.x, mf.z);
                mf.compass_dir = bearing_to_compass(mf.bearing_deg);
            }
            out_snapshot.memory_fragments.push_back(std::move(mf));
        }
        out_snapshot.memory_learned_count = learned_total;
    }

    // 3b2. Populate Abyss Nexus Teleporters with live acquired/missing status from ClientKnowledgeActorComponent (+0x150).
    if (teleporter_cache_built_) {
        out_snapshot.teleporters.reserve(cached_teleporters_.size());
        uint32_t unlocked_total = 0;
        for (const auto& base_tp : cached_teleporters_) {
            TeleporterEntry tp = base_tp;
            tp.is_unlocked = have_kn_state &&
                seh_is_knowledge_learned_at_level(kn_state_arr, kn_state_cnt, tp.knowledge_idx, tp.req_level);
            if (tp.is_unlocked) {
                ++unlocked_total;
            }
            if (have_player_pos_live) {
                tp.distance_m = horizontal_distance(ps.px, ps.pz, tp.x, tp.z);
                tp.bearing_deg = compute_bearing_deg(ps.px, ps.pz, tp.x, tp.z);
                tp.compass_dir = bearing_to_compass(tp.bearing_deg);
            }
            out_snapshot.teleporters.push_back(std::move(tp));
        }
        out_snapshot.teleporter_unlocked_count = unlocked_total;
    }

    // 3b3. Populate Expanded 100% Completion POIs/Knowledge/Mounts/Factions/Puzzles with live learned state.
    if (completion_poi_cache_built_) {
        out_snapshot.completion_pois.reserve(cached_completion_pois_.size());
        uint32_t poi_done_total = 0;
        for (const auto& base_p : cached_completion_pois_) {
            CompletionPoiEntry p = base_p;
            if (p.knowledge_idx != 0xFFFFu && have_kn_state) {
                p.is_completed = seh_is_knowledge_learned_at_level(kn_state_arr, kn_state_cnt, p.knowledge_idx, 1u);
            }
            if (p.is_completed) {
                ++poi_done_total;
            }
            if (p.has_coord && have_player_pos_live) {
                p.distance_m = horizontal_distance(ps.px, ps.pz, p.x, p.z);
                p.bearing_deg = compute_bearing_deg(ps.px, ps.pz, p.x, p.z);
                p.compass_dir = bearing_to_compass(p.bearing_deg);
            }
            out_snapshot.completion_pois.push_back(std::move(p));
        }
        out_snapshot.poi_completed_count = poi_done_total;
    }

    // 3b4. Populate Item-to-Vendor catalog with live distances from player (only when overlay is open).
    if (include_vendor_offers && vendor_catalog_built_) {
        std::unordered_map<uint32_t, CachedNpcWorldPos> live_npc_pos;
        {
            std::lock_guard<std::mutex> lk(g_live_npc_pos_mutex);
            live_npc_pos = g_live_npc_pos_by_sched;
        }
        out_snapshot.vendor_offers.reserve(cached_vendor_offers_.size());
        for (const auto& base_v : cached_vendor_offers_) {
            VendorItemOffer v = base_v;
            if (!v.has_coord && !live_npc_pos.empty()) {
                const auto pit = live_npc_pos.find(v.npc_sched_idx);
                if (pit != live_npc_pos.end()) {
                    v.has_coord = true;
                    v.x = pit->second.x;
                    v.y = pit->second.y;
                    v.z = pit->second.z;
                }
            }
            if (v.has_coord && have_player_pos_live) {
                v.distance_m = horizontal_distance(ps.px, ps.pz, v.x, v.z);
                v.bearing_deg = compute_bearing_deg(ps.px, ps.pz, v.x, v.z);
                v.compass_dir = bearing_to_compass(v.bearing_deg);
            }
            out_snapshot.vendor_offers.push_back(std::move(v));
        }
    }

    // 3c. Populate regional Bounties with live NotAccepted / Active / Completed state from ClientQuestManager tbl_68.
    if (bounty_cache_built_) {
        const bool have_player_pos = is_coord_nonzero(ps.px, ps.py, ps.pz);
        out_snapshot.bounties.reserve(cached_bounties_.size());
        uint32_t completed_total = 0;
        for (const auto& cb : cached_bounties_) {
            BountyEntry b = cb.base;
            bool is_completed = false;
            bool is_active = false;
            const auto pit = state_by_key.find(b.mission_key);
            if (pit != state_by_key.end()) {
                if (pit->second.state == kMissionStateCompleted1 ||
                    pit->second.state == kMissionStateCompleted2) {
                    is_completed = true;
                } else if (cb.sub_mission_keys.empty() && pit->second.state == kMissionStateActive) {
                    is_active = true;
                }
            }
            if (!is_completed && !cb.sub_mission_keys.empty()) {
                const uint32_t last_sub_key = cb.sub_mission_keys.back();
                const auto lit = state_by_key.find(last_sub_key);
                if (lit != state_by_key.end() &&
                    (lit->second.state == kMissionStateCompleted1 ||
                     lit->second.state == kMissionStateCompleted2)) {
                    is_completed = true;
                } else {
                    for (uint32_t skey : cb.sub_mission_keys) {
                        const auto sit = state_by_key.find(skey);
                        if (sit != state_by_key.end() &&
                            (sit->second.state == kMissionStateActive ||
                             sit->second.state == kMissionStateCompleted1)) {
                            is_active = true;
                            break;
                        }
                    }
                }
            }
            if (is_completed) {
                b.status = BountyStatus::Completed;
                ++completed_total;
            } else if (is_active) {
                b.status = BountyStatus::Active;
            } else {
                b.status = BountyStatus::NotAccepted;
            }
            if (have_player_pos && b.outlaw_coord.valid) {
                b.distance_m = horizontal_distance(ps.px, ps.pz, b.outlaw_coord.x, b.outlaw_coord.z);
                b.bearing_deg = compute_bearing_deg(ps.px, ps.pz, b.outlaw_coord.x, b.outlaw_coord.z);
                b.compass_dir = bearing_to_compass(b.bearing_deg);
            }
            out_snapshot.bounties.push_back(std::move(b));
        }
        out_snapshot.bounty_completed_count = completed_total;
    }

    if (focus_mission_key != 0) {
        for (const auto& q : out_snapshot.quests) {
            if (q.mission_key == focus_mission_key) {
                focus_entry_ptr = &q;
                break;
            }
        }
    }

    // 4. Scan loaded world actors in ClientActorContainer with per-entry SEH protection.
    InfoMgrView gimmicks{};
    InfoMgrView chars{};
    InfoMgrView dropsets{};
    if (syms_.g_dropset_info_mgr) {
        seh_get_info_mgr_view(syms_.g_dropset_info_mgr, dropsets);
    }
    if (syms_.can_scan_nearby_world() &&
        is_coord_nonzero(ps.px, ps.py, ps.pz) &&
        seh_get_info_mgr_view(syms_.g_gimmick_info_mgr, gimmicks) &&
        seh_get_info_mgr_view(syms_.g_character_info_mgr, chars)) {

        const uint8_t* const* actor_arr = nullptr;
        uint32_t total_loaded = 0;
        if (seh_get_actor_container(ps.actor_mgr, actor_arr, total_loaded)) {
            out_snapshot.total_loaded_actors = total_loaded;

            const UiLanguage lang = cfg.language;
            auto pick_lang = [&](const char* en, const char* de_str, const char* zh) -> const char* {
                switch (lang) {
                    case UiLanguage::German:  return de_str;
                    case UiLanguage::Chinese: return zh;
                    case UiLanguage::English:
                    default:                  return en;
                }
            };
            struct SearchCriterion {
                std::vector<std::string> tokens;
                std::vector<uint16_t> req_item_idxs;
                std::string label;
                bool whole_word_only = false;
            };
            auto filter_prose_stopwords = [](std::vector<std::string>& toks) {
                static constexpr std::string_view kStop[] = {
                    "the", "and", "for", "with", "from", "into", "that", "this", "have", "has",
                    "are", "was", "were", "can", "will", "not", "but", "out", "all", "one",
                    "two", "three", "use", "get", "man", "old", "new", "find", "talk", "help",
                    "locate", "check", "investigate", "speak", "return", "complete", "broken",
                    "scattered", "load", "near", "around", "about", "there", "their", "your",
                    "you", "him", "her", "them", "they", "who", "what", "where", "when",
                    "der", "die", "das", "den", "dem", "des", "ein", "eine", "einen", "einem",
                    "mit", "aus", "und", "fuer", "von", "zum", "zur", "bei", "nach", "ueber",
                    "finde", "sprich", "rede", "hilf", "untersuche", "kehre",
                };
                toks.erase(std::remove_if(toks.begin(), toks.end(), [&](const std::string& t) {
                    if (t.size() < 4u) return true;
                    for (std::string_view sw : kStop) {
                        if (t.size() == sw.size() && contains_icase(t, sw)) {
                            return true;
                        }
                    }
                    return false;
                }), toks.end());
            };
            std::vector<SearchCriterion> criteria;
            const bool manual_query = !nearby_search_query.empty();
            const bool filter_active = manual_query || (focus_entry_ptr != nullptr);

            if (manual_query) {
                out_snapshot.nearby_filter_label = std::string(pick_lang("Search: ", "Suche: ", "搜索: ")) + nearby_search_query;
                SearchCriterion c{};
                c.tokens = tokenize_identifier(nearby_search_query);
                if (c.tokens.empty()) {
                    // Preserve short or non-tokenized manual queries (even length 1) so the filter
                    // never silently falls back to Scan All Resources.
                    size_t qs = 0;
                    size_t qe = nearby_search_query.size();
                    while (qs < qe && static_cast<unsigned char>(nearby_search_query[qs]) <= ' ') ++qs;
                    while (qe > qs && static_cast<unsigned char>(nearby_search_query[qe - 1]) <= ' ') --qe;
                    if (qe > qs) {
                        c.tokens.push_back(nearby_search_query.substr(qs, qe - qs));
                    }
                }
                expand_search_synonyms(nearby_search_query, c.tokens);
                c.label = nearby_search_query;
                if (!c.tokens.empty()) {
                    criteria.push_back(std::move(c));
                }
            } else if (focus_entry_ptr) {
                out_snapshot.nearby_filter_label = std::string(pick_lang("Quest: ", "Quest: ", "任务: ")) + focus_entry_ptr->title;
                std::unordered_set<std::string> seen_labels;
                for (const auto& step : focus_entry_ptr->steps) {
                    for (const auto& req : step.required_items) {
                        const std::string dedup_key = req.internal_name.empty() ? req.display_name : req.internal_name;
                        if (seen_labels.insert(dedup_key).second) {
                            SearchCriterion c{};
                            if (req.item_idx != 0xFFFFu) {
                                c.req_item_idxs.push_back(req.item_idx);
                            }
                            c.tokens = tokenize_identifier(req.internal_name);
                            auto disp_toks = tokenize_identifier(req.display_name);
                            for (auto& t : disp_toks) c.tokens.push_back(std::move(t));
                            expand_search_synonyms(req.internal_name, c.tokens);
                            expand_search_synonyms(req.display_name, c.tokens);
                            c.label = req.display_name;
                            if (!c.tokens.empty() || !c.req_item_idxs.empty()) {
                                criteria.push_back(std::move(c));
                            }
                        }
                    }
                    if (!step.coord.stage_name.empty() && seen_labels.insert(step.coord.stage_name).second) {
                        SearchCriterion c{};
                        c.tokens = tokenize_identifier(step.coord.stage_name);
                        expand_search_synonyms(step.coord.stage_name, c.tokens);
                        c.label = step.coord.stage_name;
                        if (!c.tokens.empty()) {
                            criteria.push_back(std::move(c));
                        }
                    }
                    if (step.status != StepStatus::Completed && !step.objective_text.empty() &&
                        seen_labels.insert(step.objective_text).second) {
                        SearchCriterion c{};
                        c.tokens = tokenize_identifier(step.objective_text);
                        filter_prose_stopwords(c.tokens);
                        expand_search_synonyms(step.objective_text, c.tokens);
                        c.label = step.objective_text;
                        c.whole_word_only = true;
                        if (!c.tokens.empty()) {
                            criteria.push_back(std::move(c));
                        }
                    }
                }
                {
                    SearchCriterion c{};
                    c.tokens = tokenize_identifier(focus_entry_ptr->internal_name);
                    auto title_toks = tokenize_identifier(focus_entry_ptr->title);
                    filter_prose_stopwords(title_toks);
                    for (auto& t : title_toks) c.tokens.push_back(std::move(t));
                    auto desc_toks = tokenize_identifier(focus_entry_ptr->description);
                    filter_prose_stopwords(desc_toks);
                    for (auto& t : desc_toks) c.tokens.push_back(std::move(t));
                    expand_search_synonyms(focus_entry_ptr->title, c.tokens);
                    expand_search_synonyms(focus_entry_ptr->description, c.tokens);
                    c.label = focus_entry_ptr->title;
                    c.whole_word_only = true;
                    if (!c.tokens.empty()) {
                        criteria.push_back(std::move(c));
                    }
                }
            } else {
                out_snapshot.nearby_filter_label.clear();
            }

            const CachedItemName kEmptyItemName{};
            auto get_cached_item_name = [&](uint16_t item_idx) -> const CachedItemName& {
                auto it = item_name_cache_.find(item_idx);
                if (it != item_name_cache_.end()) {
                    return it->second;
                }
                if (!items.arr || item_idx >= items.count || !l10n.buf || l10n.size == 0) {
                    return kEmptyItemName;
                }
                CachedItemName entry{};
                uint32_t ikey = 0;
                const uint8_t* inp = nullptr;
                const uint8_t* iloc_name = nullptr;
                const uint8_t* iloc_hint = nullptr;
                if (!seh_read_item_locs(items, item_idx, ikey, inp, iloc_name, iloc_hint)) {
                    return kEmptyItemName;
                }
                entry.internal_name = read_pa_str(inp);
                entry.display_name = read_loc_str(l10n, iloc_name);
                if (entry.display_name.empty() && !entry.internal_name.empty()) {
                    entry.display_name = format_friendly_gimmick_name(entry.internal_name);
                }
                if (entry.display_name.empty() && entry.internal_name.empty()) {
                    return kEmptyItemName;
                }
                auto [ins_it, _] = item_name_cache_.emplace(item_idx, std::move(entry));
                return ins_it->second;
            };

            const CachedActorDrops kEmptyDrops{};
            auto get_gimmick_drops = [&](uint16_t sidx, const uint8_t* gip) -> const CachedActorDrops& {
                auto it = gimmick_drop_cache_.find(sidx);
                if (it != gimmick_drop_cache_.end()) {
                    return it->second;
                }
                if (!dropsets.arr || !gip) {
                    return kEmptyDrops;
                }
                CachedActorDrops entry{};
                uint16_t raw_items[16]{};
                uint32_t raw_cnt = 0;
                seh_read_gimmick_drops(gip, dropsets, entry.is_housing, raw_items, raw_cnt, 16u);
                entry.item_idxs.assign(raw_items, raw_items + raw_cnt);
                auto [ins_it, _] = gimmick_drop_cache_.emplace(sidx, std::move(entry));
                return ins_it->second;
            };

            auto get_char_drops = [&](uint16_t sidx, const uint8_t* cip) -> const CachedActorDrops& {
                auto it = char_drop_cache_.find(sidx);
                if (it != char_drop_cache_.end()) {
                    return it->second;
                }
                if (!dropsets.arr || !cip) {
                    return kEmptyDrops;
                }
                CachedActorDrops entry{};
                uint16_t raw_items[16]{};
                uint32_t raw_cnt = 0;
                seh_read_character_drops(cip, dropsets, entry.is_catchable, raw_items, raw_cnt, 16u);
                entry.item_idxs.assign(raw_items, raw_items + raw_cnt);
                auto [ins_it, _] = char_drop_cache_.emplace(sidx, std::move(entry));
                return ins_it->second;
            };

            const float max_dist = cfg.resource_scan_radius_meters;
            const size_t min_tok_len = manual_query ? 1u : 3u;

            for (uint32_t i = 0; i < total_loaded; ++i) {
                RawLoadedActor a{};
                if (!seh_read_loaded_actor_entry(actor_arr, i, ps.self_actor_key, a)) {
                    continue;
                }
                const float dist = horizontal_distance(ps.px, ps.pz, a.x, a.z);
                if (!std::isfinite(dist) || dist > max_dist) {
                    continue;
                }

                uint32_t skey = 0;
                const uint8_t* snp = nullptr;
                const uint8_t* sip = nullptr;
                const uint8_t* char_loc = nullptr;
                const bool is_gimmick = (a.actor_type == kActorTypeGimmick);
                const bool ok = is_gimmick
                    ? seh_read_info_entry(gimmicks, a.static_idx, skey, snp, sip)
                    : seh_read_character_entry_ex(chars, a.static_idx, skey, snp, char_loc, sip);
                if (!ok) continue;

                const std::string internal_name = read_pa_str(snp);
                if (internal_name.empty()) continue;

                const CachedActorDrops& drops = is_gimmick
                    ? get_gimmick_drops(a.static_idx, sip)
                    : get_char_drops(a.static_idx, sip);

                // Never discard a non-housing gatherable gimmick that actually has real drop items.
                if (!manual_query && !a.has_direct_item && is_gimmick &&
                    (drops.is_housing || drops.item_idxs.empty())) {
                    if (is_decorative_clutter_prop(internal_name)) {
                        continue;
                    }
                }

                // Collect effective drop item indices and their localized display names.
                std::vector<uint16_t> eff_drop_idxs = drops.item_idxs;
                if (a.has_direct_item && a.direct_item_key != 0xFFFFu) {
                    if (std::find(eff_drop_idxs.begin(), eff_drop_idxs.end(), a.direct_item_key) == eff_drop_idxs.end()) {
                        eff_drop_idxs.insert(eff_drop_idxs.begin(), a.direct_item_key);
                    }
                }
                std::vector<std::string> drop_display_names;
                drop_display_names.reserve(eff_drop_idxs.size());
                for (uint16_t didx : eff_drop_idxs) {
                    const auto& iname = get_cached_item_name(didx);
                    if (!iname.display_name.empty()) {
                        if (std::find(drop_display_names.begin(), drop_display_names.end(), iname.display_name) == drop_display_names.end()) {
                            drop_display_names.push_back(iname.display_name);
                        }
                    }
                }

                // Resolve human-readable localized display name for ground drops, characters/NPCs, and gatherables.
                std::string display_name;
                if (a.has_direct_item && a.direct_item_key < items.count) {
                    const auto& iname = get_cached_item_name(a.direct_item_key);
                    display_name = iname.display_name;
                    if (!display_name.empty() && a.direct_item_count > 1) {
                        display_name += " (x" + std::to_string(a.direct_item_count) + ")";
                    }
                } else if (!is_gimmick && char_loc != nullptr) {
                    display_name = read_loc_str(l10n, char_loc);
                }
                if (display_name.empty()) {
                    display_name = format_friendly_gimmick_name(internal_name);
                }

                std::string matched_for;
                NearbyTargetKind resolved_kind = NearbyTargetKind::Gatherable;
                bool have_resolved_kind = false;

                if (!filter_active) {
                    const NearbyAllResourcesDecision dec = classify_nearby_all_resources(
                        is_gimmick,
                        a.has_direct_item,
                        drops.is_housing,
                        drops.is_catchable,
                        internal_name,
                        display_name,
                        drop_display_names,
                        lang);
                    if (dec.matched) {
                        matched_for = dec.matched_for;
                        resolved_kind = dec.kind;
                        have_resolved_kind = true;
                    }
                } else if (!criteria.empty()) {
                    for (const auto& crit : criteria) {
                        // 1. Exact item_idx match against actor's verified drop table (highest accuracy for quests).
                        for (uint16_t req_idx : crit.req_item_idxs) {
                            if (std::find(eff_drop_idxs.begin(), eff_drop_idxs.end(), req_idx) != eff_drop_idxs.end()) {
                                const auto& iname = get_cached_item_name(req_idx);
                                const std::string& lbl = iname.display_name.empty() ? crit.label : iname.display_name;
                                matched_for = std::string(pick_lang("Drops: ", "Beute: ", "掉落: ")) + lbl;
                                break;
                            }
                        }
                        if (!matched_for.empty()) break;

                        // 2. Token match against actor's dropped item display & internal names.
                        for (const auto& tok : crit.tokens) {
                            if (tok.size() < min_tok_len) continue;
                            for (uint16_t didx : eff_drop_idxs) {
                                const auto& iname = get_cached_item_name(didx);
                                const bool hit = crit.whole_word_only
                                    ? (contains_word_icase(iname.display_name, tok) || contains_word_icase(iname.internal_name, tok))
                                    : (contains_icase(iname.display_name, tok) || contains_icase(iname.internal_name, tok));
                                if (hit) {
                                    const std::string& lbl = iname.display_name.empty() ? crit.label : iname.display_name;
                                    matched_for = std::string(pick_lang("Drops: ", "Beute: ", "掉落: ")) + lbl;
                                    break;
                                }
                            }
                            if (!matched_for.empty()) break;
                        }
                        if (!matched_for.empty()) break;

                        // 3. Token match against actor display & internal names (including expanded synonyms).
                        for (const auto& tok : crit.tokens) {
                            const bool hit = (tok.size() >= min_tok_len) && (crit.whole_word_only
                                ? (contains_word_icase(display_name, tok) || contains_word_icase(internal_name, tok))
                                : (contains_icase(display_name, tok) || contains_icase(internal_name, tok)));
                            if (hit) {
                                matched_for = crit.label;
                                if (!drop_display_names.empty()) {
                                    matched_for += "  (" + format_drop_summary(drop_display_names, lang) + ")";
                                }
                                break;
                            }
                        }
                        if (!matched_for.empty()) break;
                    }
                    // When focused on a quest, also surface nearby active puzzle/power gimmicks
                    // (e.g. GimmickKuKuBattery, Tesla coils, lamp cores, switches) within 250 m of
                    // the player or any active step coordinate so puzzle objectives are never missed.
                    if (matched_for.empty() && focus_entry_ptr != nullptr && !manual_query &&
                        is_gimmick && !drops.is_housing &&
                        is_puzzle_or_quest_gimmick(internal_name, display_name)) {
                        bool near_quest_area = (dist <= 250.0f);
                        if (!near_quest_area) {
                            for (const auto& step : focus_entry_ptr->steps) {
                                if (step.status != StepStatus::Completed && step.coord.valid &&
                                    horizontal_distance(step.coord.x, step.coord.z, a.x, a.z) <= 250.0f) {
                                    near_quest_area = true;
                                    break;
                                }
                            }
                        }
                        if (near_quest_area) {
                            matched_for = pick_lang("Quest Puzzle Object", "Quest-Raetselobjekt", "任务解谜机关");
                            resolved_kind = NearbyTargetKind::Gatherable;
                            have_resolved_kind = true;
                        }
                    }
                }

                if (matched_for.empty()) {
                    continue;
                }

                NearbyResourceMatch m{};
                m.actor_key = a.actor_key;
                m.static_key = skey;
                if (have_resolved_kind) {
                    m.kind = resolved_kind;
                } else if (a.has_direct_item ||
                    (is_gimmick &&
                     (contains_icase(internal_name, "treasure") ||
                      contains_icase(internal_name, "chest") ||
                      contains_icase(internal_name, "box_")))) {
                    m.kind = NearbyTargetKind::Loot;
                } else if (is_gimmick) {
                    m.kind = NearbyTargetKind::Gatherable;
                } else if (drops.is_catchable || is_wildlife_actor(internal_name, display_name)) {
                    m.kind = NearbyTargetKind::Wildlife;
                } else {
                    m.kind = contains_icase(internal_name, "MON_") ? NearbyTargetKind::Enemy : NearbyTargetKind::Npc;
                }
                m.internal_name = internal_name;
                m.display_name = display_name;
                m.matched_for = matched_for;
                m.x = a.x;
                m.y = a.y;
                m.z = a.z;
                m.distance_m = dist;
                m.bearing_deg = compute_bearing_deg(ps.px, ps.pz, a.x, a.z);
                m.compass_dir = bearing_to_compass(m.bearing_deg);
                out_snapshot.nearby_matches.push_back(std::move(m));
            }

            std::sort(out_snapshot.nearby_matches.begin(), out_snapshot.nearby_matches.end(),
                [](const NearbyResourceMatch& a, const NearbyResourceMatch& b) {
                    if (a.distance_m != b.distance_m) return a.distance_m < b.distance_m;
                    return a.actor_key < b.actor_key;
                });
            if (out_snapshot.nearby_matches.size() > 80) {
                out_snapshot.nearby_matches.resize(80);
            }
        }
    }

    return true;
}

bool QuestGameBridge::is_pin_in_flight(uint64_t now_ms) const noexcept {
    std::unique_lock<std::mutex> lock(pin_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return true;
    }
    if (!pin_in_flight_) {
        return false;
    }
    return now_ms >= pin_in_flight_since_ms_ && (now_ms - pin_in_flight_since_ms_) < kPinInFlightTimeoutMs;
}

bool QuestGameBridge::dispatch_pin_command(const PinCommand& cmd, uint64_t now_ms) {
    if (cmd.type == PinCommand::Type::None) {
        return false;
    }
    RawPlayerState ps{};
    if (!seh_read_player_state(syms_, ps) || !ps.ready) {
        return false;
    }

    ActivePinStatus cur{};
    {
        std::lock_guard<std::mutex> lock(pin_mutex_);
        if (pin_in_flight_ && now_ms >= pin_in_flight_since_ms_ &&
            (now_ms - pin_in_flight_since_ms_) < kPinInFlightTimeoutMs) {
            return false;
        }
        cur = active_pin_;
    }

    NaxServerPinCommandData data{};
    if (cmd.type == PinCommand::Type::ClearPin) {
        if (!cur.has_mod_pin || cur.pin_uid == kInvalidPinUid) {
            return false;
        }
        data.op = 2;
        data.has_old_pin = 1;
        data.old_pin_uid = cur.pin_uid;
        data.old_is_trace_pin = cur.is_trace_pin ? 1u : 0u;
        data.old_x = cur.x;
        data.old_z = cur.z;
    } else if (cmd.type == PinCommand::Type::SetPin) {
        if (!is_coord_nonzero(cmd.x, cmd.y, cmd.z)) {
            return false;
        }
        const bool replacing = cmd.replace_previous && cur.has_mod_pin && cur.pin_uid != kInvalidPinUid;
        data.op = replacing ? 3u : 1u;
        data.has_old_pin = replacing ? 1u : 0u;
        data.old_pin_uid = replacing ? cur.pin_uid : kInvalidPinUid;
        data.old_is_trace_pin = cur.is_trace_pin ? 1u : 0u;
        data.old_x = cur.x;
        data.old_z = cur.z;
        data.icon_type = cmd.is_trace_pin ? 0u : std::min<uint8_t>(cmd.icon_type, kMaxNormalPinIcon);
        data.color_index = std::min<uint8_t>(cmd.color_index, kMaxPinColorIndex);
        data.is_trace_pin = cmd.is_trace_pin ? 1u : 0u;
        data.x = cmd.x;
        data.y = cmd.y;
        data.z = cmd.z;
    }

    {
        std::lock_guard<std::mutex> lock(pin_mutex_);
        pending_pin_label_ = cmd.label;
        pending_pin_detail_ = cmd.detail;
        pin_in_flight_ = true;
        pin_in_flight_since_ms_ = now_ms;
    }

    const bool posted = seh_post_pin_task(syms_, ps.self_actor_key, ps.self_session_id, data);
    if (!posted) {
        std::lock_guard<std::mutex> lock(pin_mutex_);
        pin_in_flight_ = false;
        nax::Logger::instance().warn("Failed to post native map pin task (op=%u).", static_cast<unsigned>(data.op));
        return false;
    }

    nax::Logger::instance().info(
        "Dispatched native map pin op=%u trace=%u pos=(%.1f, %.1f, %.1f) old_uid=0x%llX label='%s'.",
        static_cast<unsigned>(data.op),
        static_cast<unsigned>(data.is_trace_pin),
        data.x, data.y, data.z,
        static_cast<unsigned long long>(data.old_pin_uid),
        cmd.label.c_str());
    return true;
}

void QuestGameBridge::drain_pin_feedback() {
    auto& ring = pin_feedback_ring();
    uint32_t r = ring.read_idx.load(std::memory_order_relaxed);
    const uint32_t w = ring.write_idx.load(std::memory_order_acquire);
    if (r == w) {
        return;
    }

    std::lock_guard<std::mutex> lock(pin_mutex_);
    while (r != w) {
        const auto& it = ring.items[r & (kPinFeedbackRingCap - 1u)];
        ++r;
        pin_in_flight_ = false;
        if (!it.ok) {
            if (it.old_pin_removed) {
                active_pin_ = ActivePinStatus{};
                publish_desired_mod_pin(false, 0.0f, 0.0f, 0.0f, {});
            }
            nax::Logger::instance().warn("Server pin op=%u failed or pin limit reached (oldRemoved=%d).",
                static_cast<unsigned>(it.op), it.old_pin_removed ? 1 : 0);
            continue;
        }
        if (it.op == 2) {
            active_pin_ = ActivePinStatus{};
            publish_desired_mod_pin(false, 0.0f, 0.0f, 0.0f, {});
            nax::Logger::instance().info("Cleared QuestHelper native map pin.");
        } else if (it.op == 1 || it.op == 3) {
            active_pin_.has_mod_pin = true;
            active_pin_.pin_uid = it.new_pin_uid;
            active_pin_.is_trace_pin = it.is_trace_pin;
            active_pin_.x = it.x;
            active_pin_.y = it.y;
            active_pin_.z = it.z;
            active_pin_.label = pending_pin_label_;
            active_pin_.detail = pending_pin_detail_;
            publish_desired_mod_pin(true, active_pin_.x, active_pin_.y, active_pin_.z, active_pin_.label, active_pin_.detail);
            nax::Logger::instance().info(
                "Confirmed native map pin uid=0x%llX trace=%d pos=(%.1f, %.1f, %.1f) label='%s'.",
                static_cast<unsigned long long>(active_pin_.pin_uid),
                active_pin_.is_trace_pin ? 1 : 0,
                active_pin_.x, active_pin_.y, active_pin_.z,
                active_pin_.label.c_str());
        }
    }
    ring.read_idx.store(r, std::memory_order_release);
}

ActivePinStatus QuestGameBridge::active_pin_status() const {
    std::lock_guard<std::mutex> lock(pin_mutex_);
    return active_pin_;
}

void QuestGameBridge::tick_carried_actor_teleport(bool enabled, uint64_t now_ms, bool world_ready) {
    g_keep_carried_on_tp_atomic.store(enabled, std::memory_order_release);

    // Drain lock-free SPSC feedback ring from the server shard and log cleanly on the simulation thread.
    uint32_t fb_r = g_carried_tp_fb_ring.read_idx.load(std::memory_order_relaxed);
    const uint32_t fb_w = g_carried_tp_fb_ring.write_idx.load(std::memory_order_acquire);
    while (fb_r != fb_w) {
        const auto& it = g_carried_tp_fb_ring.items[fb_r & (kCarriedFbRingCap - 1u)];
        ++fb_r;
        if (it.catchee_actor_key != 0u && it.catchee_actor_key == last_client_catchee_key_) {
            last_client_catchee_key_ = 0u;
            last_client_catchee_owner_key_ = 0u;
        }
        if (it.outcome == 1u) {
            nax::Logger::instance().info(
                "Carried actor preserved across teleport: key=0x%08X type=%u -> sector=(%d,%d) pos=(%.1f, %.1f, %.1f).",
                it.catchee_actor_key,
                static_cast<unsigned>(it.actor_type),
                static_cast<int>(it.dest_sx),
                static_cast<int>(it.dest_sz),
                it.dest_x,
                it.dest_y,
                it.dest_z);
        } else if (it.outcome == 2u) {
            nax::Logger::instance().warn(
                "Carried actor key=0x%08X was no longer present on server after teleport.",
                it.catchee_actor_key);
        } else if (it.outcome == 5u) {
            nax::Logger::instance().info(
                "Installed zero-code-patch ServerTransformActorComponent pre-teleport hook (slot 42).");
        } else if (it.outcome == 6u) {
            nax::Logger::instance().info(
                "Installed zero-code-patch ServerPlayer sync teleport hook (slot 47, slots=%u).",
                it.catchee_actor_key);
        } else if (it.outcome == 7u) {
            nax::Logger::instance().warn(
                "ServerPlayer sync teleport hook skipped (reason=%u detail=%u).",
                static_cast<unsigned>(it.actor_type),
                it.catchee_actor_key);
        }
    }
    g_carried_tp_fb_ring.read_idx.store(fb_r, std::memory_order_release);

    if (!enabled || !syms_.can_preserve_carried_on_teleport()) {
        uint32_t exp_tp = 2u;
        if (g_pending_carried_tp.state.compare_exchange_strong(
                exp_tp, 3u, std::memory_order_acq_rel, std::memory_order_acquire)) {
            g_pending_carried_tp.catchee_actor_key = 0u;
            g_pending_carried_tp.player_actor_key = 0u;
            g_pending_carried_tp.state.store(0u, std::memory_order_release);
        }
        last_client_catchee_key_ = 0u;
        last_client_catchee_owner_key_ = 0u;
        prev_world_ready_for_carry_ = world_ready;
        return;
    }

    if (world_ready) {
        if (!prev_world_ready_for_carry_) {
            // Re-verify hook installation after any save reload or cross-region loading screen.
            last_srv_tf_hook_req_actor_key_ = 0u;
            last_srv_tf_hook_req_ms_ = 0u;
        }
        RawPlayerState ps{};
        if (seh_read_player_state(syms_, ps) && ps.ready) {
            cached_self_actor_key_ = ps.self_actor_key;
            cached_self_session_id_ = ps.self_session_id;

            // Install (or refresh after save reload) the server-side pre-teleport & sync hooks on server_player.
            const bool need_hook = (g_hooked_srv_tf_obj.load(std::memory_order_acquire) == nullptr) ||
                                   (g_hooked_srv_player_obj.load(std::memory_order_acquire) == nullptr) ||
                                   (last_srv_tf_hook_req_actor_key_ != ps.self_actor_key);
            if (need_hook && (last_srv_tf_hook_req_ms_ == 0u || (now_ms - last_srv_tf_hook_req_ms_) >= 3000u)) {
                NaxServerPinCommandData cmd{};
                cmd.op = kServerOpInstallCarryHook;
                if (seh_post_pin_task(syms_, ps.self_actor_key, ps.self_session_id, cmd)) {
                    last_srv_tf_hook_req_actor_key_ = ps.self_actor_key;
                    last_srv_tf_hook_req_ms_ = now_ms;
                }
            }

            // Client-side belt-and-suspenders tracker: only fires for the same player actor key when
            // the server slot 42 hook did NOT already capture/handle this catchee.
            const uint32_t cur_catchee = seh_read_client_catchee_key(ps.self_comps);
            if (cur_catchee != 0u) {
                last_client_catchee_key_ = cur_catchee;
                last_client_catchee_owner_key_ = ps.self_actor_key;
                last_client_catchee_seen_ms_ = now_ms;
                last_client_catchee_px_ = ps.px;
                last_client_catchee_py_ = ps.py;
                last_client_catchee_pz_ = ps.pz;
                // Clear server-handled marker so a subsequent teleport with this actor can still trigger cleanly.
                if (g_pending_carried_tp.state.load(std::memory_order_acquire) == 0u) {
                    g_last_server_captured_catchee_key.store(0u, std::memory_order_release);
                }
            } else if (last_client_catchee_key_ != 0u) {
                const bool same_owner = (last_client_catchee_owner_key_ == ps.self_actor_key);
                const bool already_handled_by_server =
                    (g_last_server_captured_catchee_key.load(std::memory_order_acquire) == last_client_catchee_key_);
                if (!same_owner || already_handled_by_server) {
                    // Save reload, character swap, or server slot 42 hook already handled this catchee.
                    last_client_catchee_key_ = 0u;
                    last_client_catchee_owner_key_ = 0u;
                } else {
                    const uint64_t age_ms = (now_ms >= last_client_catchee_seen_ms_) ? (now_ms - last_client_catchee_seen_ms_) : 0u;
                    const float dx = ps.px - last_client_catchee_px_;
                    const float dy = ps.py - last_client_catchee_py_;
                    const float dz = ps.pz - last_client_catchee_pz_;
                    const bool big_jump = (dx * dx + dy * dy + dz * dz) >= (25.0f * 25.0f);
                    const bool post_load = !prev_world_ready_for_carry_;
                    if ((post_load || big_jump) && age_ms <= 15000u &&
                        g_pending_carried_tp.state.load(std::memory_order_acquire) == 0u) {
                        NaxServerPinCommandData cmd{};
                        cmd.op = kServerOpTeleportCarriedActor;
                        cmd.old_pin_uid = static_cast<uint64_t>(last_client_catchee_key_);
                        if (seh_post_pin_task(syms_, ps.self_actor_key, ps.self_session_id, cmd)) {
                            last_carried_follow_dispatch_ms_ = now_ms;
                        }
                        last_client_catchee_key_ = 0u;
                        last_client_catchee_owner_key_ = 0u;
                    } else if (age_ms > 15000u || (prev_world_ready_for_carry_ && !big_jump && age_ms > 1000u)) {
                        // Player put the outlaw down normally while standing in place; do not teleport them later.
                        last_client_catchee_key_ = 0u;
                        last_client_catchee_owner_key_ = 0u;
                    }
                }
            }
        }
    }

    // Dispatch pending server-hook follow-up IMMEDIATELY (even during loading screen!) so the outlaw
    // moves into the new server sector before the old sector unloads.
    if (g_pending_carried_tp.state.load(std::memory_order_acquire) == 2u &&
        cached_self_actor_key_ != 0u && cached_self_session_id_ != 0u &&
        (last_carried_follow_dispatch_ms_ == 0u || (now_ms - last_carried_follow_dispatch_ms_) >= 100u)) {
        NaxServerPinCommandData cmd{};
        cmd.op = kServerOpTeleportCarriedActor;
        cmd.old_pin_uid = kInvalidPinUid;
        if (seh_post_pin_task(syms_, cached_self_actor_key_, cached_self_session_id_, cmd)) {
            last_carried_follow_dispatch_ms_ = now_ms;
        }
    }

    prev_world_ready_for_carry_ = world_ready;
}

bool QuestGameBridge::is_world_map_open() const noexcept {
    return g_world_map_is_open_atomic.load(std::memory_order_acquire);
}

void QuestGameBridge::request_world_map_center(float x, float y, float z) noexcept {
    if (!is_coord_nonzero(x, y, z) || syms_.fn_wm_focus_world_pos == 0) {
        return;
    }
    try {
        std::lock_guard<std::mutex> lk(g_wm_center_mutex);
        g_wm_center_pos[0] = x;
        g_wm_center_pos[1] = y;
        g_wm_center_pos[2] = z;
        g_wm_center_pending = true;
    } catch (...) {
    }
}

} // namespace nax::qh

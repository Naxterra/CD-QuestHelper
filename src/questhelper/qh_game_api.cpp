#include "qh_game_api.h"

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

// UIMapManager (UIGamePlayControlRootWorldMap / MiniMap) verified 189-slot vtable layout.
constexpr size_t kUiMapVtableSlotUpdate = 0x120 / sizeof(uintptr_t);     // 36 (WorldMap::update(float dt))
constexpr size_t kUiMapVtableSlotFindIcon = 0x568 / sizeof(uintptr_t);   // 173
constexpr size_t kUiMapVtableSlotAddIcon = 0x570 / sizeof(uintptr_t);    // 174
constexpr size_t kUiMapVtableSlotRemoveIcon = 0x578 / sizeof(uintptr_t); // 175
constexpr size_t kUiMapMinVtableSlots = 189;
constexpr size_t kMaxUiMapHooks = 8;
constexpr size_t kMaxTrackedTeleporterPads = 512;
constexpr size_t kMaxMirroredMinimapIcons = 256;
constexpr uint8_t kMapIconTypeLevelGimmick = 0x0Eu;
constexpr size_t kUiMapIconOffsetKey = 0xC8;
constexpr size_t kUiMapIconOffsetTex = 0xDE;
constexpr size_t kUiMapIconOffsetPos = 0xE0;
constexpr size_t kUiMapIconOffsetUid = 0x1B0;
constexpr size_t kWorldMapIconOffsetIsTeleportable = 0x2A6;
constexpr size_t kWorldMapIconOffsetIsLevelGimmick = 0x2A7;
constexpr size_t kWorldMapIconOffsetIsWorldMapVisible = 0x2A8; // Copied from UIMapTextureInfo+0x38 at 0x140FC944D
constexpr size_t kUiMapTexInfoOffsetWorldMapVisible = 0x38;
constexpr size_t kUiMapTexInfoOffsetMinScale = 0x74;
constexpr size_t kUiMapTexInfoOffsetMaxScale = 0x78;
constexpr float kMirroredIconWorldMapMinScale = 0.65f;
constexpr float kMirroredIconWorldMapMaxScale = 1.0f;
constexpr size_t kUiMapRootOffsetActorIconCount = 0x1BC;       // Live actor-icon node count in UIMapManager+0x1D0
constexpr size_t kUiMapRootOffsetActorIconNodes = 0x1D0;       // Live actor-icon node array in UIMapManager
constexpr size_t kWorldMapOffsetHoveredIcon = 0x5D0;
constexpr size_t kWorldMapOffsetCharTooltip = 0x5F0;
constexpr size_t kWorldMapOffsetIsOpen = 0xB39;
constexpr size_t kCharTooltipOffsetDirty = 0xC8;
constexpr size_t kCharTooltipOffsetNameId = 0xD0;
constexpr size_t kCharTooltipOffsetGimmickId = 0xD2;
constexpr size_t kCharTooltipOffsetTitleElem = 0xE0;
constexpr size_t kCharTooltipOffsetDescElem = 0xE8;
constexpr size_t kCharTooltipOffsetExtraFlag = 0x110;
constexpr uint8_t kWorldMapTooltipModeNone = 0u;
constexpr uint8_t kWorldMapTooltipModeChar = 4u;
constexpr uint8_t kTpDrawnStateUnknown = 0xFFu;
constexpr uint8_t kTpDrawnStatePending = 0xFEu;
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

struct UiMapAddParamList {
    uint32_t capacity = 0;
    uint32_t count = 0;
    void* data = nullptr;
};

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

using FnWorldMapPositionShowTooltip = void(__fastcall*)(void* world_map, void* tooltip_ctrl);
using FnWorldMapSetTooltipMode = void(__fastcall*)(void* world_map, uint8_t mode);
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

struct TpKnLookupRow {
    uint64_t lg_scene_key = 0; // (uint64_t(lg_idx) << 32) | scene_idx
    uint32_t lg_idx = 0;
    uint32_t scene_idx = 0;
    uint16_t kn_idx = 0xFFFFu;
    uint32_t req_level = 1;
    bool is_sky_island = false;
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
    uint64_t last_seen_ms = 0;
};
#pragma warning(pop)

struct HookedUiMapSlot {
    std::atomic<void*> obj{nullptr};
    std::atomic<bool> is_world_map{false};
    std::atomic<uintptr_t*> orig_vt{nullptr};
    std::atomic<uintptr_t*> our_vt{nullptr};
    std::atomic<FnUiMapUpdate> orig_update{nullptr};
    std::atomic<FnUiMapFindIcon> orig_find_icon{nullptr};
    std::atomic<FnUiMapAddIcon> orig_add_icon{nullptr};
    std::atomic<FnUiMapRemoveIcon> orig_remove_icon{nullptr};
    std::atomic<uint8_t> drawn_states[kMaxTrackedTeleporterPads]{};
};

HookedUiMapSlot g_ui_map_slots[kMaxUiMapHooks]{};
std::atomic<uint32_t> g_non_teleportable_icons_locked{0};
std::atomic<uint32_t> g_fast_travel_lock_fail_count{0};
std::unique_ptr<TpKnLookupTable> g_tp_kn_table_owner;
std::atomic<const TpKnLookupTable*> g_tp_kn_table_ptr{nullptr};
std::atomic<bool> g_reveal_teleporters_atomic{true};
std::atomic<bool> g_mirror_minimap_icons_atomic{true};
std::atomic<bool> g_ui_language_german_atomic{false};
std::atomic<bool> g_world_ready_atomic{false};
std::atomic<bool> g_mirror_sync_requested{false};
std::atomic<bool> g_mirror_disable_requested{false};
std::atomic<bool> g_tooltip_reset_requested{false};
std::atomic<bool> g_ui_map_hooks_active{false};
std::atomic<bool> g_ui_map_world_hook_active{false};
std::atomic<bool> g_logged_reveal_deferred{false};

struct PendingMirrorRemoval {
    uint16_t texture_id = 0xFFFFu;
    UiMapIconKey key{};
    uint32_t uid = 0u;
};

constexpr size_t kMaxPendingMirrorRemovals = 512;

std::mutex g_mirrored_icons_mutex;
std::vector<MirroredMinimapIcon> g_mirrored_icons;
std::vector<PendingMirrorRemoval> g_pending_wm_mirror_removals;
thread_local bool g_in_minimap_mirror_call = false;
// UI-update-thread-only tooltip & mirror reconciliation cache (accessed exclusively inside nax_qh_world_map_update_hook).
void* g_last_hovered_mirrored_icon = nullptr;
uint16_t g_last_hovered_mirrored_tex = 0xFFFFu;
UiMapIconKey g_last_hovered_mirrored_key{};
uint32_t g_last_hovered_mirrored_uid = 0u;
bool g_custom_tooltip_active = false;
bool g_world_map_was_open = false;
uint64_t g_last_tooltip_refresh_ms = 0;
uint64_t g_last_mirror_pos_sync_ms = 0;
uint64_t g_last_mirror_reconcile_ms = 0;

// Mission state values verified in ClientQuestManager tbl_68 (+0x34)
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
        out_loc_title = *reinterpret_cast<const uint8_t* const*>(qip + 0x48);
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

enum class TpLiveKnowledgeState : uint8_t {
    NotReady = 0,
    Missing = 1,
    Unlocked = 2,
};

TpLiveKnowledgeState seh_query_teleporter_unlocked_live(
    const ResolvedQuestSymbols& syms, uint16_t kn_idx, uint32_t req_level) noexcept {
    __try {
        if (!syms.g_game_client) return TpLiveKnowledgeState::NotReady;
        const auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) return TpLiveKnowledgeState::NotReady;
        const auto* actor_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x30);
        if (!actor_mgr) return TpLiveKnowledgeState::NotReady;
        const auto* self_player = *reinterpret_cast<const uint8_t* const*>(actor_mgr + 0x50);
        if (!self_player) return TpLiveKnowledgeState::NotReady;
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(self_player + 0x68);
        if (!comps) return TpLiveKnowledgeState::NotReady;
        const auto* kn_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x150);
        if (!kn_comp) return TpLiveKnowledgeState::NotReady;
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(kn_comp + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(kn_comp + 0x20);
        if (!arr || cnt == 0 || cnt > 65536u || kn_idx >= cnt) {
            return TpLiveKnowledgeState::NotReady;
        }
        const int32_t level = *reinterpret_cast<const int32_t*>(
            arr + static_cast<size_t>(kn_idx) * kKnowledgeStateEntryStride);
        const int32_t needed = static_cast<int32_t>(req_level > 0 ? req_level : 1u);
        return (level >= needed) ? TpLiveKnowledgeState::Unlocked : TpLiveKnowledgeState::Missing;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return TpLiveKnowledgeState::NotReady;
    }
}

HookedUiMapSlot* find_hooked_ui_map_slot(void* self) noexcept {
    if (!self) return nullptr;
    for (size_t i = 0; i < kMaxUiMapHooks; ++i) {
        if (g_ui_map_slots[i].obj.load(std::memory_order_acquire) == self) {
            return &g_ui_map_slots[i];
        }
    }
    return nullptr;
}

// Forward through the live .rdata vtable slot so sibling ASI mods that patch UIMapManager
// .rdata vtables either before or after QuestHelper (e.g. Glint Spotter, Crimson Route)
// always stay chained cleanly in both load orders and never leave stale pointers on unload.
template <typename FnT>
FnT resolve_live_ui_map_slot_fn(const HookedUiMapSlot* slot, size_t vtable_slot,
    FnT fallback_fn, const void* self_hook_fn) noexcept {
    if (!slot) return fallback_fn;
    const uintptr_t* orig_vt = slot->orig_vt.load(std::memory_order_acquire);
    if (orig_vt) {
        const uintptr_t live = *reinterpret_cast<const volatile uintptr_t*>(orig_vt + vtable_slot);
        if (live != 0 && live != reinterpret_cast<uintptr_t>(self_hook_fn)) {
            return reinterpret_cast<FnT>(live);
        }
    }
    return fallback_fn;
}

void __fastcall nax_qh_world_map_update_hook(void* self, float dt);
void __fastcall nax_qh_mini_map_update_hook(void* self, float dt);
void __fastcall nax_qh_ui_map_add_icon_hook(
    void* self, const uint16_t* texture_id, const UiMapIconKey* key, const uint32_t* uid,
    void* a5, void* a6, void* a7, const char* template_name, uint8_t a9, void* a10, uint8_t a11);
void __fastcall nax_qh_ui_map_remove_icon_hook(
    void* self, uint16_t texture_id, const UiMapIconKey* key, uint32_t uid);

bool find_tp_kn_row_lockfree(uint32_t lg_idx, uint32_t scene_idx, TpKnLookupRow& out_row, size_t& out_index) noexcept {
    const TpKnLookupTable* tbl = g_tp_kn_table_ptr.load(std::memory_order_acquire);
    if (!tbl || tbl->rows.empty()) {
        return false;
    }
    const uint64_t key = (static_cast<uint64_t>(lg_idx) << 32) | static_cast<uint64_t>(scene_idx);
    const auto& rows = tbl->rows;
    size_t lo = 0;
    size_t hi = rows.size();
    while (lo < hi) {
        const size_t mid = lo + ((hi - lo) >> 1);
        if (rows[mid].lg_scene_key < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < rows.size() && rows[lo].lg_scene_key == key) {
        out_row = rows[lo];
        out_index = lo;
        return true;
    }
    return false;
}

void reset_all_ui_map_drawn_states() noexcept {
    for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
        for (size_t i = 0; i < kMaxTrackedTeleporterPads; ++i) {
            g_ui_map_slots[s].drawn_states[i].store(kTpDrawnStateUnknown, std::memory_order_release);
        }
    }
}

struct PendingTpLock {
    uint16_t texture_id = 0xFFFFu;
    UiMapIconKey key{};
    uint32_t uid = 0;
    uint64_t queued_ms = 0;
};
constexpr size_t kMaxPendingTpLocks = 512;
constexpr uint64_t kPendingTpLockTimeoutMs = 10000;
std::mutex g_pending_tp_locks_mutex;
std::vector<PendingTpLock> g_pending_tp_locks;
std::atomic<uint32_t> g_async_tp_locks_succeeded{0};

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
        if (*min_scale == 0.0f) {
            *min_scale = kMirroredIconWorldMapMinScale;
        }
        if (*max_scale == 0.0f) {
            *max_scale = kMirroredIconWorldMapMaxScale;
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
        const uint32_t node_cnt = *reinterpret_cast<const uint32_t*>(mm + kUiMapRootOffsetActorIconCount);
        const auto* const* nodes = *reinterpret_cast<const uint8_t* const* const*>(mm + kUiMapRootOffsetActorIconNodes);
        if (!nodes || node_cnt == 0 || node_cnt > 256u) {
            return false;
        }
        for (uint32_t i = 0; i < node_cnt && out_count < max_out; ++i) {
            const uint8_t* node = nodes[i];
            if (!node) continue;
            const auto* const* icon_vec = *reinterpret_cast<const uint8_t* const* const*>(node + 0x08);
            const uint32_t icon_cnt = *reinterpret_cast<const uint32_t*>(node + 0x10);
            if (!icon_vec || icon_cnt == 0 || icon_cnt > 16u) continue;
            for (uint32_t j = 0; j < icon_cnt && out_count < max_out; ++j) {
                const uint8_t* icon = icon_vec[j];
                if (!icon) continue;
                const uint16_t tex_id = *reinterpret_cast<const uint16_t*>(icon + kUiMapIconOffsetTex);
                if (!is_mirrorable_minimap_texture(tex_id)) {
                    continue;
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
                if (!seh_resolve_minimap_icon_template_name(syms, tex_id, item.template_name, sizeof(item.template_name))) {
                    continue;
                }
                out_arr[out_count++] = item;
            }
        }
        return out_count > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

struct MirrorCallGuard {
    bool prev = false;
    MirrorCallGuard() noexcept : prev(g_in_minimap_mirror_call) { g_in_minimap_mirror_call = true; }
    ~MirrorCallGuard() noexcept { g_in_minimap_mirror_call = prev; }
};

struct LiveWorldMapHookRef {
    void* obj = nullptr;
    uintptr_t* our_vt = nullptr;
    FnUiMapFindIcon orig_find = nullptr;
    FnUiMapAddIcon orig_add = nullptr;
    FnUiMapRemoveIcon orig_rem = nullptr;
};

uintptr_t* seh_read_obj_vtable(void* obj) noexcept;
bool seh_enumerate_ui_map_roots(const ResolvedQuestSymbols& syms, void** out_roots, size_t max_roots, size_t& out_count) noexcept;

bool find_live_world_map_hook(LiveWorldMapHookRef& out) noexcept {
    out = LiveWorldMapHookRef{};
    // Always verify against currently registered live UIMapManager roots so a destroyed/tearing-down
    // WorldMap in a lower slot can never be dereferenced or shadow a recreated WorldMap.
    void* live_roots[kMaxUiMapHooks]{};
    size_t live_root_count = 0;
    if (!seh_enumerate_ui_map_roots(g_server_syms, live_roots, kMaxUiMapHooks, live_root_count) || live_root_count == 0) {
        return false;
    }
    for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
        if (!g_ui_map_slots[s].is_world_map.load(std::memory_order_acquire)) {
            continue;
        }
        void* obj = g_ui_map_slots[s].obj.load(std::memory_order_acquire);
        uintptr_t* our_vt = g_ui_map_slots[s].our_vt.load(std::memory_order_acquire);
        const FnUiMapFindIcon fn_find = g_ui_map_slots[s].orig_find_icon.load(std::memory_order_acquire);
        const FnUiMapAddIcon fn_add = resolve_live_ui_map_slot_fn(
            &g_ui_map_slots[s], kUiMapVtableSlotAddIcon,
            g_ui_map_slots[s].orig_add_icon.load(std::memory_order_acquire),
            reinterpret_cast<const void*>(&nax_qh_ui_map_add_icon_hook));
        const FnUiMapRemoveIcon fn_rem = resolve_live_ui_map_slot_fn(
            &g_ui_map_slots[s], kUiMapVtableSlotRemoveIcon,
            g_ui_map_slots[s].orig_remove_icon.load(std::memory_order_acquire),
            reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
        if (!obj || !our_vt || !fn_find || !fn_add || !fn_rem) {
            continue;
        }
        bool still_registered = false;
        for (size_t r = 0; r < live_root_count; ++r) {
            if (live_roots[r] == obj) {
                still_registered = true;
                break;
            }
        }
        if (!still_registered) {
            continue;
        }
        if (seh_read_obj_vtable(obj) != our_vt) {
            continue;
        }
        out.obj = obj;
        out.our_vt = our_vt;
        out.orig_find = fn_find;
        out.orig_add = fn_add;
        out.orig_rem = fn_rem;
        return true;
    }
    return false;
}

bool find_live_minimap_hook(void*& out_mm_obj) noexcept {
    out_mm_obj = nullptr;
    void* live_roots[kMaxUiMapHooks]{};
    size_t live_root_count = 0;
    if (!seh_enumerate_ui_map_roots(g_server_syms, live_roots, kMaxUiMapHooks, live_root_count) || live_root_count == 0) {
        return false;
    }
    for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
        if (g_ui_map_slots[s].is_world_map.load(std::memory_order_acquire)) {
            continue;
        }
        void* obj = g_ui_map_slots[s].obj.load(std::memory_order_acquire);
        uintptr_t* our_vt = g_ui_map_slots[s].our_vt.load(std::memory_order_acquire);
        if (!obj || !our_vt) {
            continue;
        }
        bool still_registered = false;
        for (size_t r = 0; r < live_root_count; ++r) {
            if (live_roots[r] == obj) {
                still_registered = true;
                break;
            }
        }
        if (!still_registered || seh_read_obj_vtable(obj) != our_vt) {
            continue;
        }
        out_mm_obj = obj;
        return true;
    }
    return false;
}

bool ui_map_keys_equal(const UiMapIconKey& a, const UiMapIconKey& b) noexcept {
    return a.lg_idx == b.lg_idx && a.scene_idx == b.scene_idx && a.type == b.type;
}

void seed_existing_minimap_icons_into_tracker(uint64_t now_ms) {
    void* mm_obj = nullptr;
    if (!find_live_minimap_hook(mm_obj)) {
        return;
    }
    std::vector<SeededMinimapIcon> seeded(64);
    size_t seeded_count = 0;
    if (!seh_seed_live_minimap_actor_icons(g_server_syms, mm_obj, seeded.data(), seeded.size(), seeded_count) ||
        seeded_count == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
    for (size_t i = 0; i < seeded_count; ++i) {
        const auto& s = seeded[i];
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
}

bool seh_copy_add_icon_args(
    void* a5,
    void* a6,
    void* a7,
    const char* template_name,
    float& out_scale,
    float out_pos[3],
    float out_extra[4],
    char out_tpl[128]) noexcept {
    out_scale = 0.0f;
    out_pos[0] = out_pos[1] = out_pos[2] = 0.0f;
    out_extra[0] = out_extra[1] = out_extra[2] = out_extra[3] = 0.0f;
    out_tpl[0] = '\0';
    if (!template_name) {
        return false;
    }
    __try {
        if (a5) {
            out_scale = *reinterpret_cast<const float*>(a5);
        }
        if (a6) {
            const auto* fp = reinterpret_cast<const float*>(a6);
            out_pos[0] = fp[0];
            out_pos[1] = fp[1];
            out_pos[2] = fp[2];
        }
        if (a7) {
            const auto* ep = reinterpret_cast<const float*>(a7);
            out_extra[0] = ep[0];
            out_extra[1] = ep[1];
            out_extra[2] = ep[2];
        }
        size_t n = 0;
        while (n + 1 < 128 && template_name[n] != '\0') {
            out_tpl[n] = template_name[n];
            ++n;
        }
        out_tpl[n] = '\0';
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_tpl[0] = '\0';
        return false;
    }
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
    void* a10,
    uint8_t a11,
    bool& out_used_fallback) noexcept {
    out_used_fallback = false;
    if (native_template_name && native_template_name[0] != '\0') {
        if (seh_call_add_map_icon(
                add_fn, wm_obj, tex_id, key, uid_val, a5, a6, a7, native_template_name, a9, a10, a11) &&
            seh_verify_and_enable_mirrored_world_map_icon(find_fn, wm_obj, tex_id, key, uid_val)) {
            return true;
        }
    }
    const char* fallback_tpl = world_map_fallback_template_for_minimap_texture(tex_id);
    if (fallback_tpl && fallback_tpl[0] != '\0' &&
        (!native_template_name || std::strcmp(native_template_name, fallback_tpl) != 0)) {
        if (seh_call_add_map_icon(
                add_fn, wm_obj, tex_id, key, uid_val, a5, a6, a7, fallback_tpl, a9, a10, a11) &&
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
    uint16_t& out_tex_id, UiMapIconKey& out_key, uint32_t& out_uid, float out_pos[3]) noexcept {
    out_is_open = false;
    out_hovered = nullptr;
    out_tex_id = 0xFFFFu;
    out_key = UiMapIconKey{};
    out_uid = 0u;
    out_pos[0] = out_pos[1] = out_pos[2] = 0.0f;
    if (!world_map) {
        return false;
    }
    __try {
        const auto* wm = reinterpret_cast<const uint8_t*>(world_map);
        out_is_open = (wm[kWorldMapOffsetIsOpen] != 0u);
        if (!out_is_open) {
            return true;
        }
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
        out_pos[0] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x00);
        out_pos[1] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x04);
        out_pos[2] = *reinterpret_cast<const float*>(icon + kUiMapIconOffsetPos + 0x08);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_is_open = false;
        out_hovered = nullptr;
        return false;
    }
}

bool seh_show_world_map_custom_tooltip(const ResolvedQuestSymbols& syms, void* world_map,
    const char* title_utf8, const char* desc_utf8) noexcept {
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

        UiRichTextParserCfg parser_cfg{};
        auto fn_set_text = reinterpret_cast<FnUiSetRichText>(syms.fn_ui_set_rich_text);
        fn_set_text(&parser_cfg, title_utf8, title_elem, 0u, 0u, 0u, 0.0f);
        fn_set_text(&parser_cfg, desc_utf8, desc_elem, 0u, 0u, 0u, 0.0f);

        void* desc_style = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(desc_elem) + 0x20);
        if (desc_style) {
            auto fn_remove_cls = reinterpret_cast<FnUiRemoveClass>(syms.fn_ui_remove_class);
            fn_remove_cls(desc_style, syms.g_ui_hide_class_hash);
        }

        auto fn_pos_show = reinterpret_cast<FnWorldMapPositionShowTooltip>(syms.fn_wm_position_show_tooltip);
        auto fn_set_mode = reinterpret_cast<FnWorldMapSetTooltipMode>(syms.fn_wm_set_tooltip_mode);
        fn_pos_show(world_map, tt);
        fn_set_mode(world_map, kWorldMapTooltipModeChar);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void seh_hide_world_map_custom_tooltip(const ResolvedQuestSymbols& syms, void* world_map) noexcept {
    if (!world_map || !syms.fn_wm_set_tooltip_mode || !has_valid_engine_tls()) {
        return;
    }
    __try {
        auto fn_set_mode = reinterpret_cast<FnWorldMapSetTooltipMode>(syms.fn_wm_set_tooltip_mode);
        fn_set_mode(world_map, kWorldMapTooltipModeNone);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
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
    bool german,
    std::string& out_title,
    std::string& out_desc);

void clear_ui_tooltip_cache_on_ui_thread() noexcept {
    g_last_hovered_mirrored_icon = nullptr;
    g_last_hovered_mirrored_tex = 0xFFFFu;
    g_last_hovered_mirrored_key = UiMapIconKey{};
    g_last_hovered_mirrored_uid = 0u;
    g_custom_tooltip_active = false;
}

void __fastcall nax_qh_mini_map_update_hook(void* self, float dt) {
    HookedUiMapSlot* slot = find_hooked_ui_map_slot(self);
    if (!slot) {
        return;
    }
    const FnUiMapUpdate orig_upd = resolve_live_ui_map_slot_fn(
        slot, kUiMapVtableSlotUpdate,
        slot->orig_update.load(std::memory_order_acquire),
        reinterpret_cast<const void*>(&nax_qh_mini_map_update_hook));
    if (orig_upd) {
        orig_upd(self, dt);
    }
}

void __fastcall nax_qh_world_map_update_hook(void* self, float dt) {
    HookedUiMapSlot* slot = find_hooked_ui_map_slot(self);
    if (!slot) {
        return;
    }
    const FnUiMapUpdate orig_upd = resolve_live_ui_map_slot_fn(
        slot, kUiMapVtableSlotUpdate,
        slot->orig_update.load(std::memory_order_acquire),
        reinterpret_cast<const void*>(&nax_qh_world_map_update_hook));
    if (!orig_upd) {
        return;
    }

    // Lock any asynchronously created unenabled Abyss Nexus WorldMap icons BEFORE orig_upd
    // processes hover or click input on this frame. Never hold g_pending_tp_locks_mutex across engine calls.
    if (!g_server_shutdown.load(std::memory_order_acquire) &&
        g_world_ready_atomic.load(std::memory_order_acquire)) {
        std::vector<PendingTpLock> pending_locks;
        {
            std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
            if (!g_pending_tp_locks.empty()) {
                pending_locks.swap(g_pending_tp_locks);
            }
        }
        if (!pending_locks.empty()) {
            const FnUiMapFindIcon orig_find = slot->orig_find_icon.load(std::memory_order_acquire);
            const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
                slot, kUiMapVtableSlotRemoveIcon,
                slot->orig_remove_icon.load(std::memory_order_acquire),
                reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
            const uint64_t now_ms = GetTickCount64();
            std::vector<PendingTpLock> still_pending;
            for (const auto& item : pending_locks) {
                ClearTeleportableDiag diag{};
                if (orig_find &&
                    seh_clear_world_map_icon_teleportable(orig_find, self, item.texture_id, &item.key, item.uid, &diag)) {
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
                    if (orig_rem) {
                        orig_rem(self, item.texture_id, &item.key, item.uid);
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
                std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
                for (const auto& it : still_pending) {
                    if (g_pending_tp_locks.size() < kMaxPendingTpLocks) {
                        g_pending_tp_locks.push_back(it);
                    }
                }
            }
        }
    }

    orig_upd(self, dt);

    if (g_server_shutdown.load(std::memory_order_acquire)) {
        return;
    }

    if (g_tooltip_reset_requested.exchange(false, std::memory_order_acq_rel)) {
        const bool was_active = g_custom_tooltip_active;
        clear_ui_tooltip_cache_on_ui_thread();
        if (was_active) {
            seh_hide_world_map_custom_tooltip(g_server_syms, self);
        }
    }

    // Drain queued World Map mirror removals exclusively on the UI thread while the world is ready,
    // so wm_root icon containers are never mutated from the simulation thread or mid-teleport teardown.
    if (g_world_ready_atomic.load(std::memory_order_acquire)) {
        std::vector<PendingMirrorRemoval> pending_removals;
        {
            std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
            if (!g_pending_wm_mirror_removals.empty()) {
                pending_removals.swap(g_pending_wm_mirror_removals);
            }
        }
        if (!pending_removals.empty()) {
            const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
                slot, kUiMapVtableSlotRemoveIcon,
                slot->orig_remove_icon.load(std::memory_order_acquire),
                reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
            if (orig_rem) {
                MirrorCallGuard mguard;
                for (const auto& rem : pending_removals) {
                    seh_call_remove_map_icon_ex(orig_rem, self, rem.texture_id, &rem.key, rem.uid);
                }
            }
        }
    }

    // Handle live disable cleanup on the UI thread (even while the World Map is closed)
    // so wm_root icon containers are never mutated concurrently from the simulation thread.
    if (g_world_ready_atomic.load(std::memory_order_acquire) &&
        g_mirror_disable_requested.exchange(false, std::memory_order_acq_rel) &&
        !g_mirror_minimap_icons_atomic.load(std::memory_order_acquire)) {
        const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
            slot, kUiMapVtableSlotRemoveIcon,
            slot->orig_remove_icon.load(std::memory_order_acquire),
            reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
        std::vector<MirroredMinimapIcon> to_remove;
        {
            std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
            to_remove = g_mirrored_icons;
            for (auto& cur : g_mirrored_icons) {
                cur.mirrored_on_wm = false;
            }
        }
        if (orig_rem && !to_remove.empty()) {
            uint32_t removed_count = 0;
            MirrorCallGuard mguard;
            for (const auto& e : to_remove) {
                if (e.mirrored_on_wm &&
                    seh_call_remove_map_icon_ex(orig_rem, self, e.texture_id, &e.key, e.uid)) {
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

    bool is_open = false;
    void* hovered = nullptr;
    uint16_t hov_tex = 0xFFFFu;
    UiMapIconKey hov_key{};
    uint32_t hov_uid = 0u;
    float hov_pos[3] = {};
    if (!seh_read_world_map_hover_state(self, is_open, hovered, hov_tex, hov_key, hov_uid, hov_pos) || !is_open) {
        g_world_map_was_open = false;
        clear_ui_tooltip_cache_on_ui_thread();
        return;
    }
    const bool just_opened = !g_world_map_was_open;
    g_world_map_was_open = true;

    const bool mirror_enabled = g_mirror_minimap_icons_atomic.load(std::memory_order_acquire);
    if (!mirror_enabled) {
        if (g_custom_tooltip_active) {
            clear_ui_tooltip_cache_on_ui_thread();
            seh_hide_world_map_custom_tooltip(g_server_syms, self);
        }
        return;
    }

    const uint64_t now_ms = GetTickCount64();

    // Reconcile mirrored Minimap icons directly on the UI thread when the World Map opens,
    // after post-load world readiness settles, or periodically while open. This seeds any icons
    // that were already on the Minimap before hooking and ensures WorldMapIcon+0x2A8 is enabled.
    const bool sync_requested = g_mirror_sync_requested.exchange(false, std::memory_order_acq_rel);
    if (g_world_ready_atomic.load(std::memory_order_acquire) &&
        (just_opened || sync_requested ||
         (now_ms >= g_last_mirror_reconcile_ms && (now_ms - g_last_mirror_reconcile_ms) >= 500u))) {
        g_last_mirror_reconcile_ms = now_ms;
        seed_existing_minimap_icons_into_tracker(now_ms);
        const FnUiMapFindIcon orig_find = slot->orig_find_icon.load(std::memory_order_acquire);
        const FnUiMapAddIcon orig_add = resolve_live_ui_map_slot_fn(
            slot, kUiMapVtableSlotAddIcon,
            slot->orig_add_icon.load(std::memory_order_acquire),
            reinterpret_cast<const void*>(&nax_qh_ui_map_add_icon_hook));
        const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
            slot, kUiMapVtableSlotRemoveIcon,
            slot->orig_remove_icon.load(std::memory_order_acquire),
            reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
        if (orig_find && orig_add) {
            std::vector<MirroredMinimapIcon> snapshot;
            {
                std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
                snapshot = g_mirrored_icons;
            }
            if (!snapshot.empty()) {
                UiMapAddParamList empty_params{};
                MirrorCallGuard mguard;
                uint32_t added_this_pass = 0;
                uint32_t fallback_this_pass = 0;
                for (auto& e : snapshot) {
                    if (!g_world_ready_atomic.load(std::memory_order_acquire) ||
                        !g_mirror_minimap_icons_atomic.load(std::memory_order_acquire)) {
                        break;
                    }
                    bool verified = false;
                    bool added_now = false;
                    bool used_fallback = false;
                    if (!e.mirrored_on_wm) {
                        // Never hijack ownership of an engine-placed World Map icon that already exists.
                        // For puzzle/power gimmicks (+0x38=0, +0x3E=0xFFFF, e.g. GimmickKuKuBattery 0x0149),
                        // still enable WorldMapIcon+0x2A8 so the engine's icon renders visibly on the World Map.
                        if (seh_call_find_map_icon(orig_find, self, e.texture_id, &e.key, e.uid) != nullptr) {
                            if (is_puzzle_gimmick_minimap_texture(e.texture_id)) {
                                seh_verify_and_enable_mirrored_world_map_icon(
                                    orig_find, self, e.texture_id, &e.key, e.uid);
                            }
                            continue;
                        }
                        verified = try_add_mirrored_world_map_icon_with_fallback(
                            orig_find, orig_add, self, e.texture_id, &e.key, e.uid,
                            &e.scale_arg5, e.pos, e.extra_arg7, e.template_name.c_str(),
                            e.flag9, &empty_params, e.flag11, used_fallback);
                        added_now = verified;
                    } else {
                        verified = seh_verify_and_enable_mirrored_world_map_icon(
                            orig_find, self, e.texture_id, &e.key, e.uid);
                        if (!verified) {
                            verified = try_add_mirrored_world_map_icon_with_fallback(
                                orig_find, orig_add, self, e.texture_id, &e.key, e.uid,
                                &e.scale_arg5, e.pos, e.extra_arg7, e.template_name.c_str(),
                                e.flag9, &empty_params, e.flag11, used_fallback);
                            added_now = verified;
                        }
                    }
                    if (added_now || verified != e.mirrored_on_wm) {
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
                        if (need_rollback && orig_rem) {
                            seh_call_remove_map_icon_ex(orig_rem, self, e.texture_id, &e.key, e.uid);
                        }
                    }
                }
                if (added_this_pass > 0) {
                    nax::Logger::instance().info(
                        "Mirrored %u Minimap icon(s) onto World Map on UI thread (fallbackTemplate=%u).",
                        added_this_pass,
                        fallback_this_pass);
                }
            }
        }
    }

    // Periodically synchronize live world positions of mirrored actor icons in a single O(N) pass.
    if (now_ms >= g_last_mirror_pos_sync_ms && (now_ms - g_last_mirror_pos_sync_ms) >= 250u) {
        g_last_mirror_pos_sync_ms = now_ms;
        const FnUiMapFindIcon orig_find = slot->orig_find_icon.load(std::memory_order_acquire);
        if (orig_find) {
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
                            orig_find, self, item.tex_id, &item.key, item.uid, item.x, item.y, item.z);
                    }
                }
            }
        }
    }

    if (!hovered) {
        if (g_custom_tooltip_active) {
            clear_ui_tooltip_cache_on_ui_thread();
            seh_hide_world_map_custom_tooltip(g_server_syms, self);
        }
        return;
    }

    bool is_mirrored_hover = false;
    uint32_t matched_uid = 0u;
    if (is_mirrorable_minimap_texture(hov_tex)) {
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
        // Puzzle gimmicks (+0x38=0, +0x3E=0xFFFF) have no native World Map tooltip even when engine-placed.
        if (!is_mirrored_hover && is_puzzle_gimmick_minimap_texture(hov_tex)) {
            is_mirrored_hover = true;
            matched_uid = hov_uid;
        }
    }

    if (!is_mirrored_hover) {
        // Player hovered a native World Map icon; let Crimson Desert's native tooltip own it.
        clear_ui_tooltip_cache_on_ui_thread();
        return;
    }

    const bool same_hovered_icon =
        (hovered == g_last_hovered_mirrored_icon) &&
        (hov_tex == g_last_hovered_mirrored_tex) &&
        ui_map_keys_equal(hov_key, g_last_hovered_mirrored_key) &&
        (hov_uid == g_last_hovered_mirrored_uid);

    if (!same_hovered_icon ||
        (now_ms >= g_last_tooltip_refresh_ms && (now_ms - g_last_tooltip_refresh_ms) >= 250u)) {
        const bool german = g_ui_language_german_atomic.load(std::memory_order_acquire);
        std::string title;
        std::string desc;
        resolve_mirrored_icon_tooltip(
            g_server_syms, hov_tex, matched_uid, hov_key.lg_idx,
            hov_pos[0], hov_pos[1], hov_pos[2], german, title, desc);
        if (seh_show_world_map_custom_tooltip(g_server_syms, self, title.c_str(), desc.c_str())) {
            g_last_hovered_mirrored_icon = hovered;
            g_last_hovered_mirrored_tex = hov_tex;
            g_last_hovered_mirrored_key = hov_key;
            g_last_hovered_mirrored_uid = hov_uid;
            g_custom_tooltip_active = true;
            g_last_tooltip_refresh_ms = now_ms;
        }
    }
}

void __fastcall nax_qh_ui_map_add_icon_hook(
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
    uint8_t a11) {

    HookedUiMapSlot* slot = find_hooked_ui_map_slot(self);
    if (!slot) {
        return;
    }
    const FnUiMapFindIcon orig_find = slot->orig_find_icon.load(std::memory_order_acquire);
    const FnUiMapAddIcon orig_add = resolve_live_ui_map_slot_fn(
        slot, kUiMapVtableSlotAddIcon,
        slot->orig_add_icon.load(std::memory_order_acquire),
        reinterpret_cast<const void*>(&nax_qh_ui_map_add_icon_hook));
    const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
        slot, kUiMapVtableSlotRemoveIcon,
        slot->orig_remove_icon.load(std::memory_order_acquire),
        reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
    if (!orig_add) {
        return;
    }

    uint16_t effective_tex = 0xFFFFu;
    const uint16_t* forward_tex_ptr = texture_id;
    const char* forward_template_name = template_name;
    char resolved_tp_tpl_buf[128] = {};
    bool has_post_drawn_state = false;
    bool lock_fast_travel = false;
    size_t post_row_idx = 0;
    uint8_t post_drawn_state = kTpDrawnStateUnknown;
    const uint32_t uid_val = uid ? *uid : 0u;

    if (!g_server_shutdown.load(std::memory_order_acquire) &&
        texture_id != nullptr && key != nullptr &&
        key->type == kMapIconTypeLevelGimmick) {
        const uint16_t orig_tex = *texture_id;
        if (orig_tex == kTexAbyssRuinsEnabled || orig_tex == kTexAbyssRuinsSkyEnabled) {
            TpKnLookupRow row{};
            size_t row_idx = 0;
            if (find_tp_kn_row_lockfree(key->lg_idx, key->scene_idx, row, row_idx)) {
                const TpLiveKnowledgeState kn_state =
                    seh_query_teleporter_unlocked_live(g_server_syms, row.kn_idx, row.req_level);
                if (kn_state != TpLiveKnowledgeState::NotReady) {
                    const bool is_unlocked = (kn_state == TpLiveKnowledgeState::Unlocked);
                    const bool reveal_missing = g_reveal_teleporters_atomic.load(std::memory_order_acquire);
                    const TeleporterMapIconDecision dec =
                        decide_teleporter_map_icon(orig_tex, is_unlocked, reveal_missing);
                    if (dec.remove_opposite_texture_id != 0xFFFFu && orig_rem) {
                        orig_rem(self, dec.remove_opposite_texture_id, key, uid_val);
                    }
                    if (!dec.should_show) {
                        if (row_idx < kMaxTrackedTeleporterPads) {
                            slot->drawn_states[row_idx].store(kTpDrawnStateHidden, std::memory_order_release);
                        }
                        return;
                    }
                    effective_tex = dec.target_texture_id;
                    forward_tex_ptr = &effective_tex;
                    if (dec.target_template_name != nullptr) {
                        if (seh_resolve_minimap_icon_template_name(
                                g_server_syms, effective_tex, resolved_tp_tpl_buf, sizeof(resolved_tp_tpl_buf))) {
                            forward_template_name = resolved_tp_tpl_buf;
                        } else {
                            forward_template_name = dec.target_template_name;
                        }
                    }
                    lock_fast_travel = !dec.allow_fast_travel;
                    if (row_idx < kMaxTrackedTeleporterPads) {
                        has_post_drawn_state = true;
                        post_row_idx = row_idx;
                        post_drawn_state = is_unlocked ? kTpDrawnStateEnabled : kTpDrawnStateDisabled;
                    }
                } else if (row_idx < kMaxTrackedTeleporterPads) {
                    has_post_drawn_state = true;
                    post_row_idx = row_idx;
                    post_drawn_state = kTpDrawnStateUnknown;
                }
            }
        }
    }

    orig_add(self, forward_tex_ptr, key, uid, a5, a6, a7, forward_template_name, a9, a10, a11);

    // Gimmick_Knowledge_Boardpaper (0x015E) has wm_vis=1 but +0x3E=0xFFFF (missing from "WorldmapIcon"),
    // so native WorldMap::addIcon silently drops it. Queue it into g_mirrored_icons so nax_qh_world_map_update_hook
    // inserts it on the UI thread after post-load settle, with scale bounds, hover tooltips, and disable cleanup.
    if (!g_server_shutdown.load(std::memory_order_acquire) &&
        !g_in_minimap_mirror_call &&
        slot->is_world_map.load(std::memory_order_acquire) &&
        forward_tex_ptr != nullptr && *forward_tex_ptr == kTexKnowledgeBoardpaper &&
        key != nullptr && orig_find != nullptr) {
        if (seh_call_find_map_icon(orig_find, self, kTexKnowledgeBoardpaper, key, uid_val) == nullptr) {
            float arg5_val = 0.0f;
            float pos_val[3] = {};
            float arg7_val[4] = {};
            char tpl_buf[128] = {};
            if (seh_copy_add_icon_args(a5, a6, a7, forward_template_name, arg5_val, pos_val, arg7_val, tpl_buf)) {
                const uint64_t now_ms = GetTickCount64();
                bool already_mirrored = false;
                {
                    std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
                    MirroredMinimapIcon* found = nullptr;
                    for (auto& e : g_mirrored_icons) {
                        if (e.texture_id == kTexKnowledgeBoardpaper && ui_map_keys_equal(e.key, *key) && e.uid == uid_val) {
                            found = &e;
                            break;
                        }
                    }
                    if (found) {
                        found->scale_arg5 = arg5_val;
                        found->pos[0] = pos_val[0];
                        found->pos[1] = pos_val[1];
                        found->pos[2] = pos_val[2];
                        found->extra_arg7[0] = arg7_val[0];
                        found->extra_arg7[1] = arg7_val[1];
                        found->extra_arg7[2] = arg7_val[2];
                        found->extra_arg7[3] = arg7_val[3];
                        found->flag9 = a9;
                        found->flag11 = a11;
                        found->template_name = tpl_buf;
                        found->last_seen_ms = now_ms;
                        already_mirrored = found->mirrored_on_wm;
                    } else {
                        if (g_mirrored_icons.size() >= kMaxMirroredMinimapIcons) {
                            size_t oldest_idx = 0;
                            for (size_t i = 1; i < g_mirrored_icons.size(); ++i) {
                                if (g_mirrored_icons[i].last_seen_ms < g_mirrored_icons[oldest_idx].last_seen_ms) {
                                    oldest_idx = i;
                                }
                            }
                            if (g_mirrored_icons[oldest_idx].mirrored_on_wm &&
                                g_pending_wm_mirror_removals.size() < kMaxPendingMirrorRemovals) {
                                const auto& ev = g_mirrored_icons[oldest_idx];
                                g_pending_wm_mirror_removals.push_back(PendingMirrorRemoval{ev.texture_id, ev.key, ev.uid});
                            }
                            g_mirrored_icons.erase(g_mirrored_icons.begin() + static_cast<ptrdiff_t>(oldest_idx));
                        }
                        MirroredMinimapIcon rec{};
                        rec.texture_id = kTexKnowledgeBoardpaper;
                        rec.key = *key;
                        rec.uid = uid_val;
                        rec.scale_arg5 = arg5_val;
                        rec.pos[0] = pos_val[0];
                        rec.pos[1] = pos_val[1];
                        rec.pos[2] = pos_val[2];
                        rec.extra_arg7[0] = arg7_val[0];
                        rec.extra_arg7[1] = arg7_val[1];
                        rec.extra_arg7[2] = arg7_val[2];
                        rec.extra_arg7[3] = arg7_val[3];
                        rec.flag9 = a9;
                        rec.flag11 = a11;
                        rec.template_name = tpl_buf;
                        rec.mirrored_on_wm = false;
                        rec.last_seen_ms = now_ms;
                        g_mirrored_icons.push_back(std::move(rec));
                    }
                }
                if (!already_mirrored &&
                    g_world_ready_atomic.load(std::memory_order_acquire) &&
                    g_mirror_minimap_icons_atomic.load(std::memory_order_acquire)) {
                    g_mirror_sync_requested.store(true, std::memory_order_release);
                }
            }
        } else {
            seh_ensure_mirrored_texture_world_map_scale_bounds(g_server_syms, kTexKnowledgeBoardpaper);
        }
    }

    // For unenabled Abyss Nexus pads on the World Map, explicitly clear WorldMapIcon+0x2A6
    // (isTeleportable = 0) so players can see and track missing pads without fast-traveling to them.
    // If the disabled template name fails lookup in "WorldmapIcon" (find_null, as in v1.0.0.3999 where
    // UIMapTextureInfo+0x3A became "MapIcon_Abyss_Ruins(Disabled)"), retry orig_add with the caller's
    // native template_name ("MapIcon_Abyss_Ruins") while keeping effective_tex (0x0103/0x0104) and
    // immediately locking WorldMapIcon+0x2A6 = 0. Fail closed if clearing still fails.
    if (lock_fast_travel && slot->is_world_map.load(std::memory_order_acquire)) {
        ClearTeleportableDiag diag{};
        bool locked = orig_find != nullptr &&
                      seh_clear_world_map_icon_teleportable(orig_find, self, effective_tex, key, uid_val, &diag);
        if (!locked &&
            orig_find != nullptr &&
            std::strcmp(diag.reason, "find_null") == 0 &&
            template_name != nullptr &&
            forward_template_name != template_name) {
            orig_add(self, forward_tex_ptr, key, uid, a5, a6, a7, template_name, a9, a10, a11);
            diag = ClearTeleportableDiag{};
            locked = seh_clear_world_map_icon_teleportable(orig_find, self, effective_tex, key, uid_val, &diag);
            if (locked) {
                static std::atomic<bool> s_logged_tpl_fallback{false};
                if (!s_logged_tpl_fallback.exchange(true, std::memory_order_relaxed)) {
                    nax::Logger::instance().info(
                        "Unenabled WorldMap Abyss Nexus icons fell back to native template '%s' (tex=0x%04X, isTeleportable=0 locked).",
                        template_name,
                        static_cast<unsigned>(effective_tex));
                }
            }
        }
        if (locked) {
            g_non_teleportable_icons_locked.fetch_add(1u, std::memory_order_relaxed);
        } else if (std::strcmp(diag.reason, "find_null") == 0 && key != nullptr) {
            // WorldMap::addIcon may enqueue icon creation asynchronously (0x1013A50);
            // defer the isTeleportable=0 lock to the UI-thread WorldMap::update hook (which still fails closed).
            std::lock_guard<std::mutex> lock(g_pending_tp_locks_mutex);
            if (g_pending_tp_locks.size() < kMaxPendingTpLocks) {
                g_pending_tp_locks.push_back(PendingTpLock{effective_tex, *key, uid_val, GetTickCount64()});
            }
        } else {
            if (orig_rem && key != nullptr) {
                orig_rem(self, effective_tex, key, uid_val);
            }
            if (has_post_drawn_state) {
                post_drawn_state = kTpDrawnStateHidden;
            }
            const uint32_t fails = g_fast_travel_lock_fail_count.fetch_add(1u, std::memory_order_relaxed) + 1u;
            if (fails <= 3u || (fails & 63u) == 0u) {
                nax::Logger::instance().warn(
                    "Failed closed on unenabled WorldMap Abyss Nexus icon (lg=%u scene=%u tex=0x%04X fails=%u reason=%s obs_lg=%u obs_sc=%u obs_ty=%u obs_tx=0x%04X is_lg=%u is_tp=%u): removed to prevent fast travel.",
                    key ? key->lg_idx : 0u,
                    key ? key->scene_idx : 0u,
                    static_cast<unsigned>(effective_tex),
                    fails,
                    diag.reason,
                    diag.lg,
                    diag.sc,
                    static_cast<unsigned>(diag.ty),
                    static_cast<unsigned>(diag.tx),
                    static_cast<unsigned>(diag.is_lg),
                    static_cast<unsigned>(diag.is_tp));
                if (fails == 1u) {
                    nax::Logger::instance().info(
                        "Unenabled Abyss Nexus addIcon tpl='%s' orig_tpl='%s' uid=%u",
                        forward_template_name ? forward_template_name : "<null>",
                        template_name ? template_name : "<null>",
                        uid_val);
                }
            }
        }
    }

    // Record final drawn state AFTER orig_add returns so any internal virtual removeIcon() inside
    // orig_add cannot clobber the state back to kTpDrawnStateHidden.
    if (has_post_drawn_state) {
        slot->drawn_states[post_row_idx].store(post_drawn_state, std::memory_order_release);
    }

    // Mirror eligible Minimap-only icons (drops, lootable corpses, NPC interactions, Abyss chests)
    // onto the World Map so players can inspect them on the main map with hover tooltips.
    if (!slot->is_world_map.load(std::memory_order_acquire) &&
        !g_server_shutdown.load(std::memory_order_acquire) &&
        !g_in_minimap_mirror_call &&
        texture_id != nullptr && key != nullptr &&
        is_mirrorable_minimap_texture(*texture_id)) {
        const uint16_t m_tex = *texture_id;
        float arg5_val = 0.0f;
        float pos_val[3] = {};
        float arg7_val[4] = {};
        char tpl_buf[128] = {};
        if (seh_copy_add_icon_args(a5, a6, a7, template_name, arg5_val, pos_val, arg7_val, tpl_buf)) {
            const uint64_t now_ms = GetTickCount64();
            bool already_mirrored = false;
            {
                std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
                MirroredMinimapIcon* found = nullptr;
                for (auto& e : g_mirrored_icons) {
                    if (e.texture_id == m_tex && ui_map_keys_equal(e.key, *key) && e.uid == uid_val) {
                        found = &e;
                        break;
                    }
                }
                if (found) {
                    found->scale_arg5 = arg5_val;
                    found->pos[0] = pos_val[0];
                    found->pos[1] = pos_val[1];
                    found->pos[2] = pos_val[2];
                    found->extra_arg7[0] = arg7_val[0];
                    found->extra_arg7[1] = arg7_val[1];
                    found->extra_arg7[2] = arg7_val[2];
                    found->extra_arg7[3] = arg7_val[3];
                    found->flag9 = a9;
                    found->flag11 = a11;
                    found->template_name = tpl_buf;
                    found->last_seen_ms = now_ms;
                    already_mirrored = found->mirrored_on_wm;
                } else {
                    if (g_mirrored_icons.size() >= kMaxMirroredMinimapIcons) {
                        size_t oldest_idx = 0;
                        for (size_t i = 1; i < g_mirrored_icons.size(); ++i) {
                            if (g_mirrored_icons[i].last_seen_ms < g_mirrored_icons[oldest_idx].last_seen_ms) {
                                oldest_idx = i;
                            }
                        }
                        if (g_mirrored_icons[oldest_idx].mirrored_on_wm &&
                            g_pending_wm_mirror_removals.size() < kMaxPendingMirrorRemovals) {
                            const auto& ev = g_mirrored_icons[oldest_idx];
                            g_pending_wm_mirror_removals.push_back(PendingMirrorRemoval{ev.texture_id, ev.key, ev.uid});
                        }
                        g_mirrored_icons.erase(g_mirrored_icons.begin() + static_cast<ptrdiff_t>(oldest_idx));
                    }
                    MirroredMinimapIcon rec{};
                    rec.texture_id = m_tex;
                    rec.key = *key;
                    rec.uid = uid_val;
                    rec.scale_arg5 = arg5_val;
                    rec.pos[0] = pos_val[0];
                    rec.pos[1] = pos_val[1];
                    rec.pos[2] = pos_val[2];
                    rec.extra_arg7[0] = arg7_val[0];
                    rec.extra_arg7[1] = arg7_val[1];
                    rec.extra_arg7[2] = arg7_val[2];
                    rec.extra_arg7[3] = arg7_val[3];
                    rec.flag9 = a9;
                    rec.flag11 = a11;
                    rec.template_name = tpl_buf;
                    rec.mirrored_on_wm = false;
                    rec.last_seen_ms = now_ms;
                    g_mirrored_icons.push_back(std::move(rec));
                }
            }

            // Defer World Map addIcon/removeIcon strictly to nax_qh_world_map_update_hook on the UI thread
            // so MiniMap actor/gimmick updates never race with WorldMap teardown during fast travel.
            if (!already_mirrored &&
                g_world_ready_atomic.load(std::memory_order_acquire) &&
                g_mirror_minimap_icons_atomic.load(std::memory_order_acquire)) {
                g_mirror_sync_requested.store(true, std::memory_order_release);
            }
        }
    }
}

void __fastcall nax_qh_ui_map_remove_icon_hook(
    void* self,
    uint16_t texture_id,
    const UiMapIconKey* key,
    uint32_t uid) {

    HookedUiMapSlot* slot = find_hooked_ui_map_slot(self);
    if (!slot) {
        return;
    }
    const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
        slot, kUiMapVtableSlotRemoveIcon,
        slot->orig_remove_icon.load(std::memory_order_acquire),
        reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
    if (!orig_rem) {
        return;
    }

    orig_rem(self, texture_id, key, uid);

    if (!g_server_shutdown.load(std::memory_order_acquire) &&
        key != nullptr && key->type == kMapIconTypeLevelGimmick &&
        (texture_id == kTexAbyssRuinsEnabled || texture_id == kTexAbyssRuinsSkyEnabled)) {
        TpKnLookupRow row{};
        size_t row_idx = 0;
        if (find_tp_kn_row_lockfree(key->lg_idx, key->scene_idx, row, row_idx)) {
            const uint16_t disabled_tex = (texture_id == kTexAbyssRuinsSkyEnabled)
                ? kTexAbyssRuinsSkyDisabled
                : kTexAbyssRuinsDisabled;
            orig_rem(self, disabled_tex, key, uid);
            if (row_idx < kMaxTrackedTeleporterPads) {
                slot->drawn_states[row_idx].store(kTpDrawnStateHidden, std::memory_order_release);
            }
        }
    }

    if (!slot->is_world_map.load(std::memory_order_acquire) &&
        !g_in_minimap_mirror_call &&
        key != nullptr && is_mirrorable_minimap_texture(texture_id)) {
        std::lock_guard<std::mutex> lock(g_mirrored_icons_mutex);
        for (auto it = g_mirrored_icons.begin(); it != g_mirrored_icons.end(); ++it) {
            if (it->texture_id == texture_id && ui_map_keys_equal(it->key, *key) && it->uid == uid) {
                if (it->mirrored_on_wm && g_pending_wm_mirror_removals.size() < kMaxPendingMirrorRemovals) {
                    g_pending_wm_mirror_removals.push_back(PendingMirrorRemoval{texture_id, *key, uid});
                }
                g_mirrored_icons.erase(it);
                break;
            }
        }
    }
}

struct UiMapRootProbe {
    void* obj = nullptr;
    bool is_world_map = false;
    uintptr_t* orig_vt = nullptr;
    uintptr_t orig_rtti_col = 0;
    size_t slot_count = 0;
    FnUiMapUpdate orig_update = nullptr;
    FnUiMapFindIcon orig_find_icon = nullptr;
    FnUiMapAddIcon orig_add_icon = nullptr;
    FnUiMapRemoveIcon orig_remove_icon = nullptr;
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

bool seh_probe_ui_map_root(const ResolvedQuestSymbols& syms, void* root, UiMapRootProbe& out) noexcept {
    out = UiMapRootProbe{};
    if (!root) return false;
    __try {
        auto* vt = *reinterpret_cast<uintptr_t**>(root);
        const uintptr_t vt_va = reinterpret_cast<uintptr_t>(vt);
        if (!vt || vt_va < sizeof(uintptr_t) ||
            !is_in_module(vt_va - sizeof(uintptr_t), syms.module_base, syms.image_size) ||
            !is_in_module(vt_va + kUiMapMinVtableSlots * sizeof(uintptr_t) - 1, syms.module_base, syms.image_size)) {
            return false;
        }
        const uintptr_t fn_upd = vt[kUiMapVtableSlotUpdate];
        const uintptr_t fn_find = vt[kUiMapVtableSlotFindIcon];
        const uintptr_t fn_add = vt[kUiMapVtableSlotAddIcon];
        const uintptr_t fn_rem = vt[kUiMapVtableSlotRemoveIcon];
        const auto is_valid_hookable_fn = [&](uintptr_t fn_va) noexcept -> bool {
            return is_in_range(fn_va, syms.code_base, syms.code_size) || is_executable_code_ptr(fn_va);
        };
        if (!is_valid_hookable_fn(fn_upd) ||
            fn_upd == reinterpret_cast<uintptr_t>(&nax_qh_world_map_update_hook) ||
            fn_upd == reinterpret_cast<uintptr_t>(&nax_qh_mini_map_update_hook) ||
            !is_in_range(fn_find, syms.code_base, syms.code_size) ||
            !is_valid_hookable_fn(fn_add) ||
            fn_add == reinterpret_cast<uintptr_t>(&nax_qh_ui_map_add_icon_hook) ||
            !is_valid_hookable_fn(fn_rem) ||
            fn_rem == reinterpret_cast<uintptr_t>(&nax_qh_ui_map_remove_icon_hook)) {
            return false;
        }
        // Distinguish UIGamePlayControlRootWorldMap from MiniMap by checking WorldMap::findIcon's
        // signature `add rcx, 0x3D0` (48 81 C1 D0 03 00 00) within its prologue.
        bool is_wm = false;
        if (fn_find + 0x30 <= syms.code_base + syms.code_size) {
            static constexpr uint8_t kAddRcx3D0[7] = {0x48, 0x81, 0xC1, 0xD0, 0x03, 0x00, 0x00};
            const auto* code_bytes = reinterpret_cast<const uint8_t*>(fn_find);
            for (size_t b = 0; b + sizeof(kAddRcx3D0) <= 0x30; ++b) {
                if (std::memcmp(code_bytes + b, kAddRcx3D0, sizeof(kAddRcx3D0)) == 0) {
                    is_wm = true;
                    break;
                }
            }
        }
        size_t count = 0;
        while (count < kMaxVtableSlots) {
            const uintptr_t entry = vt[count];
            if (!is_in_range(entry, syms.code_base, syms.code_size)) {
                // Allow sibling ASI hooks (e.g., Glint Spotter, Crimson Route) already patched into
                // .rdata vtable slots 36/174/175 so slot counting reaches the full 189-slot table.
                if ((count == kUiMapVtableSlotUpdate ||
                     count == kUiMapVtableSlotAddIcon ||
                     count == kUiMapVtableSlotRemoveIcon) &&
                    is_executable_code_ptr(entry)) {
                    ++count;
                    continue;
                }
                break;
            }
            ++count;
        }
        if (count < kUiMapMinVtableSlots) {
            return false;
        }
        out.obj = root;
        out.is_world_map = is_wm;
        out.orig_vt = vt;
        out.orig_rtti_col = vt[-1];
        out.slot_count = count;
        out.orig_update = reinterpret_cast<FnUiMapUpdate>(fn_upd);
        out.orig_find_icon = reinterpret_cast<FnUiMapFindIcon>(fn_find);
        out.orig_add_icon = reinterpret_cast<FnUiMapAddIcon>(fn_add);
        out.orig_remove_icon = reinterpret_cast<FnUiMapRemoveIcon>(fn_rem);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = UiMapRootProbe{};
        return false;
    }
}

bool seh_install_ui_map_vtable(const UiMapRootProbe& probe, uintptr_t* dest_storage) noexcept {
    __try {
        dest_storage[0] = probe.orig_rtti_col;
        std::memcpy(dest_storage + 1, probe.orig_vt, probe.slot_count * sizeof(uintptr_t));
        dest_storage[1 + kUiMapVtableSlotUpdate] = probe.is_world_map
            ? reinterpret_cast<uintptr_t>(&nax_qh_world_map_update_hook)
            : reinterpret_cast<uintptr_t>(&nax_qh_mini_map_update_hook);
        dest_storage[1 + kUiMapVtableSlotAddIcon] = reinterpret_cast<uintptr_t>(&nax_qh_ui_map_add_icon_hook);
        dest_storage[1 + kUiMapVtableSlotRemoveIcon] = reinterpret_cast<uintptr_t>(&nax_qh_ui_map_remove_icon_hook);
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

bool seh_call_update_lg_map_icon(uintptr_t fn_va, void* ui_map_mgr, void* self_actor,
    uint32_t lg_idx, uint32_t scene_idx, uint8_t is_visible) noexcept {
    if (!fn_va || !ui_map_mgr || !self_actor || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        auto fn = reinterpret_cast<FnUpdateLevelGimmickMapIcon>(fn_va);
        fn(ui_map_mgr, self_actor, lg_idx, scene_idx, 0u, is_visible);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_call_remove_map_icon(FnUiMapRemoveIcon fn, void* ui_map_mgr,
    uint16_t texture_id, uint32_t lg_idx, uint32_t scene_idx) noexcept {
    if (!fn || !ui_map_mgr || !has_valid_engine_tls()) {
        return false;
    }
    __try {
        UiMapIconKey key{};
        key.lg_idx = lg_idx;
        key.scene_idx = scene_idx;
        key.type = kMapIconTypeLevelGimmick;
        fn(ui_map_mgr, texture_id, &key, 0u);
        return true;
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

bool seh_write_level_gimmick_teleporter_icons(uint8_t* info_ptr,
    uint8_t vis0b, uint16_t tex16, uint16_t tex18, uint16_t tex1e, uint16_t tex20) noexcept {
    if (!info_ptr) return false;
    __try {
        info_ptr[0x0B] = vis0b;
        *reinterpret_cast<uint16_t*>(info_ptr + 0x16) = tex16;
        *reinterpret_cast<uint16_t*>(info_ptr + 0x18) = tex18;
        *reinterpret_cast<uint16_t*>(info_ptr + 0x1E) = tex1e;
        *reinterpret_cast<uint16_t*>(info_ptr + 0x20) = tex20;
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
    bool german,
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
        out_title = minimap_icon_category_label(tex_id, german);
    }
    out_desc = build_minimap_tooltip_description(tex_id, german, ps.px, ps.py, ps.pz, tx, ty, tz);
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
        resolve_call("fn_wm_position_show_tooltip", off + 0x2C, syms_.fn_wm_position_show_tooltip);
        resolve_call("fn_wm_set_tooltip_mode", off + 0x36, syms_.fn_wm_set_tooltip_mode);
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

    g_server_syms = syms_;
    g_server_syms_ready.store(syms_.can_manage_pins(), std::memory_order_release);

    nax::Logger::instance().info(
        "QuestHelper symbols resolved: quests=%d nearby=%d pins=%d memories=%d bounties=%d teleporters=%d mapHooks=%d mapTooltips=%d",
        syms_.can_read_quests() ? 1 : 0,
        syms_.can_scan_nearby_world() ? 1 : 0,
        syms_.can_manage_pins() ? 1 : 0,
        syms_.can_read_memory_fragments() ? 1 : 0,
        syms_.can_read_bounties() ? 1 : 0,
        syms_.can_read_teleporters() ? 1 : 0,
        (syms_.g_ui_map_managers != nullptr && syms_.fn_update_lg_map_icon != 0) ? 1 : 0,
        syms_.can_show_world_map_tooltips() ? 1 : 0);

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
    if (!syms_.g_ui_map_managers || g_server_shutdown.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(ui_map_hook_mutex_);

    void* roots[kMaxUiMapHooks]{};
    size_t root_count = 0;
    if (!seh_enumerate_ui_map_roots(syms_, roots, kMaxUiMapHooks, root_count) || root_count == 0) {
        g_ui_map_hooks_active.store(false, std::memory_order_release);
        g_ui_map_world_hook_active.store(false, std::memory_order_release);
        return false;
    }

    auto is_root_in_live_set = [&](void* candidate) noexcept -> bool {
        if (!candidate) return false;
        for (size_t r = 0; r < root_count; ++r) {
            if (roots[r] == candidate) return true;
        }
        return false;
    };

    size_t hooked_total = 0;
    bool world_map_hooked = false;
    for (size_t i = 0; i < root_count; ++i) {
        void* root = roots[i];
        if (!root) continue;

        HookedUiMapSlot* existing = find_hooked_ui_map_slot(root);
        if (existing) {
            uintptr_t* existing_our_vt = existing->our_vt.load(std::memory_order_acquire);
            if (existing_our_vt && seh_read_obj_vtable(root) == existing_our_vt) {
                ++hooked_total;
                if (existing->is_world_map.load(std::memory_order_acquire)) {
                    world_map_hooked = true;
                }
                continue;
            }
        }

        UiMapRootProbe probe{};
        if (!seh_probe_ui_map_root(syms_, root, probe)) {
            continue;
        }

        // Choose either the existing slot for this root, an unused slot, or reclaim a dead slot
        // whose UIMapManager* is no longer registered in g_ui_map_managers.
        HookedUiMapSlot* target_slot = existing;
        if (!target_slot) {
            for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
                if (g_ui_map_slots[s].obj.load(std::memory_order_acquire) == nullptr) {
                    target_slot = &g_ui_map_slots[s];
                    break;
                }
            }
        }
        if (!target_slot) {
            for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
                void* stale_obj = g_ui_map_slots[s].obj.load(std::memory_order_acquire);
                if (!is_root_in_live_set(stale_obj)) {
                    target_slot = &g_ui_map_slots[s];
                    break;
                }
            }
        }
        if (!target_slot) {
            break;
        }

        auto storage = std::make_unique<uintptr_t[]>(probe.slot_count + 2);
        uintptr_t* new_vt_ptr = storage.get() + 1;

        // Save previous slot values so a failed CAS restores them cleanly without dangling pointers.
        void* prev_obj = target_slot->obj.load(std::memory_order_acquire);
        bool prev_is_wm = target_slot->is_world_map.load(std::memory_order_acquire);
        uintptr_t* prev_orig_vt = target_slot->orig_vt.load(std::memory_order_acquire);
        uintptr_t* prev_our_vt = target_slot->our_vt.load(std::memory_order_acquire);
        FnUiMapUpdate prev_upd = target_slot->orig_update.load(std::memory_order_acquire);
        FnUiMapFindIcon prev_find = target_slot->orig_find_icon.load(std::memory_order_acquire);
        FnUiMapAddIcon prev_add = target_slot->orig_add_icon.load(std::memory_order_acquire);
        FnUiMapRemoveIcon prev_rem = target_slot->orig_remove_icon.load(std::memory_order_acquire);
        uint8_t prev_drawn[kMaxTrackedTeleporterPads]{};
        for (size_t p = 0; p < kMaxTrackedTeleporterPads; ++p) {
            prev_drawn[p] = target_slot->drawn_states[p].load(std::memory_order_acquire);
        }

        // Unpublish obj and our_vt BEFORE mutating any slot fields so concurrent readers on a
        // reclaimed/re-hooked slot never mix old `this` with new orig_* function pointers.
        target_slot->obj.store(nullptr, std::memory_order_release);
        target_slot->our_vt.store(nullptr, std::memory_order_release);

        // Publish orig_update / orig_find_icon / orig_add_icon / orig_remove_icon / obj BEFORE CAS so any thread entering the
        // trampoline immediately after CAS observes valid originals; publish our_vt ONLY after CAS succeeds.
        target_slot->is_world_map.store(probe.is_world_map, std::memory_order_release);
        target_slot->orig_vt.store(probe.orig_vt, std::memory_order_release);
        target_slot->orig_update.store(probe.orig_update, std::memory_order_release);
        target_slot->orig_find_icon.store(probe.orig_find_icon, std::memory_order_release);
        target_slot->orig_add_icon.store(probe.orig_add_icon, std::memory_order_release);
        target_slot->orig_remove_icon.store(probe.orig_remove_icon, std::memory_order_release);
        for (size_t p = 0; p < kMaxTrackedTeleporterPads; ++p) {
            target_slot->drawn_states[p].store(kTpDrawnStateUnknown, std::memory_order_release);
        }
        target_slot->obj.store(root, std::memory_order_release);

        if (!seh_install_ui_map_vtable(probe, storage.get())) {
            target_slot->obj.store(nullptr, std::memory_order_release);
            target_slot->our_vt.store(nullptr, std::memory_order_release);
            target_slot->is_world_map.store(prev_is_wm, std::memory_order_release);
            target_slot->orig_vt.store(prev_orig_vt, std::memory_order_release);
            target_slot->orig_update.store(prev_upd, std::memory_order_release);
            target_slot->orig_find_icon.store(prev_find, std::memory_order_release);
            target_slot->orig_add_icon.store(prev_add, std::memory_order_release);
            target_slot->orig_remove_icon.store(prev_rem, std::memory_order_release);
            for (size_t p = 0; p < kMaxTrackedTeleporterPads; ++p) {
                target_slot->drawn_states[p].store(prev_drawn[p], std::memory_order_release);
            }
            target_slot->our_vt.store(prev_our_vt, std::memory_order_release);
            target_slot->obj.store(prev_obj, std::memory_order_release);
            continue;
        }

        target_slot->our_vt.store(new_vt_ptr, std::memory_order_release);
        retired_ui_map_vtables_.push_back(std::move(storage));
        ++hooked_total;
        if (probe.is_world_map) {
            world_map_hooked = true;
        }
        nax::Logger::instance().info(
            "Installed UIMapManager teleporter icon hook on root=0x%llX (isWorldMap=%d, slots=%zu, orig_vt=0x%llX).",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(root)),
            probe.is_world_map ? 1 : 0,
            probe.slot_count,
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(probe.orig_vt)));
    }

    g_ui_map_hooks_active.store(hooked_total > 0, std::memory_order_release);
    g_ui_map_world_hook_active.store(world_map_hooked, std::memory_order_release);
    return hooked_total >= 2 && world_map_hooked;
}

void QuestGameBridge::restore_ui_map_vtable_hooks() noexcept {
    std::lock_guard<std::mutex> lock(ui_map_hook_mutex_);
    g_ui_map_hooks_active.store(false, std::memory_order_release);
    g_ui_map_world_hook_active.store(false, std::memory_order_release);

    // Enumerate currently registered live UIMapManager roots so we never touch a destroyed/reused address.
    void* live_roots[kMaxUiMapHooks]{};
    size_t live_root_count = 0;
    if (!seh_enumerate_ui_map_roots(syms_, live_roots, kMaxUiMapHooks, live_root_count) || live_root_count == 0) {
        return;
    }

    for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
        void* root = g_ui_map_slots[s].obj.load(std::memory_order_acquire);
        uintptr_t* orig_vt = g_ui_map_slots[s].orig_vt.load(std::memory_order_acquire);
        uintptr_t* our_vt = g_ui_map_slots[s].our_vt.load(std::memory_order_acquire);
        if (!root || !orig_vt || !our_vt) {
            continue;
        }
        bool still_live = false;
        for (size_t r = 0; r < live_root_count; ++r) {
            if (live_roots[r] == root) {
                still_live = true;
                break;
            }
        }
        if (!still_live) {
            continue;
        }
        // Restore the original vtable pointer via CAS, keeping slot metadata intact so any
        // thread already inside our trampoline forwards cleanly to orig_add_icon / orig_remove_icon.
        seh_cas_restore_vtable(root, orig_vt, our_vt);
    }
}

void QuestGameBridge::reset_active_pin_on_reload() noexcept {
    reset_all_ui_map_drawn_states();
    const bool was_ready = g_world_ready_atomic.exchange(false, std::memory_order_acq_rel);
    if (was_ready) {
        g_tooltip_reset_requested.store(true, std::memory_order_release);
        item_name_cache_.clear();
        gimmick_drop_cache_.clear();
        char_drop_cache_.clear();
        // Queue mirrored icon removals for the UI thread (nax_qh_world_map_update_hook) instead of
        // calling WorldMap::removeIcon from the simulation thread during teleport/reload teardown.
        {
            std::lock_guard<std::mutex> mlock(g_mirrored_icons_mutex);
            for (const auto& e : g_mirrored_icons) {
                if (e.mirrored_on_wm && g_pending_wm_mirror_removals.size() < kMaxPendingMirrorRemovals) {
                    g_pending_wm_mirror_removals.push_back(PendingMirrorRemoval{e.texture_id, e.key, e.uid});
                }
            }
            g_mirrored_icons.clear();
        }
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
        if (lname != "Visione_Chip" && lname != "Visione_Chip_Sector") {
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
        if (lname == "Visione_Chip" || lname == "Visione_Chip_Sector" || lname == "Visione_Chip_Boss") {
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
            row.is_sky_island = tb.is_sky_island;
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

    // Reveal all 294 Abyss Nexus teleporters on the vanilla World Map & Minimap by setting +0x0B = 0
    // while keeping native +0x18 (0x0100) and +0x1E (0x0101) untouched. Fail closed: never write +0x0B = 0
    // unless both the immutable knowledge lookup table and the WorldMap vtable hook are active, so unenabled
    // pads can never spawn as fast-travelable Blue icons if AOB resolution or WorldMap hooking fails.
    const bool can_safely_reveal =
        early_tp_kn_table_built_ && g_ui_map_world_hook_active.load(std::memory_order_acquire);
    const bool effective_reveal = reveal_teleporters && can_safely_reveal;
    g_reveal_teleporters_atomic.store(effective_reveal, std::memory_order_release);
    if (reveal_teleporters && !can_safely_reveal) {
        if (!g_logged_reveal_deferred.exchange(true, std::memory_order_acq_rel)) {
            nax::Logger::instance().info(
                "Deferring Abyss Nexus vanilla map reveal until WorldMap hook and lookup table are active (knTable=%d worldHook=%d).",
                early_tp_kn_table_built_ ? 1 : 0,
                g_ui_map_world_hook_active.load(std::memory_order_acquire) ? 1 : 0);
        }
    } else if (can_safely_reveal) {
        g_logged_reveal_deferred.store(false, std::memory_order_release);
    }

    uint32_t tp_changed = 0;
    for (auto& tb : vanilla_map_teleporter_backups_) {
        if (tb.revealed == effective_reveal || !tb.info_ptr) {
            continue;
        }
        const uint8_t vis0b = effective_reveal ? 0u : tb.orig_vis0b;
        if (seh_write_level_gimmick_teleporter_icons(
                tb.info_ptr, vis0b, tb.orig_tex16, tb.orig_tex18, tb.orig_tex1e, tb.orig_tex20)) {
            tb.revealed = effective_reveal;
            ++tp_changed;
        }
    }
    if (tp_changed > 0) {
        nax::Logger::instance().info(
            "Vanilla World Map & Minimap Abyss Nexus teleporters %s (%u LevelGimmick rows updated).",
            effective_reveal ? "revealed (Enabled=Blue 0x0100/0x0101, Missing=Disabled 0x0103/0x0104)"
                             : "restored to vanilla (Enabled pads only)",
            tp_changed);
    }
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
    if (!early_tp_kn_table_built_) {
        return false;
    }
    return !reveal_teleporters || g_ui_map_world_hook_active.load(std::memory_order_acquire);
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
    if (g_server_shutdown.load(std::memory_order_acquire) || !syms_.fn_update_lg_map_icon) {
        return;
    }
    const TpKnLookupTable* tbl = g_tp_kn_table_ptr.load(std::memory_order_acquire);
    if (!tbl || tbl->rows.empty()) {
        return;
    }

    // Ensure WorldMap & MiniMap vtable hooks are installed before refreshing icons.
    ensure_ui_map_vtable_hooks();
    if (!g_ui_map_hooks_active.load(std::memory_order_acquire)) {
        return;
    }
    if (reveal_teleporters && !g_ui_map_world_hook_active.load(std::memory_order_acquire)) {
        return;
    }

    RawPlayerState ps{};
    if (!seh_read_player_state(syms_, ps) || !ps.ready || !ps.self_player || !ps.self_comps) {
        return;
    }
    const uint8_t* kn_arr = nullptr;
    uint32_t kn_cnt = 0;
    if (!seh_read_knowledge_learned_array(ps.self_comps, kn_arr, kn_cnt)) {
        return;
    }

    g_reveal_teleporters_atomic.store(reveal_teleporters, std::memory_order_release);

    // Re-enumerate currently live UIMapManager roots so we never touch an unregistered/destroyed root.
    void* live_roots[kMaxUiMapHooks]{};
    size_t live_root_count = 0;
    if (!seh_enumerate_ui_map_roots(syms_, live_roots, kMaxUiMapHooks, live_root_count) || live_root_count == 0) {
        return;
    }

    const size_t row_count = std::min<size_t>(tbl->rows.size(), kMaxTrackedTeleporterPads);
    uint32_t refreshed_count = 0;
    uint32_t removed_count = 0;

    for (size_t s = 0; s < kMaxUiMapHooks; ++s) {
        void* root = g_ui_map_slots[s].obj.load(std::memory_order_acquire);
        const FnUiMapRemoveIcon orig_rem = resolve_live_ui_map_slot_fn(
            &g_ui_map_slots[s], kUiMapVtableSlotRemoveIcon,
            g_ui_map_slots[s].orig_remove_icon.load(std::memory_order_acquire),
            reinterpret_cast<const void*>(&nax_qh_ui_map_remove_icon_hook));
        uintptr_t* our_vt = g_ui_map_slots[s].our_vt.load(std::memory_order_acquire);
        if (!root || !orig_rem || !our_vt) {
            continue;
        }
        bool still_live = false;
        for (size_t lr = 0; lr < live_root_count; ++lr) {
            if (live_roots[lr] == root) {
                still_live = true;
                break;
            }
        }
        if (!still_live) {
            continue;
        }
        // Verify root's vtable is still intact before invoking native map icon methods.
        if (seh_read_obj_vtable(root) != our_vt) {
            continue;
        }
        for (size_t i = 0; i < row_count; ++i) {
            const auto& row = tbl->rows[i];
            const bool is_unlocked = seh_is_knowledge_learned_at_level(kn_arr, kn_cnt, row.kn_idx, row.req_level);
            const uint8_t desired = is_unlocked
                ? kTpDrawnStateEnabled
                : (reveal_teleporters ? kTpDrawnStateDisabled : kTpDrawnStateHidden);

            const uint8_t cur_drawn = g_ui_map_slots[s].drawn_states[i].load(std::memory_order_acquire);
            if (cur_drawn == desired) {
                continue;
            }

            if (desired == kTpDrawnStateHidden) {
                // Remove any disabled (or stray enabled) icon for this missing pad when Reveal is turned OFF.
                seh_call_remove_map_icon(orig_rem, root, kTexAbyssRuinsDisabled, row.lg_idx, row.scene_idx);
                seh_call_remove_map_icon(orig_rem, root, kTexAbyssRuinsSkyDisabled, row.lg_idx, row.scene_idx);
                seh_call_remove_map_icon(orig_rem, root, kTexAbyssRuinsEnabled, row.lg_idx, row.scene_idx);
                seh_call_remove_map_icon(orig_rem, root, kTexAbyssRuinsSkyEnabled, row.lg_idx, row.scene_idx);
                g_ui_map_slots[s].drawn_states[i].store(kTpDrawnStateHidden, std::memory_order_release);
                ++removed_count;
            } else {
                // Re-run Crimson Desert's native updateLevelGimmickIcon so our addIcon hook removes the opposite
                // texture and spawns the exact native Blue (0x0100/0x0101) or Grey/Disabled (0x0103/0x0104) icon.
                g_ui_map_slots[s].drawn_states[i].store(kTpDrawnStatePending, std::memory_order_release);
                if (seh_call_update_lg_map_icon(
                        syms_.fn_update_lg_map_icon, root, ps.self_player, row.lg_idx, row.scene_idx, 1u)) {
                    const uint8_t post_state = g_ui_map_slots[s].drawn_states[i].load(std::memory_order_acquire);
                    if (post_state == desired) {
                        ++refreshed_count;
                    } else if (post_state == kTpDrawnStatePending || post_state == kTpDrawnStateHidden) {
                        // Engine returned early or removed an intentionally hidden phased pad (Quest/Housing/DLC/BossRush);
                        // settle to desired so we do not re-invoke updateLevelGimmickIcon every snapshot tick.
                        g_ui_map_slots[s].drawn_states[i].store(desired, std::memory_order_release);
                    }
                    // If post_state == kTpDrawnStateUnknown (NotReady in hook), leave it Unknown so the next tick retries.
                } else {
                    g_ui_map_slots[s].drawn_states[i].store(cur_drawn, std::memory_order_release);
                }
            }
        }
    }

    if (refreshed_count > 0 || removed_count > 0) {
        nax::Logger::instance().info(
            "Synchronized live Abyss Nexus map icons (reveal=%d, refreshed=%u, removed=%u, lockedNonTeleportable=%u).",
            reveal_teleporters ? 1 : 0,
            refreshed_count,
            removed_count,
            g_non_teleportable_icons_locked.load(std::memory_order_relaxed));
    }
}

void QuestGameBridge::set_minimap_mirror_options(bool enable_mirror, bool german) noexcept {
    g_mirror_minimap_icons_atomic.store(enable_mirror, std::memory_order_release);
    g_ui_language_german_atomic.store(german, std::memory_order_release);
}

void QuestGameBridge::sync_mirrored_minimap_icons(bool enable_mirror) {
    g_mirror_minimap_icons_atomic.store(enable_mirror, std::memory_order_release);
    if (g_server_shutdown.load(std::memory_order_acquire)) {
        return;
    }

    ensure_ui_map_vtable_hooks();
    // Delegate all WorldMap/MiniMap container seeding, addIcon, removeIcon, and +0x2A8 writes
    // exclusively to the UI thread inside nax_qh_world_map_update_hook to avoid cross-thread races.
    if (enable_mirror) {
        g_mirror_disable_requested.store(false, std::memory_order_release);
        g_mirror_sync_requested.store(true, std::memory_order_release);
    } else {
        g_mirror_sync_requested.store(false, std::memory_order_release);
        g_mirror_disable_requested.store(true, std::memory_order_release);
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
        teleporter_cache_built_ = true;
        nax::Logger::instance().info(
            "QuestHelper cached %zu Abyss Nexus teleporters from LevelGimmickSceneObjectInfoManager.",
            cached_teleporters_.size());
    }
}

void QuestGameBridge::sync_background_map_state(const QuestHelperConfig& cfg) {
    ensure_ui_map_vtable_hooks();
    set_minimap_mirror_options(cfg.show_minimap_icons_on_world_map, cfg.language == UiLanguage::German);
    apply_vanilla_map_filters(cfg.hide_learned_memories_on_map, cfg.reveal_teleporters_on_map);
    sync_live_teleporter_map_icons(cfg.reveal_teleporters_on_map);
    sync_mirrored_minimap_icons(cfg.show_minimap_icons_on_world_map);
}

bool QuestGameBridge::capture_quest_snapshot(
    const QuestHelperConfig& cfg,
    uint64_t now_ms,
    uint32_t focus_mission_key,
    const std::string& nearby_search_query,
    QuestWorldSnapshot& out_snapshot) {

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
    out_snapshot.memory_fragments_ready = memory_cache_built_;
    out_snapshot.bounties_ready = bounty_cache_built_;
    out_snapshot.teleporters_ready = teleporter_cache_built_;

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
            if (r.state == kMissionStateActive) {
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
                if (st_it != state_by_key.end()) {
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
            // Only quests with an accepted/active (0x0102) or journal-progressed (0x0105) sub-mission
            // belong in the player's active Quest Journal; world encounters have 0x0002 or 0x0202 subs.
            qe.is_active_journal_quest = qe.has_active_sub || has_completed_journal_sub;
        } else {
            QuestStepInfo step{};
            step.mission_idx = midx;
            step.mission_key = mkey;
            step.internal_name = qe.internal_name;
            step.objective_text = qe.title;
            step.status = StepStatus::Active;
            step.coord = resolve_step_coord(ms);
            populate_required_items(ms, step);
            qe.active_step_index = 0;
            const bool is_world_start_stub =
                qe.internal_name.size() >= 6 &&
                qe.internal_name.compare(qe.internal_name.size() - 6, 6, "_Start") == 0;
            qe.is_active_journal_quest = !is_world_start_stub;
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

        if (!landmark_cache_.empty()) {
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
    set_minimap_mirror_options(cfg.show_minimap_icons_on_world_map, cfg.language == UiLanguage::German);
    apply_vanilla_map_filters(cfg.hide_learned_memories_on_map, cfg.reveal_teleporters_on_map);
    sync_live_teleporter_map_icons(cfg.reveal_teleporters_on_map);
    sync_mirrored_minimap_icons(cfg.show_minimap_icons_on_world_map);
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

            const bool de = (cfg.language == UiLanguage::German);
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
                out_snapshot.nearby_filter_label = (de ? "Suche: " : "Search: ") + nearby_search_query;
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
                out_snapshot.nearby_filter_label = "Quest: " + focus_entry_ptr->title;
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
                        de);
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
                                matched_for = (de ? "Beute: " : "Drops: ") + lbl;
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
                                    matched_for = (de ? "Beute: " : "Drops: ") + lbl;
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
                                    matched_for += "  (" + format_drop_summary(drop_display_names, de) + ")";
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
                            matched_for = de ? "Quest-Raetselobjekt" : "Quest Puzzle Object";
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
            }
            nax::Logger::instance().warn("Server pin op=%u failed or pin limit reached (oldRemoved=%d).",
                static_cast<unsigned>(it.op), it.old_pin_removed ? 1 : 0);
            continue;
        }
        if (it.op == 2) {
            active_pin_ = ActivePinStatus{};
            nax::Logger::instance().info("Cleared QuestHelper native map pin.");
        } else if (it.op == 1 || it.op == 3) {
            active_pin_.has_mod_pin = true;
            active_pin_.pin_uid = it.new_pin_uid;
            active_pin_.is_trace_pin = it.is_trace_pin;
            active_pin_.x = it.x;
            active_pin_.y = it.y;
            active_pin_.z = it.z;
            active_pin_.label = pending_pin_label_;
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

} // namespace nax::qh

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace nax::qh {

// Verified 189-slot UIMapManager (UIGamePlayControlRootWorldMap / MiniMap) vtable layout.
inline constexpr size_t kUiMapVtableSlotUpdate = 0x120 / sizeof(uintptr_t);      // 36
inline constexpr size_t kUiMapVtableSlotFindIcon = 0x568 / sizeof(uintptr_t);    // 173
inline constexpr size_t kUiMapVtableSlotAddIcon = 0x570 / sizeof(uintptr_t);     // 174
inline constexpr size_t kUiMapVtableSlotRemoveIcon = 0x578 / sizeof(uintptr_t);  // 175
inline constexpr size_t kUiMapMinVtableSlots = 189;

inline bool is_ui_map_hooked_slot(size_t slot) noexcept {
    return slot == kUiMapVtableSlotUpdate ||
           slot == kUiMapVtableSlotAddIcon ||
           slot == kUiMapVtableSlotRemoveIcon;
}

// Counts contiguous executable vtable entries starting at vt[0].
// Permits sibling ASI hooks in any slot (not only 36/174/175) while stopping cleanly at
// zero sentinels or non-executable .rdata RTTI CompleteObjectLocator pointers.
template <typename IsExeCodeFn, typename IsExecPtrFn>
size_t count_ui_map_vtable_slots(const uintptr_t* vt, size_t max_slots,
    IsExeCodeFn&& is_exe_code, IsExecPtrFn&& is_exec_ptr,
    size_t& out_exe_code_slots) noexcept {
    out_exe_code_slots = 0;
    if (!vt) {
        return 0;
    }
    size_t count = 0;
    size_t exe_slots = 0;
    while (count < max_slots) {
        const uintptr_t entry = vt[count];
        if (is_exe_code(entry)) {
            ++exe_slots;
            ++count;
            continue;
        }
        if (is_exec_ptr(entry)) {
            ++count;
            continue;
        }
        break;
    }
    out_exe_code_slots = exe_slots;
    return count;
}

// Mirrors live updates from orig_vt into our heap-cloned vtable for every slot we do not
// hook ourselves so sibling mods that patch .rdata map vtable slots after QuestHelper
// (for example, slot 75 at +0x258) are never bypassed.
inline size_t sync_non_hooked_ui_map_vtable_slots(const uintptr_t* orig_vt, uintptr_t* our_vt,
    size_t slot_count, uintptr_t our_update_fn, uintptr_t our_add_fn,
    uintptr_t our_remove_fn) noexcept {
    if (!orig_vt || !our_vt || slot_count == 0) {
        return 0;
    }
    size_t updated = 0;
    for (size_t i = 0; i < slot_count; ++i) {
        if (is_ui_map_hooked_slot(i)) {
            continue;
        }
        const uintptr_t live = *reinterpret_cast<const volatile uintptr_t*>(orig_vt + i);
        if (live == 0 || live == our_update_fn || live == our_add_fn || live == our_remove_fn) {
            continue;
        }
        const uintptr_t cur = *reinterpret_cast<const volatile uintptr_t*>(our_vt + i);
        if (live != cur) {
            *reinterpret_cast<volatile uintptr_t*>(our_vt + i) = live;
            ++updated;
        }
    }
    return updated;
}

// Detects whether a vtable (either our own heap clone or a sibling mod's heap clone derived
// from ours) already routes any of our hooked UIMapManager slots to QuestHelper.
inline bool ui_map_vtable_contains_our_hooks(const uintptr_t* vt, size_t min_slots,
    uintptr_t our_world_update_fn, uintptr_t our_mini_update_fn,
    uintptr_t our_add_fn, uintptr_t our_remove_fn) noexcept {
    if (!vt || min_slots <= kUiMapVtableSlotRemoveIcon) {
        return false;
    }
    const uintptr_t upd = *reinterpret_cast<const volatile uintptr_t*>(vt + kUiMapVtableSlotUpdate);
    const uintptr_t add = *reinterpret_cast<const volatile uintptr_t*>(vt + kUiMapVtableSlotAddIcon);
    const uintptr_t rem = *reinterpret_cast<const volatile uintptr_t*>(vt + kUiMapVtableSlotRemoveIcon);
    return upd == our_world_update_fn ||
           upd == our_mini_update_fn ||
           add == our_add_fn ||
           rem == our_remove_fn;
}

// Mirrors live updates from orig_vt into our heap-cloned vtable for every slot other than
// a single hooked slot (such as slot 36 update on a non-map UI frame control) so sibling
// mods patching .rdata vtables after us are never bypassed.
inline size_t sync_single_hooked_vtable_slots(const uintptr_t* orig_vt, uintptr_t* our_vt,
    size_t slot_count, size_t hooked_slot, uintptr_t our_hook_fn) noexcept {
    if (!orig_vt || !our_vt || slot_count == 0) {
        return 0;
    }
    size_t updated = 0;
    for (size_t i = 0; i < slot_count; ++i) {
        if (i == hooked_slot) {
            continue;
        }
        const uintptr_t live = *reinterpret_cast<const volatile uintptr_t*>(orig_vt + i);
        if (live == 0 || live == our_hook_fn) {
            continue;
        }
        const uintptr_t cur = *reinterpret_cast<const volatile uintptr_t*>(our_vt + i);
        if (live != cur) {
            *reinterpret_cast<volatile uintptr_t*>(our_vt + i) = live;
            ++updated;
        }
    }
    return updated;
}

// Returns true when a UI control in UIControlRootManager is safe to hook as our UI-thread
// frame driver without touching WorldMap or MiniMap vtable pointers (which DesertLink Live Map
// and Simple Cinematic Travel validate directly against CrimsonDesert.exe .rdata vtables).
inline bool is_non_map_ui_frame_candidate(const void* ctrl, const uintptr_t* ctrl_vt,
    const void* world_map, const uintptr_t* wm_vt,
    const void* mini_map, const uintptr_t* mm_vt) noexcept {
    if (!ctrl || !ctrl_vt) {
        return false;
    }
    if (ctrl == world_map || ctrl == mini_map) {
        return false;
    }
    if ((wm_vt && ctrl_vt == wm_vt) || (mm_vt && ctrl_vt == mm_vt)) {
        return false;
    }
    return true;
}

// Returns true if an RTTI class name belongs to a WorldMap, MiniMap, or UIMapManager class
// whose vtable pointer must never be swapped. Empty/unreadable RTTI names are also rejected.
inline bool is_forbidden_map_rtti_name(const char* rtti_name) noexcept {
    if (!rtti_name || rtti_name[0] == '\0') {
        return true;
    }
    return std::strstr(rtti_name, "WorldMap") != nullptr ||
           std::strstr(rtti_name, "MiniMap") != nullptr ||
           std::strstr(rtti_name, "UIMapManager") != nullptr;
}

}  // namespace nax::qh

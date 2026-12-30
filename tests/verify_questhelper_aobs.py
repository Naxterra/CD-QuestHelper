"""Offline verification of every Nax-QuestHelper AOB signature, PinMarker ABI, no-code-patch invariant, static CRT, and DLL load/unload safety."""

import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile


def load_pe_code_and_sections(exe_path: str):
    with open(exe_path, "rb") as f:
        data = f.read()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    base_of_code = struct.unpack_from("<I", data, pe_off + 24 + 20)[0]
    sec_off = pe_off + 24 + opt_size
    secs = []
    best = None
    exact = None
    for i in range(num_sec):
        o = sec_off + i * 40
        name = data[o : o + 8].rstrip(b"\x00").decode("ascii", "ignore")
        vsize, vaddr, rsize, rptr, _, _, _, _, chars = struct.unpack_from("<IIIIIIHHI", data, o + 8)
        secs.append((name, vaddr, vsize, rptr, rsize, chars))
        if base_of_code and vaddr == base_of_code and (chars & 0xE0000000) == 0x60000000:
            exact = (vaddr, data[rptr : rptr + rsize])
        elif (chars & 0xE0000020) == 0x60000020:
            if best is None or rsize > best[1]:
                best = (vaddr, rsize, rptr)
    if exact is not None:
        return exact[0], exact[1], secs
    if best is not None:
        return best[0], data[best[2] : best[2] + best[1]], secs
    raise RuntimeError("Primary executable code section not found")


def find_unique(code: bytes, cva: int, pat: str) -> int:
    parts = [re.escape(bytes([int(x, 16)])) if x != "??" else b"." for x in pat.split()]
    hits = [m.start() for m in re.finditer(b"".join(parts), code, re.DOTALL)]
    if len(hits) != 1:
        raise AssertionError(f"Expected 1 hit for '{pat}', got {len(hits)}")
    return hits[0]


def rip_rel(code: bytes, cva: int, off: int, disp_off: int, ins_len: int) -> int:
    disp = struct.unpack_from("<i", code, off + disp_off)[0]
    return cva + off + ins_len + disp


def load_pe_import_dlls(dll_path: str):
    with open(dll_path, "rb") as f:
        data = f.read()
    assert data[:2] == b"MZ"
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe : pe + 4] == b"PE\x00\x00"
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opts = struct.unpack_from("<H", data, pe + 20)[0]
    seco = pe + 24 + opts
    secs = []
    for i in range(nsec):
        o = seco + i * 40
        vs, va, rs, rp = struct.unpack_from("<IIII", data, o + 8)
        secs.append((va, vs, rp, rs))

    def r2o(rva):
        for va, vs, rp, rs in secs:
            if va <= rva < va + max(vs, rs) and (rva - va) < rs:
                return rp + (rva - va)
        return None

    imp_rva, imp_size = struct.unpack_from("<II", data, pe + 24 + 120)
    if imp_rva == 0 or imp_size == 0:
        return []
    io = r2o(imp_rva)
    dlls = []
    while True:
        orig_first, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", data, io)
        if orig_first == 0 and name_rva == 0 and first_thunk == 0:
            break
        no = r2o(name_rva)
        dlls.append(data[no : data.index(b"\x00", no)].decode("ascii").lower())
        io += 20
    return dlls


def run_all(exe_path: str) -> int:
    cva, code, secs = load_pe_code_and_sections(exe_path)
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    dist_dir = os.path.join(repo_root, "dist")
    passed = 0
    failed = 0

    def assert_writable(rva: int, label: str):
        for name, va, vs, _, rs, chars in secs:
            if va <= rva < va + max(vs, rs):
                assert (chars & 0x80000000) != 0, f"{label} at 0x{rva:X} is in non-writable section {name}"
                return
        raise AssertionError(f"{label} at 0x{rva:X} is outside all PE sections")

    def assert_in_code(rva: int, label: str):
        assert cva <= rva < cva + len(code), f"{label} at 0x{rva:X} is outside primary code section"

    def check(name: str, fn):
        nonlocal passed, failed
        try:
            fn()
            passed += 1
            print(f"[PASS] tests/verify_questhelper_aobs.py::{name}")
        except Exception as exc:
            failed += 1
            print(f"[FAIL] tests/verify_questhelper_aobs.py::{name} -> {exc}")

    def test_l10n_and_quest_info_manager_aobs_resolve_uniquely():
        o_l10n = find_unique(code, cva, "8B 41 18 48 8B 0D ?? ?? ?? ?? 3B 41 60 72 08 48 8D 05 ?? ?? ?? ?? C3")
        assert_writable(rip_rel(code, cva, o_l10n + 3, 3, 7), "g_l10n_mgr")

        o_mis = find_unique(code, cva, "8B A9 E8 02 00 00 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F")
        assert_writable(rip_rel(code, cva, o_mis + 8, 3, 7), "g_mission_info_mgr")

        o_q = find_unique(code, cva, "08 01 00 00 74 73 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 C0")
        assert_writable(rip_rel(code, cva, o_q + 6, 3, 7), "g_quest_info_mgr")

        o_st = find_unique(code, cva, "C4 00 00 00 41 8B 56 50 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F")
        assert_writable(rip_rel(code, cva, o_st + 8, 3, 7), "g_stage_info_mgr")

        o_ds = find_unique(code, cva, "FE 74 4F 0F B7 17 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 05 ?? ?? ?? ?? 48 85 C0")
        assert_writable(rip_rel(code, cva, o_ds + 6, 3, 7), "g_dropset_info_mgr")

        o_npc = find_unique(code, cva, "7C 24 70 E9 ?? ?? 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F")
        assert_writable(rip_rel(code, cva, o_npc + 8, 3, 7), "g_npc_info_mgr")

        o_kn = find_unique(code, cva, "0F B7 97 88 01 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 0D ?? ?? ?? ?? 48 85 C0 4C 0F 45 C8")
        assert_writable(rip_rel(code, cva, o_kn + 7, 3, 7), "g_knowledge_info_mgr")

        o_kg = find_unique(code, cva, "0F B7 56 0E 41 3B D6 74 35 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F")
        assert_writable(rip_rel(code, cva, o_kg + 9, 3, 7), "g_knowledge_group_info_mgr")

        o_lg = find_unique(code, cva, "0F 84 ?? ?? 00 00 8B D6 48 8B 0D ?? ?? ?? ?? C5 F8 77 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85")
        assert_writable(rip_rel(code, cva, o_lg + 8, 3, 7), "g_level_gimmick_info_mgr")

        o_wm = find_unique(code, cva, "4C 8B 08 B9 FB 01 00 00 48 8B 05 ?? ?? ?? ?? 46 38 24 09 48 0F 45 05 ?? ?? ?? ?? 4C 8B 48 40")
        assert_writable(rip_rel(code, cva, o_wm + 8, 3, 7), "g_world_mgr")

        o_sys = find_unique(code, cva, "03 CA FF E1 41 83 BE B4 00 00 00 00 0F 84 ?? ?? ?? ?? 41 0F B7 96 B8 00 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 41 8B 9E B4 00 00 00 0F B7 91 D8 02 00 00 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ??")
        assert_writable(rip_rel(code, cva, o_sys + 66, 3, 7), "g_sys_gimmick_info_mgr")

        o_nd = find_unique(code, cva, "C8 8B 01 89 45 B7 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 8B 01")
        assert_writable(rip_rel(code, cva, o_nd + 8, 3, 7), "g_node_info_mgr")

        o_map_mgr = find_unique(
            code, cva,
            "48 8D 05 ?? ?? ?? ?? 48 89 01 33 D2 E8 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 48 89 5C 24 48 BA 08 00 00 00 48 8D 4C 24 48 E8 ?? ?? ?? ?? 44 8B C8 8B 0D"
        )
        assert code[o_map_mgr + 0x11 : o_map_mgr + 0x13] == bytes.fromhex("83 3D")
        assert_writable(rip_rel(code, cva, o_map_mgr + 0x11, 2, 7), "g_ui_map_managers")

        o_upd_lg = find_unique(
            code, cva,
            "48 89 5C 24 08 44 89 4C 24 20 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 A0 48 81 EC 60 01 00 00 45 8B F9 41 8B F8 48 8B F2 4C 8B E9 48 8D 4D A0 E8"
        )
        assert_in_code(cva + o_upd_lg, "fn_update_lg_map_icon")

        # Verify UIGamePlayControlRootWorldMap::findIcon prologue contains `add rcx, 0x3D0` (48 81 C1 D0 03 00 00)
        # used by seh_probe_ui_map_root to distinguish WorldMap from MiniMap.
        o_wm_find = find_unique(
            code, cva,
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B EA 48 8B F9 48 81 C1 D0 03 00 00"
        )
        assert_in_code(cva + o_wm_find, "worldmap_find_icon_discriminator")

        # v1.3.0 / v1.0.0.3999: WorldMap CharacterTooltip position/show (+0x5F0), tooltip mode, rich-text setter, unhide class, and map texture/string tables.
        o_wm_tt = find_unique(
            code, cva,
            "48 8B 8E F0 05 00 00 66 44 89 ?? D0 00 00 00 C6 81 10 01 00 00 00 66 89 99 D2 00 00 00 E8 ?? ?? ?? ?? 48 8B 96 F0 05 00 00 48 8B CE E8 ?? ?? ?? ?? B2 04 48 8B CE E8 ?? ?? ?? ??"
        )
        assert_in_code(rip_rel(code, cva, o_wm_tt + 0x1D, 1, 5), "fn_ui_control_show")
        assert_in_code(rip_rel(code, cva, o_wm_tt + 0x2C, 1, 5), "fn_wm_position_show_tooltip")
        assert_in_code(rip_rel(code, cva, o_wm_tt + 0x36, 1, 5), "fn_wm_set_tooltip_mode")

        o_wm_hide = find_unique(
            code, cva,
            "41 C6 86 5C 0B 00 00 0A 49 8B CE E8 ?? ?? ?? ??"
        )
        assert_in_code(rip_rel(code, cva, o_wm_hide + 0x0B, 1, 5), "fn_wm_hide_all_tooltips")

        o_rich = find_unique(
            code, cva,
            "C6 44 24 28 00 45 33 C9 4C 8B 86 E0 00 00 00 48 8D 4D C0 E8 ?? ?? ?? ??"
        )
        assert_in_code(rip_rel(code, cva, o_rich + 0x13, 1, 5), "fn_ui_set_rich_text")

        o_unhide = find_unique(
            code, cva,
            "48 8B 8E E8 00 00 00 48 8D 15 ?? ?? ?? ?? 48 8B 49 20 E8 ?? ?? ?? ?? EB"
        )
        assert_writable(rip_rel(code, cva, o_unhide + 0x07, 3, 7), "g_ui_hide_class_hash")
        assert_in_code(rip_rel(code, cva, o_unhide + 0x12, 1, 5), "fn_ui_remove_class")

        o_tex_str = find_unique(
            code, cva,
            "41 8B D7 66 39 ?? 3E 48 8B 0D ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B7 51 3A 48 8B 0D ?? ?? ?? ??"
        )
        assert_writable(rip_rel(code, cva, o_tex_str + 0x07, 3, 7), "g_ui_map_tex_info_mgr")
        assert_writable(rip_rel(code, cva, o_tex_str + 0x2B, 3, 7), "g_ui_string_table")

        # Verify WorldMapIcon+0x2A8 receives UIMapTextureInfo+0x38 (showOnWorldMap) during icon init.
        o_wm_vis = find_unique(
            code, cva,
            "0F B6 41 38 88 ?? A8 02 00 00 0F B7 ?? DE 00 00 00"
        )
        assert_in_code(cva + o_wm_vis, "worldmap_icon_is_worldmap_visible_offset_0x2A8")

    def test_native_pin_marker_create_and_remove_aobs_and_abi_verified():
        o_cr = find_unique(
            code, cva,
            "80 B9 96 00 00 00 00 74 29 48 8B 49 68 0F B6 45 50 88 44 24 28 48 8D 45 58 48 89 44 24 20 4C 8D 4D 80 4C 8D 45 B8 48 8B 89 68 01 00 00 E8 ?? ?? ?? ??"
        )
        fn_create = rip_rel(code, cva, o_cr + 45, 1, 5)
        assert_in_code(fn_create, "fn_create_pin_marker")

        o_rm = find_unique(
            code, cva,
            "80 B9 96 00 00 00 00 74 19 48 8B 49 68 44 0F B6 45 77 48 8B 55 7F 48 8B 89 68 01 00 00 E8 ?? ?? ?? ??"
        )
        fn_remove = rip_rel(code, cva, o_rm + 29, 1, 5)
        assert_in_code(fn_remove, "fn_remove_pin_marker")

        # Verify createOrChangePinMarker uses +0xC8 (normal) and +0xD8 (trace) pin vectors with stride 0x18 (24 bytes).
        fn_body = code[fn_create - cva : fn_create - cva + 0x480]
        assert bytes.fromhex("41BDC800000041B8D8000000") in fn_body
        assert bytes.fromhex("488D0C40") in fn_body  # lea rcx, [rax + rax*2] -> *8 = 24 bytes

    def test_server_timer_dispatch_and_remaining_aobs_resolve_uniquely():
        o_gc = find_unique(code, cva, "48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00 48 8B 01 48 8D 4D 80 48 89 4C 24 70 C7 44 24 78 00 00 00 00")
        assert_writable(rip_rel(code, cva, o_gc, 3, 7), "g_game_client")

        o_cn = find_unique(code, cva, "B9 14 0B 00 00 66 89 4D 90 88 45 92 0F B7 45 93 66 83 C0 05 48 8B 0D ?? ?? ?? ?? 80 B9 12 01 00 00 00")
        assert_writable(rip_rel(code, cva, o_cn + 0x14, 3, 7), "g_client_net")

        o_80e = find_unique(code, cva, "41 BC 0E 08 00 00 66 44 89 65 AF C6 45 B1 FF 44 88 7D B2 48 8B 43 08 8B 48 60 89 4D B3 66 C7 45 B7 01 01 C6 45 B9 00")
        assert code[o_80e + 0x30] == 0xE8
        assert code[o_80e + 0x38 : o_80e + 0x3B] == bytes.fromhex("44 8B 05")
        assert code[o_80e + 0x3F] == 0xE8
        assert code[o_80e + 0x47 : o_80e + 0x4A] == bytes.fromhex("48 8B 05")
        assert code[o_80e + 0x5B] == 0xE8

        o_post = find_unique(code, cva, "48 89 5C 24 08 48 89 74 24 20 57 48 83 EC 20 48 8B 7A 38 65 48 8B 04 25 58 00 00 00 48 8B 30 45 8B 50 1C")
        assert_in_code(cva + o_post, "fn_post_server_timer_packet")

        o_sam = find_unique(code, cva, "44 8B 45 80 48 8D 55 D8 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ?? 90 80 7D E8 00")
        assert code[o_sam + 0x08 : o_sam + 0x0B] == bytes.fromhex("48 8B 0D")
        assert code[o_sam + 0x12] == 0xE8
        assert code[o_sam + 0xEA : o_sam + 0xED] == bytes.fromhex("48 8D 05")
        assert code[o_sam + 0xF9] == 0xE8

        o_item = find_unique(code, cva, "0F B7 51 08 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 C0 48 0F 45 D0 39 5A 7C")
        assert_writable(rip_rel(code, cva, o_item + 4, 3, 7), "g_item_info_mgr")

        o_gim = find_unique(code, cva, "0F B7 53 48 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 E8 ?? ?? ?? ?? 48 8B 18 8B 40 08 48 8D 3C C3")
        assert_writable(rip_rel(code, cva, o_gim + 4, 3, 7), "g_gimmick_info_mgr")

        o_post_ui = find_unique(code, cva, "48 8B 8F ?? ?? 00 00 C5 CA 59 8F ?? ?? 00 00 48 8B 01 FF 90 ?? ?? 00 00")
        assert_in_code(cva + o_post_ui, "post_ui_main_thread_vcall")
        post_ui_obj_off = struct.unpack_from("<I", code, o_post_ui + 3)[0]
        post_ui_vt_off = struct.unpack_from("<I", code, o_post_ui + 20)[0]
        assert 0x100 <= post_ui_obj_off < 0x4000 and (post_ui_obj_off % 8) == 0, f"unexpected post_ui_obj_off=0x{post_ui_obj_off:X}"
        assert 8 <= post_ui_vt_off < 0x1000 and (post_ui_vt_off % 8) == 0, f"unexpected post_ui_vt_off=0x{post_ui_vt_off:X}"

        # Verify loading-screen guard 1 (game_client+0x60 -> loading_mgr+0x254 in 1..24), guard 2 (comps+0x1A0 -> tf+0x3DC),
        # and ClientQuestManager mission-state hash table base (+0x60 -> cnt +0x64, entries +0x78).
        assert bytes.fromhex("488B48600FB68154020000FEC83C17") in code, "loading_mgr+0x254 guard not found in code"
        assert bytes.fromhex("488B81A001000080B8DC03000000") in code, "self_transform+0x3DC guard not found in code"
        assert bytes.fromhex("488D5660488D4B60") in code, "ClientQuestManager+0x60 copyFrom not found in code"

        o_chr = find_unique(code, cva, "8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B7 41 70 66 89 85 D0 01 00 00 B9 FF FF 00 00")
        assert_writable(rip_rel(code, cva, o_chr + 2, 3, 7), "g_char_info_mgr")

        o_get_spos = find_unique(
            code, cva,
            "40 53 48 81 EC 80 00 00 00 8B 81 BC 00 00 00 48 8B DA C5 FB 10 81 B4 00 00 00 C5 FB 10 89 F0 00 00 00"
        )
        assert_in_code(cva + o_get_spos, "fn_transform_get_sector_pos")

        o_srv_s42 = find_unique(
            code, cva,
            "48 89 5C 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 D0 FE FF FF 48 81 EC 30 02 00 00 44 0F B6 E2 48 8B F9 45 33 ED 48 8D 54 24 58 E8 ?? ?? ?? ?? 90 B9 FB 01 00 00 65 48 8B 04 25 58 00"
        )
        assert_in_code(cva + o_srv_s42, "fn_server_transform_slot42")

        o_srv_tp = find_unique(
            code, cva,
            "48 89 5C 24 08 57 48 81 EC 20 01 00 00 C5 F8 29 B4 24 10 01 00 00 48 8B F9 4C 8B C2 48 8D 4C 24 30 C5 F8 28 F2 E8 ?? ?? ?? ??"
        )
        assert_in_code(cva + o_srv_tp, "fn_server_transform_tp_sector_pos")

        o_style_get = find_unique(
            code, cva,
            "C6 85 C8 00 00 00 26 4C 8D 85 C8 00 00 00 48 8D 55 00 48 8B 4E 20 E8 ?? ?? ?? ?? 48 8D 4D 00 E8 ?? ?? ?? ??"
        )
        assert_in_code(rip_rel(code, cva, o_style_get + 0x16, 1, 5), "fn_ui_style_get_property")
        assert_in_code(rip_rel(code, cva, o_style_get + 0x1F, 1, 5), "fn_ui_style_resolve_value")

        o_style_set = find_unique(
            code, cva,
            "48 8B 4B 20 84 C0 74 20 C6 44 24 78 00 C6 44 24 70 26 4C 8D 4C 24 78 4C 8D 44 24 30 48 8D 54 24 70 E8 ?? ?? ?? ?? EB 0F C6 44 24 78 26 48 8D 54 24 78 E8 ?? ?? ?? ??"
        )
        assert_in_code(rip_rel(code, cva, o_style_set + 0x21, 1, 5), "fn_ui_style_set_property_str")
        assert_in_code(rip_rel(code, cva, o_style_set + 0x32, 1, 5), "fn_ui_style_clear_property")

        o_npc_sched = find_unique(
            code, cva,
            "BB FF FF FF FF 48 8B 45 A0 3B C3 0F 45 D8 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 83 79 58 00 74"
        )
        assert_writable(rip_rel(code, cva, o_npc_sched + 16, 3, 7), "g_npc_schedule_info_mgr")

        o_gs = find_unique(
            code, cva,
            "48 85 FF 75 47 48 8B 58 20 48 8B 03 48 8B 88 A0 00 00 00 48 85 C9 74 06 48 39 79 08 75 2E 83 3D ?? ?? ?? ?? 00 74 25 48 8D 15 ?? ?? ?? ?? 48 8B 4B 08 E8 ?? ?? ?? ?? 84 C0 74 11 48 8B 4B 08 E8 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ??"
        )
        assert_writable(rip_rel(code, cva, o_gs + 0x27, 3, 7), "g_cpp_grayscale_flag_hash")
        assert_in_code(rip_rel(code, cva, o_gs + 0x32, 1, 5), "fn_ui_class_add")
        assert_in_code(rip_rel(code, cva, o_gs + 0x3F, 1, 5), "fn_ui_class_commit")
        assert_in_code(rip_rel(code, cva, o_gs + 0x47, 1, 5), "fn_ui_style_mark_dirty")

        # Verify hardcoded struct offsets used by undiscovered merchant category replacement:
        # WorldMapIcon+0xD8 (npc_schedule_idx), WorldMapIcon+0x1E6 (is_discovered), and UIMapTextureInfo+0x40 (image path str_idx).
        assert bytes.fromhex("8B9ED800000083FBFF") in code, "WorldMapIcon+0xD8 npc_schedule_idx offset not found in code"
        assert bytes.fromhex("80BFE60100000074") in code, "WorldMapIcon+0x1E6 is_discovered check not found in code"

        o_def_img = find_unique(
            code, cva,
            "48 C7 45 D0 00 00 00 00 48 8D 05 ?? ?? ?? ?? 48 89 45 D0 C6 45 D8 06 C6 45 D8 02 48 8D 4D D0 E8 ?? ?? ?? ?? 48 8D 4D D0 E8 ?? ?? ?? ?? 48 8D 4D D0 E8 ?? ?? ?? ?? 90 48 8B 07 48 8B CF FF 90 18 01 00 00 48 8D 55 D0 48 8B 88 A8 12 03 00 E8 ?? ?? ?? ?? 84 C0 74 25 48 8B 87 18 01 00 00 48 8B 48 20 C6 45 20 00 C6 45 28 26 4C 8D 4D 20 4C 8D 45 D0 48 8D 55 28 E8 ?? ?? ?? ?? 90 48 8D 4D D0 E8 ?? ?? ?? ??"
        )
        assert_writable(rip_rel(code, cva, o_def_img + 0x08, 3, 7), "g_empty_pa_str_buf")
        assert_in_code(rip_rel(code, cva, o_def_img + 0x1F, 1, 5), "fn_pa_str_assign")
        assert_in_code(rip_rel(code, cva, o_def_img + 0x28, 1, 5), "fn_pa_str_norm1")
        assert_in_code(rip_rel(code, cva, o_def_img + 0x31, 1, 5), "fn_pa_str_norm2")
        assert_in_code(rip_rel(code, cva, o_def_img + 0x80, 1, 5), "fn_pa_str_dtor")

        # 38. g_npc_info_mgr & g_shop_info_mgr + struct-offset assertions:
        # CharacterStaticInfo+0xA4 (npc_info_idx), NpcInfo+0x12 (shop_info_idx), NpcInfo+0x48 (localized role),
        # and NpcScheduleInfo+0x58 -> +0x78 (char_idx).
        o_npc_shop = find_unique(
            code, cva,
            "0F B7 B9 A4 00 00 00 8B D7 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 F7 41 18 00 02 00 00"
        )
        assert_writable(rip_rel(code, cva, o_npc_shop + 0x09, 3, 7), "g_npc_info_mgr")
        assert code[o_npc_shop + 0x6F : o_npc_shop + 0x73] == bytes.fromhex("0FB75112"), "NpcInfo+0x12 shop_info_idx offset mismatch"
        assert_writable(rip_rel(code, cva, o_npc_shop + 0x73, 3, 7), "g_shop_info_mgr")
        assert bytes.fromhex("488B41580FB75078") in code, "NpcScheduleInfo+0x58 -> +0x78 char_idx chain not found in code"
        assert bytes.fromhex("488B4948488B0133D2FF5008") in code, "NpcInfo+0x48 localized role ILocString chain not found in code"

        # Verify WorldMap tooltip mode +0xB5C = 0x0A and WorldMap+0x5E8 NPC/Node tooltip panel offsets
        # (+0xD0 npc_sched_idx, +0xD4 node_idx, +0x130 title, +0x160 body desc).
        assert bytes.fromhex("41C6865C0B00000A") in code, "WorldMap+0xB5C tooltip mode offset not found in code"
        assert bytes.fromhex("488B8FE8050000") in code, "WorldMap+0x5E8 NPC tooltip panel offset not found in code"
        assert bytes.fromhex("488B9E30010000") in code, "NpcTooltip+0x130 title element offset not found in code"
        assert bytes.fromhex("488B9E60010000") in code, "NpcTooltip+0x160 body desc element offset not found in code"

        # v1.5.0: Verify non-merchant '?' WorldMapIcon +0xDC (node_idx), NodeTooltip +0xD4 (node_idx),
        # NodeInfo +0x1A/+0xC8/+0x118/+0x138/+0x158/+0x178, UIMapTextureInfo +0xB8 (ILocString* name),
        # and ShopInfo +0x50/+0x58 stride 0x68 (+0x35 buyable, +0x36 sellable, +0x38 -> +0x50 item_idx).
        assert bytes.fromhex("410FB786DC000000") in code, "WorldMapIcon+0xDC node_idx offset not found in code"
        assert bytes.fromhex("668981D4000000") in code, "WorldMap+0x5E8 NodeTooltip+0xD4 node_idx offset not found in code"
        assert bytes.fromhex("6639411A") in code, "NodeInfo+0x1A parent_node_idx offset not found in code"
        assert bytes.fromhex("440FB7A2C8000000") in code, "NodeInfo+0xC8 icon_str_idx offset not found in code"
        assert bytes.fromhex("488B8918010000") in code, "NodeInfo+0x118 base name ILocString offset not found in code"
        assert bytes.fromhex("488B8938010000") in code, "NodeInfo+0x138 discovered name ILocString offset not found in code"
        assert bytes.fromhex("488B8958010000") in code, "NodeInfo+0x158 base desc ILocString offset not found in code"
        assert bytes.fromhex("488B8978010000") in code, "NodeInfo+0x178 discovered desc ILocString offset not found in code"
        assert bytes.fromhex("488B89B8000000") in code, "UIMapTextureInfo+0xB8 localized name ILocString offset not found in code"
        assert bytes.fromhex("488B79508B4158486BC868") in code, "ShopInfo+0x50/+0x58 stride 0x68 not found in code"
        assert bytes.fromhex("807F36007410488B473880787800750666395850") in code, "ShopItemEntry+0x36/+0x38->+0x50/+0x78 not found in code"
        assert bytes.fromhex("41807F35007410498B473880787800750666395850") in code, "ShopItemEntry+0x35/+0x38->+0x50/+0x78 not found in code"

        # Verify WorldMap cursor world coordinates (+0xAF0 x, +0xAF4 z) and zoom scale (+0xB00) in hit-test 0x140FF4D41.
        assert bytes.fromhex("C4C17A1087F00A0000") in code, "WorldMap+0xAF0 cursor_world_x offset not found in code"
        assert bytes.fromhex("C4C17A1087F40A0000") in code, "WorldMap+0xAF4 cursor_world_z offset not found in code"
        assert bytes.fromhex("C4C16A59B7000B0000") in code, "WorldMap+0xB00 zoom_scale offset not found in code"

        # Verify WorldMap camera focus / center-on-position function (0x140FEE010).
        o_wm_focus = find_unique(
            code, cva,
            "48 89 5C 24 10 57 48 83 EC 20 C5 FA 10 02 C5 FA 10 4A 08 C5 FA 11 44 24 30 C5 FA 10 81 B8 0A 00 00"
        )
        assert_in_code(cva + o_wm_focus, "fn_wm_focus_world_pos")

    def test_questhelper_source_contains_zero_code_patching_apis():
        forbidden = (
            "VirtualProtect",
            "VirtualProtectEx",
            "NtProtectVirtualMemory",
            "WriteProcessMemory",
            "MH_CreateHook",
            "DetourAttach",
        )
        src_dir = os.path.join(repo_root, "src", "questhelper")
        for root, _, files in os.walk(src_dir):
            for fn in files:
                if fn.endswith((".cpp", ".h")):
                    with open(os.path.join(root, fn), "r", encoding="utf-8", errors="ignore") as sf:
                        txt = sf.read()
                    for tok in forbidden:
                        assert tok not in txt, f"Forbidden API '{tok}' found in {fn}"

    def test_questhelper_asi_static_crt_and_safe_load_unload():
        asi_path = os.path.join(dist_dir, "NaxQuestHelper.asi")
        assert os.path.exists(asi_path), f"Built ASI not found: {asi_path}"
        imports = load_pe_import_dlls(asi_path)
        for bad_prefix in ("msvcp", "vcruntime", "ucrtbase"):
            offenders = [d for d in imports if d.startswith(bad_prefix)]
            assert not offenders, f"Dynamic CRT dependency {offenders} found in NaxQuestHelper.asi"

        with tempfile.TemporaryDirectory(prefix="nax_qh_probe_") as td:
            isolated = os.path.join(td, "NaxQuestHelper.asi")
            shutil.copy2(asi_path, isolated)
            probe = (
                "import ctypes, time; "
                "k32 = ctypes.windll.kernel32; "
                "k32.LoadLibraryW.argtypes = [ctypes.c_wchar_p]; "
                "k32.LoadLibraryW.restype = ctypes.c_void_p; "
                "k32.FreeLibrary.argtypes = [ctypes.c_void_p]; "
                "k32.FreeLibrary.restype = ctypes.c_int; "
                f"h = k32.LoadLibraryW(r'{isolated}'); "
                "assert h, 'LoadLibraryW failed'; "
                "t0 = time.monotonic(); "
                "assert k32.FreeLibrary(h) != 0; "
                "elapsed = time.monotonic() - t0; "
                "assert elapsed < 0.5, f'FreeLibrary stalled for {elapsed:.3f}s'; "
                "print(f'OK {elapsed:.4f}s')"
            )
            res = subprocess.run([sys.executable, "-c", probe], capture_output=True, text=True, timeout=15)
            assert res.returncode == 0, f"ASI probe failed (rc={res.returncode}): {res.stdout} {res.stderr}"

    check("l10n_and_quest_info_manager_aobs_resolve_uniquely", test_l10n_and_quest_info_manager_aobs_resolve_uniquely)
    check("native_pin_marker_create_and_remove_aobs_and_abi_verified", test_native_pin_marker_create_and_remove_aobs_and_abi_verified)
    check("server_timer_dispatch_and_remaining_aobs_resolve_uniquely", test_server_timer_dispatch_and_remaining_aobs_resolve_uniquely)
    check("questhelper_source_contains_zero_code_patching_apis", test_questhelper_source_contains_zero_code_patching_apis)
    check("questhelper_asi_static_crt_and_safe_load_unload", test_questhelper_asi_static_crt_and_safe_load_unload)

    print(f"\nNax-QuestHelper offline binary checks: {passed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("Usage: verify_questhelper_aobs.py <path-to-CrimsonDesert.exe>")
        sys.exit(2)
    sys.exit(run_all(sys.argv[1]))

cmake_minimum_required(VERSION 3.24)
cmake_policy(SET CMP0091 NEW)
project(NaxQuestHelper LANGUAGES CXX ASM_MASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT MSVC)
    message(FATAL_ERROR "NaxQuestHelper targets Windows x64 with MSVC.")
endif()

add_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->
    $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

# Lightweight System32 winmm.dll proxy + ASI loader
add_library(winmm SHARED
    src/loader/winmm_proxy.cpp
    src/loader/winmm_stubs.asm
    src/loader/winmm.def
)
target_link_options(winmm PRIVATE $<$<CONFIG:Release>:/DEBUG:NONE /OPT:REF /OPT:ICF>)

# Pure logic library shared between NaxQuestHelper.asi and native unit tests
add_library(nax_questhelper_core STATIC
    src/common/aob_scanner.cpp
    src/common/logger.cpp
    src/common/ui_sound.cpp
    src/questhelper/qh_config.cpp
    src/questhelper/qh_model.cpp
)
target_include_directories(nax_questhelper_core PUBLIC src/questhelper src/common)

# Standalone ASI plugin: NaxQuestHelper.asi
add_library(NaxQuestHelper SHARED
    src/questhelper/qh_game_api.cpp
    src/questhelper/qh_fluent_renderer.cpp
    src/questhelper/qh_cmm_bridge.cpp
    src/questhelper/qh_overlay.cpp
    src/questhelper/qh_dllmain.cpp
)
target_link_libraries(NaxQuestHelper PRIVATE nax_questhelper_core user32 gdi32 d2d1 dwrite dwmapi)
target_include_directories(NaxQuestHelper PRIVATE src/questhelper src/common)
set_target_properties(NaxQuestHelper PROPERTIES
    OUTPUT_NAME "NaxQuestHelper"
    SUFFIX ".asi"
)
target_link_options(NaxQuestHelper PRIVATE $<$<CONFIG:Release>:/DEBUG:NONE /OPT:REF /OPT:ICF>)

# Native C++ unit test executable (Nax-QuestHelper)
add_executable(nax_questhelper_tests
    tests/test_questhelper.cpp
)
target_link_libraries(nax_questhelper_tests PRIVATE nax_questhelper_core)
target_include_directories(nax_questhelper_tests PRIVATE src/questhelper src/common)

cmake_minimum_required(VERSION 3.25)
project(EggOfTime C)

if(NOT VITA)
    message(FATAL_ERROR
        "Egg of Time is exclusive to PlayStation Vita. "
        "Configure with -DCMAKE_TOOLCHAIN_FILE=$ENV{VITASDK}/share/vita.toolchain.cmake")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_VIDEO OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
option(EGG_VITA_STACK_USAGE "Emit .su stack usage files on Vita" OFF)
option(EGG_RUNTIME_LIB_ONLY "Build only static runtime + SDL3 libraries for Vita Builder Kit (no ROM needed)" OFF)
set(EGG_VERSION "dev" CACHE STRING "Version of this build")

include(FetchContent)
FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz
    URL_HASH SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3)
FetchContent_MakeAvailable(SDL3)

set(RUNTIME_SOURCES
    runtime/main.c
    runtime/strips.c
    runtime/boot.c
    runtime/controls.c
    runtime/cpu.c
    runtime/display.c
    runtime/game_build.c
    runtime/gfx_font.c
    runtime/minimap.c
    runtime/gfx_rom.c
    runtime/card.c
    runtime/cheats.c
    runtime/code_hint.c
    runtime/gx.c
    runtime/hle_nitro.c
    runtime/hw.c
    runtime/inflate.c
    runtime/memory.c
    runtime/patches.c
    runtime/pxi.c
    runtime/rt_dispatch.c
    runtime/sched.c
    runtime/snd.c
    runtime/spu.c
    runtime/state.c
    runtime/resume.c
    runtime/resume_files.c
    runtime/ui_panel.c
    runtime/battle_list.c
    runtime/auto_battle.c
    runtime/shop_list.c
    runtime/equip_list.c
    runtime/game_list.c
    runtime/extras_list.c
    runtime/touch_menu.c
    runtime/screen_fit.c
    runtime/battle_ui.c
    runtime/steam_edges.c
    runtime/steam_text.c
    runtime/system_menu.c
    runtime/selftest.c
    runtime/single_screen.c
    runtime/thread.c
    runtime/ui_buttons.c
    runtime/ui_font.c
    runtime/ui_text.c
    runtime/video.c
    runtime/vita_gxm.c
    runtime/vita_prof.c
    runtime/widescreen.c
    runtime/movie_theater.c)

add_library(egg_warnings INTERFACE)
target_compile_options(egg_warnings INTERFACE
    -Wall -Wextra -Wformat=2 -Wno-unused-parameter -fwrapv)

if(EGG_RUNTIME_LIB_ONLY)
    add_library(eggoftime_runtime STATIC ${RUNTIME_SOURCES})
    target_compile_definitions(eggoftime_runtime PRIVATE
        EGG_SINGLE_SCREEN=1
        EGG_VITA=1
        EGG_VERSION="${EGG_VERSION}")
    target_compile_options(eggoftime_runtime PRIVATE
        -O2 -g -DNDEBUG -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard
        -ffunction-sections -fdata-sections -fno-strict-aliasing
        $<$<BOOL:${EGG_VITA_STACK_USAGE}>:-fstack-usage>)
    set_source_files_properties(
        runtime/video.c runtime/spu.c runtime/vita_gxm.c runtime/hle_nitro.c
        PROPERTIES COMPILE_OPTIONS "-O3;-ftree-vectorize;-DNDEBUG")
    target_link_libraries(eggoftime_runtime PRIVATE egg_warnings SDL3::SDL3)
    return()
endif()

add_executable(eggoftime ${RUNTIME_SOURCES})
target_compile_definitions(eggoftime PRIVATE
    EGG_SINGLE_SCREEN=1
    EGG_VITA=1
    EGG_VERSION="${EGG_VERSION}")
target_compile_options(eggoftime PRIVATE
    -O2 -g -DNDEBUG -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard
    -ffunction-sections -fdata-sections -fno-strict-aliasing
    $<$<BOOL:${EGG_VITA_STACK_USAGE}>:-fstack-usage>)
target_link_options(eggoftime PRIVATE -Wl,--gc-sections)
# Keep Segment 1 at 0x82030000 so vita-elf-create's ~0xa2c SCE metadata appended
# to Segment 0 does not collide with 0x82020000 (which crashes vita-elf-create 0xc0000374).
target_link_options(eggoftime PRIVATE -Wl,--section-start=.init_array=0x82030000)
set_source_files_properties(
    runtime/video.c runtime/spu.c runtime/vita_gxm.c runtime/hle_nitro.c
    PROPERTIES COMPILE_OPTIONS "-O3;-ftree-vectorize;-DNDEBUG")

target_link_libraries(eggoftime PRIVATE
    egg_warnings
    SDL3::SDL3
    SceGxm_stub SceDisplay_stub SceKernelDmacMgr_stub ScePower_stub
    SceCommonDialog_stub SceCtrl_stub SceTouch_stub SceAudio_stub SceAudioIn_stub
    m)

set(_saved_prog_mode "${CMAKE_FIND_ROOT_PATH_MODE_PROGRAM}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM "${_saved_prog_mode}")

# Recompiled game code from the dsd ROM extraction (extract-eu/ + config/).
set(EGG_EXTRACT "${CMAKE_CURRENT_SOURCE_DIR}/extract-eu" CACHE PATH "dsd extraction of the ROM to recompile")
set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(RECOMP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tools/recomp)
file(GLOB_RECURSE RECOMP_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/config/*.txt)
file(GLOB RECOMP_INPUTS ${RECOMP_DIR}/*.py ${RECOMP_DIR}/*.txt)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${RECOMP_INPUTS} ${RECOMP_CONFIG})
execute_process(
    COMMAND ${Python3_EXECUTABLE} -I ${RECOMP_DIR}/recomp.py ${CMAKE_CURRENT_SOURCE_DIR} ${GEN_DIR} --extract ${EGG_EXTRACT}
    RESULT_VARIABLE recomp_result)
if(NOT recomp_result EQUAL 0)
    message(FATAL_ERROR "recompiler failed")
endif()
include(${GEN_DIR}/sources.cmake)

add_library(egg_vita_game OBJECT ${GEN_SOURCES})
target_include_directories(egg_vita_game PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime ${GEN_DIR})
target_compile_definitions(egg_vita_game PRIVATE RT_GAME_LIB EGG_SINGLE_SCREEN=1 EGG_VITA=1)
target_compile_options(egg_vita_game PRIVATE
    -O2 -g -DNDEBUG -w -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard
    -ffunction-sections -fdata-sections -fno-strict-aliasing -fwrapv
    $<$<BOOL:${EGG_VITA_STACK_USAGE}>:-fstack-usage>)
target_sources(eggoftime PRIVATE $<TARGET_OBJECTS:egg_vita_game>)
target_link_options(eggoftime PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/eggoftime.map")

include("${VITASDK}/share/vita.cmake" REQUIRED)
vita_create_self(eggoftime.self eggoftime)
set(VITA_MKSFOEX_FLAGS "-d ATTRIBUTE2=12" CACHE STRING "vita-mksfoex flags" FORCE)

set(VITA_LIVEAREA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/res/vita/sce_sys")
set(VITA_LIVEAREA_FILES
    "${VITA_LIVEAREA_DIR}/icon0.png"
    "${VITA_LIVEAREA_DIR}/pic0.png"
    "${VITA_LIVEAREA_DIR}/livearea/contents/bg0.png"
    "${VITA_LIVEAREA_DIR}/livearea/contents/startup.png"
    "${VITA_LIVEAREA_DIR}/livearea/contents/template.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${VITA_LIVEAREA_FILES})
file(COPY "${VITA_LIVEAREA_DIR}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
set(_vita_pack_flags
    "-a sce_sys/icon0.png=sce_sys/icon0.png -a sce_sys/pic0.png=sce_sys/pic0.png -a sce_sys/livearea/contents/bg0.png=sce_sys/livearea/contents/bg0.png -a sce_sys/livearea/contents/startup.png=sce_sys/livearea/contents/startup.png -a sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml")

# Keep fonts available when Steam text is installed later under ux0:data.
foreach(asset IN ITEMS ja.otf ko.otf zh-Hans.otf zh-Hant.otf OFL.txt
                       ja.bin ko.bin zh-Hans.bin zh-Hant.bin Pixel-Licenses.txt)
    set(font_src "${CMAKE_CURRENT_SOURCE_DIR}/res/vita/fonts/${asset}")
    configure_file("${font_src}" "fonts/${asset}" COPYONLY)
    set_property(TARGET eggoftime APPEND PROPERTY LINK_DEPENDS "${font_src}")
    string(APPEND _vita_pack_flags " -a fonts/${asset}=fonts/${asset}")
endforeach()

set(EGG_VITA_STEAM_RESOURCES "" CACHE FILEPATH "Optional trimmed Steam resources.bin packaged as app0:resources.bin")
if(EGG_VITA_STEAM_RESOURCES AND EXISTS "${EGG_VITA_STEAM_RESOURCES}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${EGG_VITA_STEAM_RESOURCES}")
    configure_file("${EGG_VITA_STEAM_RESOURCES}" "${CMAKE_CURRENT_BINARY_DIR}/resources.bin" COPYONLY)
    set(_vita_pack_flags "${_vita_pack_flags} -a resources.bin=resources.bin")
    message(STATUS "Vita VPK: bundling app0:resources.bin from ${EGG_VITA_STEAM_RESOURCES}")
endif()
set(VITA_PACK_VPK_FLAGS "${_vita_pack_flags}" CACHE STRING "vita-pack-vpk flags" FORCE)

vita_create_vpk(eggoftime.vpk EGGT00001 eggoftime.self
    VERSION 01.00 NAME "Egg of Time")

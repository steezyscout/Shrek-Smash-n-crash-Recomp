# SnC PC port, phase 1: the recompiled game (DolRecomp C backend) + our runtime.
#   source toolchain/env.sh
#   cmake -S port -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
# The generated C comes from the player's own main.dol (port/recompile.sh); it is never committed or shipped.
cmake_minimum_required(VERSION 3.25)
project(snc_pc C CXX)

set(CMAKE_C_STANDARD 11)
# Calling convention of the chunk functions (DolRecomp emitter: DOLRECOMP_CHUNK_CC); every target that declares or
# calls them must agree, so it is set for all. Tried __attribute__((preserve_none)) (no registers saved per chunk
# call): the chunk prologues shrink, but ctx and field addresses then live in stack slots across calls (7x more
# stack references in the skinning loop), so the plain C convention is kept.
set(SNC_CHUNK_CC "" CACHE STRING "calling convention attribute of the chunk functions (experiments)")
add_compile_definitions("DOLRECOMP_CHUNK_CC=${SNC_CHUNK_CC}")
# Target CPU: x86-64-v3 (Haswell / Zen and newer: MOVBE fuses the big-endian loads / stores with their byte swap,
# BMI1/2 and LZCNT serve rlwinm / cntlzw ...): race segment -7% without PGO (6.03 -> 5.62 s), same results. Empty =
# the x86-64 baseline (older CPUs). No floating-point contraction anywhere: with FMA available the renderer's own
# arithmetic would otherwise be fused (the exact stock check saw 46 frames differ; the game's RAM did not).
set(SNC_ARCH "x86-64-v3" CACHE STRING "-march for every target (empty: baseline x86-64)")
if(SNC_ARCH)
    add_compile_options("-march=${SNC_ARCH}")
endif()
add_compile_options(-ffp-contract=off)
set(SNC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(DOLRECOMP "${SNC_ROOT}/thirdparty/DolRecomp")
set(SNC_GENERATED "${SNC_ROOT}/trial/dolrecomp/generated" CACHE PATH "DolRecomp output directory")

# DolRecomp's CPU core (state, memory, float / paired-single helpers), GPL-3.
add_library(dr_cpu STATIC "${DOLRECOMP}/src/cpu/cpu.c")
target_include_directories(dr_cpu PUBLIC "${DOLRECOMP}/src")
target_compile_options(dr_cpu PRIVATE -O2 -w -mfma -ffp-contract=off)
# the prebuilt objects the patchers ship carry no path of the build PC (debug line tables, __FILE__): paths under
# snc_pc are written relative to it (2026-12-06, public release)
get_filename_component(SNC_ROOT_ABS "${SNC_ROOT}" ABSOLUTE)
set(SNC_PREFIX_MAP "-ffile-prefix-map=${SNC_ROOT_ABS}/=")
target_compile_options(dr_cpu PRIVATE ${SNC_PREFIX_MAP})

# The recompiled game: one object per 16 KB chunk of guest code.
file(GLOB SNC_CHUNKS CONFIGURE_DEPENDS "${SNC_GENERATED}/chunks/*.c")
add_library(snc_game STATIC ${SNC_CHUNKS})
target_link_libraries(snc_game PUBLIC dr_cpu)
target_include_directories(snc_game PUBLIC "${SNC_GENERATED}")
set(SNC_GAME_OPT "-O2" CACHE STRING "optimisation level of the recompiled game code")
target_compile_options(snc_game PRIVATE ${SNC_GAME_OPT} -gline-tables-only -w -fno-strict-aliasing -mfma -ffp-contract=off)
# extra flags for all chunks (compile-time experiments)
set(SNC_CHUNK_FLAGS "" CACHE STRING "extra compile flags for the recompiled game code")
if(SNC_CHUNK_FLAGS)
    target_compile_options(snc_game PRIVATE "SHELL:${SNC_CHUNK_FLAGS}")
endif()
# Compile time (PC_PORT_PLAN.md "BUILD TIME"): on some chunks LLVM's register coalescer is close to quadratic and
# memory bound (chunk_0105 alone: 10.6 of 18.7 s; with 16 compiles at once ~100 s). Without it the code is worse
# (objects up to +20%; ALL chunks without it: the game ran 77% slower), so it is off only for chunks that are slow to
# compile (>= 25 s in a 16-job build) AND cold in play (< 0.05% of the samples of SNC_PROF=1 runs: Time Trial race2,
# boot + menus, an 8-racer race; together 0.16%; tools/chunkprof.py). Names are chunk files without .c; a name that
# no longer exists after a re-chunking is just ignored. A plain list (not a cache entry), so edits reach every build.
option(SNC_NOJOIN "compile the cold, slow-to-compile chunks without the register coalescer" ON)
set(SNC_NOJOIN_CHUNKS
    chunk_0007_text1_8001B4C0 chunk_0013_text1_800334C0 chunk_0014_text1_800374C0 chunk_0086_text1_801574C0
    chunk_0101_text1_801934C0 chunk_0102_text1_801974C0 chunk_0103_text1_8019B4C0 chunk_0105_text1_801A34C0
    chunk_0106_text1_801A74C0 chunk_0107_text1_801AB4C0 chunk_0108_text1_801AF4C0 chunk_0114_text1_801C74C0
    chunk_0117_text1_801D34C0 chunk_0119_text1_801DB4C0 chunk_0137_text1_802234C0)
if(SNC_NOJOIN)
    foreach(_c IN LISTS SNC_CHUNKS)
        get_filename_component(_n "${_c}" NAME_WE)
        if(_n IN_LIST SNC_NOJOIN_CHUNKS)
            set_source_files_properties("${_c}" PROPERTIES COMPILE_OPTIONS "-mllvm;-join-liveintervals=false")
        endif()
    endforeach()
endif()
# inline guest-RAM fast paths for loads / stores (runtime/snc_cpu.h)
target_include_directories(snc_game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime")
target_compile_definitions(snc_game PRIVATE "DOLRECOMP_CPU_HEADER=\"snc_cpu.h\"")
# Nesting of direct chunk calls before a call falls back to the dispatcher: high enough that it never happens in
# play (a fallback is a dispatcher round trip at a point that depends on how the code is split into chunks); the
# harness gets a big stack for it (below).
add_compile_definitions(DOLRECOMP_C_MAX_CALL_DEPTH=1024)
# ... or, with DolRecomp's SnC emitter option, the host stack itself: a call falls back when less than 8 MB of the
# 256 MB are left (harness.c / prof.c snc_stack_floor_init): one compare per chunk call instead of a global counter.
add_compile_definitions(DOLRECOMP_C_STACK_FLOOR)
# netplay design study (PC_PORT_PLAN.md 7.7b): the debug build's extra hooks / frame-timed scripts reach
# port/runtime/netx.c only with -DSNC_NETX=ON (build_dbg; trial/netx_build.sh). OFF leaves machine.c / input.c as
# the speed profile saw them.
# FAST FLOAT (runtime/snc_cpu.h SNC_FF): the rare-case exactness checks of the float helpers left out (user
# 2026-11-23: RAM need not match the GameCube, the physics must act the same; checked per tick with
# trial/tools_local/physcheck.sh)
option(SNC_FASTFLOAT "float helpers without the PowerPC edge-case checks" ON)
if(SNC_FASTFLOAT)
    add_compile_definitions(SNC_FASTFLOAT)
endif()
option(SNC_NETX "netplay design study hooks (debug build only)" OFF)
if(SNC_NETX)
    add_compile_definitions(SNC_NETX_STUDY)
endif()

# Runtime + test harness. SNC_PLAYER=ON: the build the ISO patcher makes (tools/make_patcher.py) - no online lobby
# (online.c), no SnC tool (tool*.c, overlay.cpp, Dear ImGui): runtime/player_stubs.c stands in for their entry points.
option(SNC_PLAYER "player build: no online lobby, no SnC tool" OFF)
# SNC_ONLINE=ON (with SNC_PLAYER): the ONLINE player build (tools/make_patcher.py --online): the lobby too
option(SNC_ONLINE "player build with the online lobby" OFF)
set(SNC_IMGUI ${SNC_ROOT}/thirdparty/imgui/imgui.cpp ${SNC_ROOT}/thirdparty/imgui/imgui_draw.cpp
    ${SNC_ROOT}/thirdparty/imgui/imgui_tables.cpp ${SNC_ROOT}/thirdparty/imgui/imgui_widgets.cpp
    ${SNC_ROOT}/thirdparty/imgui/backends/imgui_impl_sdl3.cpp ${SNC_ROOT}/thirdparty/imgui/backends/imgui_impl_opengl3.cpp)
set(SNC_TOOL_SRC runtime/tool.c runtime/colcheck.c runtime/tool_world.c runtime/tool_hud.c runtime/tool_game.c runtime/tool_photo.c
    runtime/overlay.cpp)
if(SNC_PLAYER)
    # the SnC tool comes as a drop-in mod (toolapi.h): toolhost.c loads snc_tool.dll from mods/<folder>/
    set(SNC_EXTRA_SRC runtime/player_stubs.c runtime/toolhost.c)
    if(SNC_ONLINE)
        list(APPEND SNC_EXTRA_SRC runtime/online.c)
    endif()
else()
    # the tool built in; Dear ImGui (v1.91.8, MIT): the SnC tool panel (overlay.cpp)
    set(SNC_EXTRA_SRC runtime/online.c ${SNC_TOOL_SRC} ${SNC_IMGUI})
endif()
add_executable(snc_harness runtime/guest.c runtime/machine.c runtime/hw.c runtime/dsp.c runtime/exi.c runtime/di.c runtime/vi.c runtime/ai.c runtime/gx.c runtime/gfx_vtx.c runtime/gfx_tex.c runtime/gfx_gl.c runtime/gfx_queue.c runtime/thp.c runtime/hle.c runtime/natom.c runtime/nvis.c runtime/natdraw.c runtime/natlight.c runtime/nfx.c runtime/natpart.c runtime/natsort.c runtime/natpq.c runtime/natframe.c runtime/watchdog.c runtime/skin.c runtime/texpack.c runtime/nmodel.c runtime/hats.c runtime/registry.c runtime/behaviours.c runtime/mods.c runtime/quickrace.c runtime/itemodds.c runtime/ailoop.c runtime/aigate.c runtime/botroute.c runtime/botloop.c runtime/botloose.c runtime/packsizes.c runtime/smooth.c runtime/respawn.c runtime/surfaces.c runtime/logiclog.c runtime/settings.c runtime/ui.c runtime/ui_draw.c runtime/ui_page.c runtime/si.c runtime/input.c runtime/ax.c runtime/audio.c runtime/snap.c runtime/prof.c runtime/netx.c runtime/net.c runtime/netsock.c runtime/netmgr.c
    runtime/views.c runtime/harness.c ${SNC_EXTRA_SRC})
if(SNC_PLAYER)
    target_compile_definitions(snc_harness PRIVATE SNC_PLAYER)
    if(SNC_ONLINE)
        target_compile_definitions(snc_harness PRIVATE SNC_ONLINE)
    endif()
endif()
target_link_libraries(snc_harness PRIVATE snc_game)
target_include_directories(snc_harness PRIVATE runtime "${SNC_GENERATED}" "${SNC_ROOT}/thirdparty/imgui")
target_compile_options(snc_harness PRIVATE -O2 -Wall -gline-tables-only ${SNC_PREFIX_MAP})
set_source_files_properties(runtime/overlay.cpp PROPERTIES COMPILE_OPTIONS "-std=c++17")
set(SDL3_DIR "${SNC_ROOT}/toolchain/SDL3-3.4.20/x86_64-w64-mingw32")
target_include_directories(snc_harness PRIVATE "${SDL3_DIR}/include")
target_link_libraries(snc_harness PRIVATE "${SDL3_DIR}/lib/libSDL3.dll.a")
target_link_options(snc_harness PRIVATE -static-libgcc -static-libstdc++ "-Wl,-Map=${CMAKE_BINARY_DIR}/snc_harness.map"
                    "-Wl,--stack,268435456")    # 256 MB reserved for the game thread's nested chunk calls
target_link_libraries(snc_harness PRIVATE winmm psapi gdi32 ws2_32 cabinet imm32 opengl32)
add_custom_command(TARGET snc_harness POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                   "${SDL3_DIR}/bin/SDL3.dll" "$<TARGET_FILE_DIR:snc_harness>")

# The SnC tool as a drop-in mod for the (offline) player build: snc_tool.dll, put into mods/<folder>/ next to the game
# (toolapi.h). Everything of the program it uses comes through snc_tool_init (runtime/tool_dll.c, tool_dll.h).
if(SNC_PLAYER AND NOT SNC_ONLINE)
    add_library(snc_tool SHARED ${SNC_TOOL_SRC} runtime/tool_dll.c ${SNC_IMGUI})
    set_target_properties(snc_tool PROPERTIES PREFIX "" OUTPUT_NAME snc_tool)
    target_compile_definitions(snc_tool PRIVATE SNC_TOOL_DLL SNC_PLAYER)
    target_compile_options(snc_tool PRIVATE -O2 -Wall -gline-tables-only ${SNC_PREFIX_MAP} "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/runtime/tool_dll.h\"")
    target_include_directories(snc_tool PRIVATE runtime "${SNC_GENERATED}" "${DOLRECOMP}/src" "${SNC_ROOT}/thirdparty/imgui"
                               "${SDL3_DIR}/include")
    target_link_libraries(snc_tool PRIVATE "${SDL3_DIR}/lib/libSDL3.dll.a" opengl32 imm32 gdi32)
    target_link_options(snc_tool PRIVATE -static-libgcc -static-libstdc++)
endif()

# Profile-guided optimisation: -DSNC_PGO=gen builds an instrumented harness (own build folder, e.g. build_pgo); run
# it on representative play (LLVM_PROFILE_FILE=...%p.profraw), merge with llvm-profdata into trial/snc.profdata,
# then build normally with -DSNC_PGO=use. Clang then lays out the huge generated functions by real branch
# frequencies (hot paths straight, slow paths out of the way).
set(SNC_PGO "" CACHE STRING "PGO mode: empty, gen or use")
set(SNC_PGO_DATA "${SNC_ROOT}/trial/snc.profdata" CACHE FILEPATH "merged PGO profile")
if(SNC_PGO STREQUAL "gen")
    foreach(t dr_cpu snc_game snc_harness)
        target_compile_options(${t} PRIVATE -fprofile-instr-generate)
    endforeach()
    target_link_options(snc_harness PRIVATE -fprofile-instr-generate)
elseif(SNC_PGO STREQUAL "use")
    foreach(t dr_cpu snc_game snc_harness)
        target_compile_options(${t} PRIVATE "-fprofile-instr-use=${SNC_PGO_DATA}" -Wno-profile-instr-unprofiled
                               -Wno-profile-instr-out-of-date -Wno-backend-plugin)
        get_target_property(srcs ${t} SOURCES)
        set_property(SOURCE ${srcs} TARGET_DIRECTORY ${t} APPEND PROPERTY OBJECT_DEPENDS "${SNC_PGO_DATA}")
    endforeach()
endif()
# the native THP decoder repeats the game's fused paired-single ops with fmaf: hardware FMA, no other contraction
set_source_files_properties(runtime/thp.c PROPERTIES COMPILE_OPTIONS "-mfma;-ffp-contract=off")
# the native guest routines must compute exactly as the generated code (same fma, no other contraction)
set_source_files_properties(runtime/hle.c PROPERTIES COMPILE_OPTIONS "-mfma;-ffp-contract=off")
set_source_files_properties(runtime/natom.c runtime/skin.c runtime/nvis.c PROPERTIES COMPILE_OPTIONS "-mfma;-ffp-contract=off")

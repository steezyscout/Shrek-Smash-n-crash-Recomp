# SnC Track Editor (snc_pc/docs/LEVEL_EDITOR_PLAN.md): a separate program - SDL3 + OpenGL 3.3 + Dear ImGui, the same
# toolchain and libraries as the port. It ships with none of the game's files: "Get game assets" reads the player's
# own patched PC port (tools/assetcache.py).
#   source toolchain/env.sh
#   cmake -S editor -B build_editor -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build_editor
cmake_minimum_required(VERSION 3.25)
project(snc_editor C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 11)
set(SNC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(IMGUI "${SNC_ROOT}/thirdparty/imgui")
set(SNC_SDL3_DIR "${SNC_ROOT}/toolchain/SDL3-3.4.20/x86_64-w64-mingw32" CACHE PATH "the SDL3 mingw package (x86_64)")
set(SDL3_DIR "${SNC_SDL3_DIR}")

add_executable(snc_editor WIN32
    src/main.cpp
    "${SNC_ROOT}/port/runtime/colcheck.c"          # the SnC tool's collision checks (shared, LEVEL_EDITOR_PLAN 4.8)
    "${IMGUI}/imgui.cpp" "${IMGUI}/imgui_draw.cpp" "${IMGUI}/imgui_tables.cpp" "${IMGUI}/imgui_widgets.cpp"
    "${IMGUI}/backends/imgui_impl_sdl3.cpp" "${IMGUI}/backends/imgui_impl_opengl3.cpp")
target_include_directories(snc_editor PRIVATE src "${IMGUI}" "${IMGUI}/backends" "${SDL3_DIR}/include" "${SNC_ROOT}/port/runtime")
# where a development build finds tools/assetcache.py and the other scripts. The download (tools/make_editor_zip.py)
# is built with -DSNC_EDITOR_DEV_SRC= (empty): it runs python/python.exe and scripts/ beside the program instead, and
# carries no folder of the PC it was built on (nor does its debug info: -ffile-prefix-map).
set(SNC_EDITOR_DEV_SRC "${CMAKE_CURRENT_SOURCE_DIR}" CACHE STRING "the editor's source folder for a development build")
target_compile_definitions(snc_editor PRIVATE "SNC_EDITOR_SRC=\"${SNC_EDITOR_DEV_SRC}\"")
get_filename_component(SNC_ROOT_ABS "${SNC_ROOT}" ABSOLUTE)
target_compile_options(snc_editor PRIVATE -O2 -Wall "-ffile-prefix-map=${SNC_ROOT_ABS}/=")
target_link_libraries(snc_editor PRIVATE "${SDL3_DIR}/lib/libSDL3.dll.a" opengl32 imm32)
target_link_options(snc_editor PRIVATE -static-libgcc -static-libstdc++)
add_custom_command(TARGET snc_editor POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                   "${SDL3_DIR}/bin/SDL3.dll" "$<TARGET_FILE_DIR:snc_editor>")

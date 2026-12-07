cmake_minimum_required(VERSION 3.24)
project(LlamasoftJaguar VERSION 0.1.0 LANGUAGES C CXX)
if(WIN32)
  enable_language(RC)
elseif(APPLE)
  enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# SDL3, static (same source tree as the ST ports: 3.4.16).
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(TEMPEST_SDL_SOURCE_DIR "${CMAKE_SOURCE_DIR}/third_party/SDL" CACHE PATH "SDL3 source directory")
add_subdirectory("${TEMPEST_SDL_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/sdl" EXCLUDE_FROM_ALL)
if(APPLE)
  add_library(macos_dock_identity STATIC src/macos_dock_identity.mm)
  target_link_libraries(macos_dock_identity PUBLIC SDL3::SDL3-static)
else()
  add_library(macos_dock_identity INTERFACE)
endif()
include(cmake/Tempest3k.cmake)
option(TEMPEST_T3K_ONLY "Build only native Tempest 3000" OFF)
if(TEMPEST_T3K_ONLY)
  return()
endif()

# The Virtual Jaguar core (our local branch llamasoft-jaguar), built by its own CMake module.
set(VJ_LTO_ENABLED OFF)
function(vj_optimise target)
endfunction()
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/third_party/virtualjaguar/app/cmake")
include(VJCore)
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
  target_compile_options(vj_core PRIVATE -w)
  target_compile_options(vj_libchdr PRIVATE -w)
endif()

add_executable(t2k src/main.cpp src/atomic_file.cpp src/host.cpp src/settings.cpp src/volume.cpp src/audio_pace.cpp src/runlog.cpp src/t2k.cpp src/menu.cpp src/pixfont.cpp src/t2k_menu.cpp src/controls.cpp src/pads.cpp src/traps.cpp src/gpulog.cpp src/jagsurvey.cpp src/remaster.cpp src/perf.cpp src/xbr.cpp src/crt.cpp src/crt_menu.cpp src/t2k_native/collie.cpp src/t2k_native/flipper.cpp src/t2k_native/oracle.cpp)
target_link_libraries(t2k PRIVATE vj_core SDL3::SDL3-static macos_dock_identity)
target_compile_definitions(t2k PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
if(WIN32)
  set_target_properties(t2k PROPERTIES WIN32_EXECUTABLE TRUE)
  target_sources(t2k PRIVATE res/t2k.rc)
  target_link_libraries(t2k PRIVATE ws2_32 iphlpapi winmm)
endif()

if(BUILD_TESTING)
  add_executable(t2k_core_persistence_test tests/t2k_core_persistence.cpp src/atomic_file.cpp src/host.cpp)
  target_include_directories(t2k_core_persistence_test PRIVATE src)
  target_compile_definitions(t2k_core_persistence_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  target_link_libraries(t2k_core_persistence_test PRIVATE vj_core)
  if(WIN32)
    target_link_libraries(t2k_core_persistence_test PRIVATE ws2_32 iphlpapi winmm)
  endif()
  add_test(NAME t2k_core_persistence COMMAND t2k_core_persistence_test)

  add_executable(t2k_gpu_pipeline_test tests/t2k_gpu_pipeline.cpp src/crt.cpp src/settings.cpp)
  target_include_directories(t2k_gpu_pipeline_test PRIVATE src)
  target_compile_definitions(t2k_gpu_pipeline_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  target_link_libraries(t2k_gpu_pipeline_test PRIVATE SDL3::SDL3-static)
  add_test(NAME t2k_gpu_pipeline COMMAND t2k_gpu_pipeline_test)
  set_tests_properties(t2k_gpu_pipeline PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Tempest (1981 arcade): MAME's libretro core with the Tempest driver only (tools/build_mame.sh ->
# third_party/mame-libretro/tempest_libretro.{dylib,dll}), loaded at run time via SDL_LoadObject.
add_executable(t81 src/t81_main.cpp src/atomic_file.cpp src/volume.cpp src/t81_menu.cpp src/t81_vectors.cpp src/lr_host.cpp src/settings.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp src/crt.cpp src/crt_menu.cpp)
target_link_libraries(t81 PRIVATE SDL3::SDL3-static macos_dock_identity)
target_compile_definitions(t81 PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
if(WIN32)
  set_target_properties(t81 PROPERTIES WIN32_EXECUTABLE TRUE)
  target_link_libraries(t81 PRIVATE opengl32 winmm)
endif()
if(APPLE)
  set(T81_DEFAULT_CORE_PATH "${CMAKE_SOURCE_DIR}/third_party/mame-libretro/tempest_libretro.dylib")
elseif(WIN32)
  set(T81_DEFAULT_CORE_PATH "${CMAKE_SOURCE_DIR}/third_party/mame-libretro/tempest_libretro.dll")
else()
  set(T81_DEFAULT_CORE_PATH "${CMAKE_SOURCE_DIR}/third_party/mame-libretro/tempest_libretro.so")
endif()
set(T81_CORE_PATH "${T81_DEFAULT_CORE_PATH}" CACHE FILEPATH "Path to built MAME Tempest libretro core")
if(WIN32)
  # Preserve strict Windows build behavior so build.bat / package_collection.ps1 fail early if the DLL is missing.
  add_custom_target(t81_runtime ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${T81_CORE_PATH}" "$<TARGET_FILE_DIR:t81>"
    DEPENDS t81)
else()
  add_custom_target(t81_runtime ALL
    COMMAND ${CMAKE_COMMAND} "-DSRC=${T81_CORE_PATH}" "-DDST=$<TARGET_FILE_DIR:t81>"
            -P "${CMAKE_SOURCE_DIR}/cmake/CopyIfExists.cmake"
    DEPENDS t81)
endif()

if(BUILD_TESTING)
  add_executable(t81_persist_test tests/t81_persist_test.cpp src/atomic_file.cpp)
  target_include_directories(t81_persist_test PRIVATE src)
  target_compile_definitions(t81_persist_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  add_test(NAME t81_persist COMMAND t81_persist_test)

  add_executable(t81_vectors_test tests/t81_vectors_test.cpp src/t81_vectors.cpp src/settings.cpp)
  target_include_directories(t81_vectors_test PRIVATE src)
  target_compile_definitions(t81_vectors_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  target_link_libraries(t81_vectors_test PRIVATE SDL3::SDL3-static)
  add_test(NAME t81_vectors COMMAND t81_vectors_test)

  add_executable(t81_gpu_pipeline_test tests/t81_gpu_pipeline.cpp src/t81_vectors.cpp src/crt.cpp src/settings.cpp)
  target_include_directories(t81_gpu_pipeline_test PRIVATE src)
  target_compile_definitions(t81_gpu_pipeline_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  target_link_libraries(t81_gpu_pipeline_test PRIVATE SDL3::SDL3-static)
  add_test(NAME t81_gpu_pipeline COMMAND t81_gpu_pipeline_test)
  set_tests_properties(t81_gpu_pipeline PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Tempest Collection launcher (tempest): picks a game and starts its program (t81, t2k, t3k, txk) or Steam.
set(TEMPEST_LAUNCHER_SOURCES
  src/launcher.cpp
  src/launcher_view.cpp
  src/pixfont.cpp
  src/menu.cpp
  src/controls.cpp
  src/launcher_sound.cpp
  src/steam_shortcut.cpp
  src/atomic_file.cpp
  src/settings.cpp
  src/t3k_compress.cpp
  src/t3k_runtime/stb_vorbis.c)
if(WIN32)
  list(APPEND TEMPEST_LAUNCHER_SOURCES res/t2k.rc)
endif()
add_executable(tempest ${TEMPEST_LAUNCHER_SOURCES})
target_include_directories(tempest PRIVATE src/t3k_runtime)   # stb_vorbis.c (the compression's check)
target_link_libraries(tempest PRIVATE SDL3::SDL3-static macos_dock_identity)
target_compile_definitions(tempest PRIVATE _CRT_SECURE_NO_WARNINGS)
if(WIN32)
  set_target_properties(tempest PROPERTIES WIN32_EXECUTABLE TRUE)
  target_link_libraries(tempest PRIVATE winmm advapi32)
  # libsndfile (LGPL) for the T3K disc compression's Vorbis encoder, loaded at run time: next to the launcher
  add_custom_command(TARGET tempest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/libsndfile/libsndfile_x64.dll"
            "${CMAKE_SOURCE_DIR}/third_party/libsndfile/COPYING" $<TARGET_FILE_DIR:tempest>)
endif()

if(BUILD_TESTING)
  add_executable(tempest_steam_shortcut_test tests/tempest_steam_shortcut_test.cpp src/steam_shortcut.cpp src/atomic_file.cpp)
  target_include_directories(tempest_steam_shortcut_test PRIVATE src)
  target_compile_definitions(tempest_steam_shortcut_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME tempest_steam_shortcut COMMAND tempest_steam_shortcut_test)

  add_executable(tempest_t3k_compress_test tests/tempest_t3k_compress_test.cpp src/t3k_compress.cpp src/t3k_runtime/stb_vorbis.c)
  target_include_directories(tempest_t3k_compress_test PRIVATE src src/t3k_runtime)
  target_compile_definitions(tempest_t3k_compress_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(tempest_t3k_compress_test PRIVATE SDL3::SDL3-static)
  add_test(NAME tempest_t3k_compress COMMAND tempest_t3k_compress_test)
  set_tests_properties(tempest_t3k_compress PROPERTIES SKIP_RETURN_CODE 77)

  add_executable(tempest_launcher_smoke_test tests/tempest_launcher_smoke_test.cpp)
  target_link_libraries(tempest_launcher_smoke_test PRIVATE SDL3::SDL3-static)
  add_test(NAME tempest_launcher_smoke COMMAND tempest_launcher_smoke_test $<TARGET_FILE:tempest> "${CMAKE_SOURCE_DIR}")
  set_tests_properties(tempest_launcher_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

  add_executable(macos_bundle_paths_test tests/macos_bundle_paths_test.cpp)
  target_include_directories(macos_bundle_paths_test PRIVATE src)
  target_compile_definitions(macos_bundle_paths_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME macos_bundle_paths COMMAND macos_bundle_paths_test)

  add_executable(fullscreen_util_test tests/fullscreen_util_test.cpp)
  target_include_directories(fullscreen_util_test PRIVATE src)
  target_link_libraries(fullscreen_util_test PRIVATE SDL3::SDL3-static)
  target_compile_definitions(fullscreen_util_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME fullscreen_util COMMAND fullscreen_util_test)

  add_executable(macos_dock_identity_test tests/macos_dock_identity_test.cpp)
  target_include_directories(macos_dock_identity_test PRIVATE src)
  target_link_libraries(macos_dock_identity_test PRIVATE SDL3::SDL3-static macos_dock_identity)
  target_compile_definitions(macos_dock_identity_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME macos_dock_identity COMMAND macos_dock_identity_test)

  add_executable(launcher_util_test tests/launcher_util_test.cpp)
  target_include_directories(launcher_util_test PRIVATE src)
  target_link_libraries(launcher_util_test PRIVATE SDL3::SDL3-static)
  target_compile_definitions(launcher_util_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME launcher_util COMMAND launcher_util_test)

  add_executable(launcher_import_test tests/launcher_import_test.cpp)
  target_include_directories(launcher_import_test PRIVATE src)
  target_link_libraries(launcher_import_test PRIVATE SDL3::SDL3-static)
  target_compile_definitions(launcher_import_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME launcher_import COMMAND launcher_import_test)

  add_executable(app_icon_test tests/app_icon_test.cpp)
  target_include_directories(app_icon_test PRIVATE src)
  target_link_libraries(app_icon_test PRIVATE SDL3::SDL3-static)
  target_compile_definitions(app_icon_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME app_icon WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" COMMAND app_icon_test)

  if(APPLE)
    add_test(NAME macos_package_signing COMMAND bash "${CMAKE_SOURCE_DIR}/tests/test_package_macos_signing.sh")
  endif()

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME repo_hygiene COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_repo_hygiene.py")
  endif()

  add_executable(menu_input_test tests/menu_input_test.cpp src/menu.cpp src/controls.cpp src/pixfont.cpp
                 src/settings.cpp src/atomic_file.cpp)
  target_include_directories(menu_input_test PRIVATE src)
  target_compile_definitions(menu_input_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(menu_input_test PRIVATE SDL3::SDL3-static)
  add_test(NAME menu_input COMMAND menu_input_test)
endif()

# TxK (PS Vita): Vita3K libretro core loaded at run time (tools/build_vita3k.sh on macOS ->
# build_vita3k/lib/Release/vita3k_libretro.dylib + libMoltenVK.dylib; tools\build_vita3k.bat on Windows ->
# build_vita3k\bin\Release\vita3k_libretro.dll). Firmware comes from vita_firmware\ (txk links it into system/vita3k/).
# Gated to platforms with an lr_host HW rendering backend (OpenGL 4.4 on Windows, Vulkan/MoltenVK on macOS).
if(WIN32 OR APPLE)
  add_executable(txk src/txk_main.cpp src/volume.cpp src/txk_menu.cpp src/lr_host.cpp src/settings.cpp src/runlog.cpp src/menu.cpp src/pixfont.cpp src/controls.cpp src/pads.cpp)
  target_link_libraries(txk PRIVATE SDL3::SDL3-static macos_dock_identity)
  target_compile_definitions(txk PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  if(WIN32)
    set_target_properties(txk PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_libraries(txk PRIVATE opengl32 winmm)
  elseif(APPLE)
    # Decouple from third_party/vita3k-libretro: reuse Khronos Vulkan headers bundled in SDL3 and our vendored
    # MIT libretro_vulkan.h (which includes "libretro.h" from virtualjaguar's libretro-common).
    target_compile_definitions(txk PRIVATE LR_HOST_VULKAN)
    target_include_directories(txk PRIVATE
      "${TEMPEST_SDL_SOURCE_DIR}/src/video/khronos"
      "${CMAKE_SOURCE_DIR}/third_party/virtualjaguar/libretro-common/include")
  endif()

  if(WIN32)
    set(TXK_DEFAULT_CORE_PATH "${CMAKE_SOURCE_DIR}/build_vita3k/bin/Release/vita3k_libretro.dll")
  else()
    set(TXK_DEFAULT_CORE_PATH "${CMAKE_SOURCE_DIR}/build_vita3k/lib/Release/vita3k_libretro.dylib")
  endif()
  set(TXK_CORE_PATH "${TXK_DEFAULT_CORE_PATH}" CACHE FILEPATH "Path to built Vita3K libretro core")

  if(WIN32)
    add_custom_target(txk_runtime ALL
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${TXK_CORE_PATH}" "$<TARGET_FILE_DIR:txk>"
      DEPENDS txk)
  else()
    set(TXK_MOLTENVK_PATH "${CMAKE_SOURCE_DIR}/build_vita3k/external/MoltenVK/dylib/macOS/libMoltenVK.dylib"
        CACHE FILEPATH "Path to pinned MoltenVK dylib")
    add_custom_target(txk_runtime ALL
      COMMAND ${CMAKE_COMMAND} "-DSRC=${TXK_CORE_PATH}" "-DDST=$<TARGET_FILE_DIR:txk>"
              "-DWHAT=txk_runtime" "-DBUILD_SCRIPT=tools/build_vita3k.sh" "-DVAR=TXK_CORE_PATH"
              -P "${CMAKE_SOURCE_DIR}/cmake/CopyIfExists.cmake"
      COMMAND ${CMAKE_COMMAND} "-DSRC=${TXK_MOLTENVK_PATH}" "-DDST=$<TARGET_FILE_DIR:txk>"
              "-DWHAT=txk_runtime" "-DBUILD_SCRIPT=tools/build_vita3k.sh" "-DVAR=TXK_MOLTENVK_PATH"
              -P "${CMAKE_SOURCE_DIR}/cmake/CopyIfExists.cmake"
      DEPENDS txk)
  endif()
endif()

if(BUILD_TESTING)
  add_executable(txk_persist_test tests/txk_persist_test.cpp)
  target_include_directories(txk_persist_test PRIVATE src)
  target_compile_definitions(txk_persist_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  add_test(NAME txk_persist COMMAND txk_persist_test)
endif()

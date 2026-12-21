# SPDX-License-Identifier: GPL-3.0-or-later
# Native side of the pn-hybrid APK:
#   - the hybrid runtime (pnrt.c dispatcher + reference fallback interpreter)
#   - the generated recompiled blocks (generated/pn_blocks.s + pn_image.bin),
#     placed there by `pnrecomp package --target apk`
#   - the Play! adapter when PN_ENABLE_PLAY=ON and the core was sourced
#   - the Vulkan GS surface (gs_vulkan.c) with 1x-4x upscaler + MSAA
cmake_minimum_required(VERSION 3.22)
project(pnhybrid LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(PN_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../..)

set(PN_RUNTIME ${PN_ROOT}/runtime)
set(PN_GENERATED ${CMAKE_CURRENT_SOURCE_DIR}/generated)

# generated blocks must exist (the template ships an empty stub so the
# project builds standalone; packaging replaces it with real output)
if(NOT EXISTS ${PN_GENERATED}/pn_blocks.s)
  message(FATAL_ERROR "generated/pn_blocks.s missing: run 'pnrecomp recomp' + 'pnrecomp package --target apk' first")
endif()

add_library(pnhybrid SHARED
  ${PN_RUNTIME}/pnrt.c
  ${PN_RUNTIME}/pn_interp.c
  ${PN_RUNTIME}/pn_decode.c
  ${PN_RUNTIME}/pn_disc.c
  ${PN_GENERATED}/pn_blocks.s
  gs_vulkan.c
  pn_jni.cpp
  ${PN_ROOT}/adapters/play/play_fallback.cpp
)

target_include_directories(pnhybrid PRIVATE
  ${PN_RUNTIME}/include
  ${PN_GENERATED}
  ${PN_ROOT}/adapters/play
)

# .incbin in pn_blocks.s references pn_image.bin next to the .s file
set_source_files_properties(${PN_GENERATED}/pn_blocks.s PROPERTIES
  COMPILE_OPTIONS "-I${PN_GENERATED}")

target_compile_definitions(pnhybrid PRIVATE
  PNRT_STATE_ABI=1
  $<$<BOOL:${PN_ENABLE_PLAY}>:PN_HAS_PLAY=1>
)

if(PN_ENABLE_PLAY)
  # user-sourced Play! core (see scripts/fetch-cores.sh + docs/LICENSING.md)
  if(NOT DEFINED PLAY_SOURCE_DIR)
    set(PLAY_SOURCE_DIR ${PN_ROOT}/third_party/play-/Source)
  endif()
  target_include_directories(pnhybrid PRIVATE ${PLAY_SOURCE_DIR})
  target_sources(pnhybrid PRIVATE
    # minimal EE executor path from Play! is wired by the adapter; the full
    # module set (GS/VU/IOP) is added by scripts/fetch-cores.sh via a
    # generated PLAY_SOURCES list
    ${PN_ROOT}/third_party/play-sources.cmake
  )
endif()

find_library(log-lib log)
find_library(android-lib android)
target_link_libraries(pnhybrid ${log-lib} ${android-lib} vulkan)

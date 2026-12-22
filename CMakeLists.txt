# SPDX-License-Identifier: GPL-3.0-or-later
# pn-hybrid production build (host tooling + Qt GUI + tests).
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release [-DPN_ENABLE_QT=ON]
#   cmake --build build -j
#   ctest --test-dir build
#
# The Android APK project uses its own CMake (apps/android/app/src/main/cpp).
# The dependency-free host path is the top-level Makefile (CI uses it).
cmake_minimum_required(VERSION 3.21)
project(pn-hybrid LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(PN_ENABLE_QT "build the Qt6 GUI" OFF)
option(PN_ENABLE_TESTS "build unit + E2E tests" ON)

# self-contained SQLite (public-domain amalgamation in third_party/sqlite)
add_library(pn_sqlite STATIC third_party/sqlite/sqlite3.c)
target_include_directories(pn_sqlite PUBLIC third_party/sqlite)
target_compile_definitions(pn_sqlite PRIVATE SQLITE_THREADSAFE=0)

# shared C ISA/runtime layer (also linked into every produced target)
add_library(pnrt_c STATIC
  runtime/pn_decode.c
  runtime/pn_interp.c
  runtime/pn_disc.c
  runtime/pnrt.c
)
target_include_directories(pnrt_c PUBLIC runtime/include)

# host recompiler library
add_library(pnrecomp_core STATIC
  recomp/src/binary.cpp
  recomp/src/disc.cpp
  recomp/src/apksig.cpp
  recomp/src/mips.cpp
  recomp/src/analysis.cpp
  recomp/src/arm64.cpp
  recomp/src/pipeline.cpp
  recomp/src/db.cpp
  recomp/src/report.cpp
)
target_include_directories(pnrecomp_core PUBLIC
  recomp/include runtime/include)
target_link_libraries(pnrecomp_core PUBLIC pn_sqlite pnrt_c)

# CLI
add_executable(pnrecomp tools/pnrecomp.cpp)
target_link_libraries(pnrecomp PRIVATE pnrecomp_core)

# Play! adapter (compiled in both cases; real wiring needs PN_ENABLE_PLAY)
add_library(play_adapter STATIC adapters/play/play_fallback.cpp)
target_include_directories(play_adapter PUBLIC adapters/play runtime/include)
target_link_libraries(play_adapter PUBLIC pnrt_c)

if(PN_ENABLE_TESTS)
  enable_testing()
  add_executable(pn_unit
    tests/test_main.cpp
    tests/fixture.cpp
  )
  target_include_directories(pn_unit PRIVATE
    recomp/include runtime/include tests)
  target_link_libraries(pn_unit PRIVATE pnrecomp_core SQLite::SQLite3)
  add_test(NAME unit COMMAND pn_unit)
endif()

if(PN_ENABLE_QT)
  find_package(Qt6 REQUIRED COMPONENTS Widgets Sql)
  add_subdirectory(apps/qt)
endif()

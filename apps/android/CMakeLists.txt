# SPDX-License-Identifier: GPL-3.0-or-later
# pn-hybrid desktop GUI (Qt6 Widgets)
cmake_minimum_required(VERSION 3.21)
project(pnui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Sql)
qt_standard_project_setup()

set(PNUI_SOURCES
  src/main.cpp
  src/mainwindow.cpp
  src/wizard.cpp
  src/pnproc.cpp
  src/dbbrowser.cpp
  src/fallbackviz.cpp
  src/buildmanager.cpp
)

add_executable(pnui ${PNUI_SOURCES})
target_link_libraries(pnui PRIVATE Qt6::Widgets Qt6::Sql)
target_compile_definitions(pnui PRIVATE
  PNRECOMP_DEFAULT_PATH="${CMAKE_SOURCE_DIR}/../../build/pnrecomp")

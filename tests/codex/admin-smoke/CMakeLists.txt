cmake_minimum_required(VERSION 3.21)
project(TetrisAdminOverviewSmoke LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.5.1 REQUIRED COMPONENTS Core Network Qml Test)
if(NOT Qt6_VERSION VERSION_EQUAL "6.5.1")
  message(FATAL_ERROR "Admin smoke tests require approved Qt 6.5.1; found ${Qt6_VERSION}")
endif()

get_filename_component(TETRIS_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_executable(tst_admin_overview
  tst_admin_overview.cpp
  "${TETRIS_SOURCE}/admin/src/AdminApi.cpp"
  "${TETRIS_SOURCE}/admin/src/AdminApi.h"
)
target_include_directories(tst_admin_overview PRIVATE "${TETRIS_SOURCE}/admin/src")
target_link_libraries(tst_admin_overview PRIVATE Qt6::Core Qt6::Network Qt6::Qml Qt6::Test)
if(MSVC)
  target_compile_options(tst_admin_overview PRIVATE /W4)
else()
  target_compile_options(tst_admin_overview PRIVATE -Wall -Wextra -Wpedantic)
endif()
enable_testing()
add_test(NAME admin_overview_http_smoke COMMAND tst_admin_overview)
set_tests_properties(admin_overview_http_smoke PROPERTIES TIMEOUT 45)

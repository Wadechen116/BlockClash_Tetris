cmake_minimum_required(VERSION 3.21)
project(TetrisAdmin VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.5.1 REQUIRED COMPONENTS Core Gui Quick Network)
if(NOT Qt6_VERSION VERSION_EQUAL "6.5.1")
  message(FATAL_ERROR "TetrisAdmin uses the approved Qt 6.5.1 baseline; found ${Qt6_VERSION}")
endif()
qt_standard_project_setup(REQUIRES 6.5)
qt_add_executable(TetrisAdmin src/main.cpp)
qt_add_qml_module(TetrisAdmin
  URI TetrisAdmin
  VERSION 1.0
  QML_FILES qml/Main.qml qml/AdminButton.qml qml/EmptyState.qml
  SOURCES src/AdminApi.h src/AdminApi.cpp
)
target_include_directories(TetrisAdmin PRIVATE src)
target_link_libraries(TetrisAdmin PRIVATE Qt6::Core Qt6::Gui Qt6::Quick Qt6::Network)
set_target_properties(TetrisAdmin PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON)
if(MSVC)
  target_compile_options(TetrisAdmin PRIVATE /W4)
else()
  target_compile_options(TetrisAdmin PRIVATE -Wall -Wextra -Wpedantic)
endif()
install(TARGETS TetrisAdmin BUNDLE DESTINATION . RUNTIME DESTINATION bin)

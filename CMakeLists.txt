cmake_minimum_required(VERSION 3.21)
project(BlockClash VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(BC_BUILD_CLIENT "Build Qt Quick client" ON)
option(BC_BUILD_SERVER "Build server" ON)
option(BC_BUILD_TESTS "Build tests" ON)
option(BC_WERROR "Treat compiler warnings as errors (all targets)" OFF)
if(BC_WERROR)
  if(MSVC)
    add_compile_options(/WX)
  else()
    add_compile_options(-Werror)
  endif()
endif()
# Xcode (iOS) builds turn on -Wshorten-64-to-32 and gcc has no such warning: enable it for every clang
# C++ build (macOS, Android, iOS) so a qsizetype -> int narrowing fails early on all clang CI jobs,
# not only on iOS one file at a time. See docs/ISSUES.md I-1.
add_compile_options($<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang>:-Wshorten-64-to-32>)
enable_testing()
add_subdirectory(core)
if(BC_BUILD_CLIENT OR BC_BUILD_SERVER)
  add_subdirectory(protocol)
endif()
if(BC_BUILD_CLIENT AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/client/CMakeLists.txt)
  add_subdirectory(client)
  # qmlcachegen output is Qt's generated C++, not ours: keep its warnings visible but never fatal.
  # Qt 6.5.1 emits `int retrieved = <QString>.length();` for Icon.qml (-Wshorten-64-to-32, CI iOS run
  # 48990510501). Qt 6.5 compiles these files inside the BlockClash target (no separate _qmlcache target).
  if(BC_WERROR AND NOT MSVC AND TARGET BlockClash)
    get_target_property(_bc_srcs BlockClash SOURCES)
    list(FILTER _bc_srcs INCLUDE REGEX "/\\.rcc/qmlcache/.*_qml\\.cpp$")
    list(LENGTH _bc_srcs _bc_n)
    if(_bc_n EQUAL 0)
      message(FATAL_ERROR "no qmlcachegen sources found on BlockClash: the -Wno-error scoping below needs updating")
    endif()
    set_source_files_properties(${_bc_srcs} TARGET_DIRECTORY BlockClash PROPERTIES COMPILE_OPTIONS -Wno-error)
    message(STATUS "BlockClash: ${_bc_n} qmlcachegen sources built without -Werror")
  endif()
  # iOS development signing (CI passes these from the provisioning profile; docs/ios-signing.md).
  # Set as target properties here: Xcode attributes and Info.plist are resolved at generate time.
  set(BC_IOS_BUNDLE_ID "" CACHE STRING "iOS bundle identifier (empty: unsigned build)")
  set(BC_IOS_TEAM_ID "" CACHE STRING "Apple Developer team ID")
  set(BC_IOS_PROFILE "" CACHE STRING "Provisioning profile name")
  if(IOS AND TARGET BlockClash AND BC_IOS_BUNDLE_ID)
    if(NOT BC_IOS_TEAM_ID OR NOT BC_IOS_PROFILE)
      message(FATAL_ERROR "BC_IOS_BUNDLE_ID needs BC_IOS_TEAM_ID and BC_IOS_PROFILE")
    endif()
    set_target_properties(BlockClash PROPERTIES
      MACOSX_BUNDLE_GUI_IDENTIFIER "${BC_IOS_BUNDLE_ID}"
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${BC_IOS_BUNDLE_ID}"
      XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${BC_IOS_TEAM_ID}"
      XCODE_ATTRIBUTE_CODE_SIGN_STYLE Manual
      XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "Apple Development"
      XCODE_ATTRIBUTE_PROVISIONING_PROFILE_SPECIFIER "${BC_IOS_PROFILE}")
    message(STATUS "BlockClash iOS: signing ${BC_IOS_BUNDLE_ID} (team ${BC_IOS_TEAM_ID}, profile ${BC_IOS_PROFILE})")
  endif()
endif()
if(BC_BUILD_SERVER AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/server/CMakeLists.txt)
  add_subdirectory(server)
endif()

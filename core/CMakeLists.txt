add_library(bc_core STATIC
  src/Game.cpp
  src/CpuPlayer.cpp
  src/MatchRules.cpp
  src/Sha256.cpp
  include/blockclash/Sha256.h
  include/blockclash/MatchRules.h
  src/Rng.h
)
add_library(blockclash::core ALIAS bc_core)
target_include_directories(bc_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(bc_core PUBLIC cxx_std_17)
if(MSVC)
  target_compile_options(bc_core PRIVATE /W4)
else()
  target_compile_options(bc_core PRIVATE -Wall -Wextra)
endif()
if(BC_BUILD_TESTS AND EXISTS ${PROJECT_SOURCE_DIR}/tests/core/CMakeLists.txt)
  add_subdirectory(${PROJECT_SOURCE_DIR}/tests/core ${CMAKE_BINARY_DIR}/tests/core)
endif()

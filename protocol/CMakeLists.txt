find_package(Qt6 6.5 REQUIRED COMPONENTS Core)
add_library(bc_protocol STATIC
  src/Protocol.cpp
  include/blockclash/Protocol.h)
add_library(blockclash::protocol ALIAS bc_protocol)
target_include_directories(bc_protocol PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(bc_protocol PUBLIC Qt6::Core)
set_target_properties(bc_protocol PROPERTIES AUTOMOC OFF)
if(BC_BUILD_TESTS AND EXISTS ${PROJECT_SOURCE_DIR}/tests/client/CMakeLists.txt)
  add_subdirectory(${PROJECT_SOURCE_DIR}/tests/client ${CMAKE_BINARY_DIR}/tests/client)
endif()

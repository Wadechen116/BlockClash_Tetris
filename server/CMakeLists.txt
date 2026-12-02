# BlockClash game server: library (bc_server_lib), executable (blockclash-server), stress tool.
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network WebSockets)
function(bc_server_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endfunction()

set(BC_SERVER_SOURCES
  src/Common.h src/Common.cpp
  src/Log.h src/Log.cpp
  src/Config.h src/Config.cpp
  src/Glicko2.h src/Glicko2.cpp
  src/RateLimiter.h
  src/InputBuffer.h src/InputBuffer.cpp
  src/GarbageRouter.h src/GarbageRouter.cpp
  src/MatchSim.h src/MatchSim.cpp
  src/Replay.h src/Replay.cpp
  src/MatchRoom.h src/MatchRoom.cpp
  src/Matchmaker.h src/Matchmaker.cpp
  src/Validation.h src/Validation.cpp
  src/Metrics.h src/Metrics.cpp
  src/OpsHttp.h src/OpsHttp.cpp
  src/CanonicalJson.h src/CanonicalJson.cpp
  src/ItemRulesDoc.h src/ItemRulesDoc.cpp
  src/P2pVerifier.h src/P2pVerifier.cpp
  src/NestClient.h src/NestClient.cpp
  src/Outbox.h src/Outbox.cpp
  src/Reservations.h src/Reservations.cpp
  src/Presence.h src/Presence.cpp
  src/TlsReload.h src/TlsReload.cpp
  src/Server.h src/Server.cpp
)

# Ed25519 verification for the P2P verifier: the same pinned, hash-checked libsodium as the client.
include(${PROJECT_SOURCE_DIR}/client/third_party/libsodium.cmake)

add_library(bc_server_lib STATIC ${BC_SERVER_SOURCES})
add_library(blockclash::server ALIAS bc_server_lib)
set_target_properties(bc_server_lib PROPERTIES AUTOMOC ON)
target_include_directories(bc_server_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(bc_server_lib PRIVATE bc_sodium)
target_link_libraries(bc_server_lib PUBLIC blockclash::core Qt6::Core Qt6::Network Qt6::WebSockets)
target_compile_features(bc_server_lib PUBLIC cxx_std_17)
target_compile_definitions(bc_server_lib PUBLIC QT_NO_FOREACH)
bc_server_warnings(bc_server_lib)

add_executable(blockclash-server src/main.cpp)
target_link_libraries(blockclash-server PRIVATE bc_server_lib)
if(WIN32)
  target_link_libraries(blockclash-server PRIVATE winmm)
endif()
bc_server_warnings(blockclash-server)

add_executable(blockclash-stress tools/stress/main.cpp)
target_link_libraries(blockclash-stress PRIVATE Qt6::Core Qt6::Network Qt6::WebSockets)
bc_server_warnings(blockclash-stress)

add_executable(blockclash-replay-verify tools/replay_verify/main.cpp)
target_link_libraries(blockclash-replay-verify PRIVATE bc_server_lib)
bc_server_warnings(blockclash-replay-verify)

install(TARGETS blockclash-server blockclash-stress blockclash-replay-verify RUNTIME DESTINATION bin)

if(BC_BUILD_TESTS AND EXISTS ${PROJECT_SOURCE_DIR}/tests/server/CMakeLists.txt)
  add_subdirectory(${PROJECT_SOURCE_DIR}/tests/server ${CMAKE_BINARY_DIR}/tests/server)
endif()

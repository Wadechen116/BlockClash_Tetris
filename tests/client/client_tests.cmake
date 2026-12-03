# Client logic tests (no QML): P2P loopback over real TCP + crypto, online rollback/reconcile, input mapping,
# net parsing. Included from client/CMakeLists.txt (needs bc_sodium).
find_package(Qt6 6.5 REQUIRED COMPONENTS Test Qml Network WebSockets Multimedia)
set(_cs ${PROJECT_SOURCE_DIR}/client/src)
add_executable(bc_client_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_client.cpp
  ${_cs}/PlayerView.cpp ${_cs}/PlayerView.h ${_cs}/KeyInput.cpp ${_cs}/KeyInput.h
  ${_cs}/NetClient.cpp ${_cs}/NetClient.h ${_cs}/CatalogText.cpp ${_cs}/CatalogText.h ${_cs}/P2PSession.cpp ${_cs}/P2PSession.h
  ${_cs}/GameSession.cpp ${_cs}/GameSession.h ${_cs}/Feedback.cpp ${_cs}/Feedback.h
  ${_cs}/P2PCrypto.cpp ${_cs}/P2PCrypto.h ${_cs}/AudioManager.cpp ${_cs}/AudioManager.h ${_cs}/BlockMaterial.cpp ${_cs}/BlockMaterial.h ${_cs}/PerfStats.cpp ${_cs}/PerfStats.h
  ${_cs}/NestClient.cpp ${_cs}/NestClient.h ${_cs}/P2PTicketFlow.cpp ${_cs}/P2PTicketFlow.h)
set_target_properties(bc_client_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_client_tests PRIVATE ${_cs})
target_compile_definitions(bc_client_tests PRIVATE BC_TICKET_KEYRING="" BC_TEST_VECTORS_DIR="${PROJECT_SOURCE_DIR}/backend/test-vectors")
target_link_libraries(bc_client_tests PRIVATE bc_sodium bc_core bc_protocol Qt6::Test Qt6::Qml Qt6::Network Qt6::WebSockets Qt6::Multimedia Qt6::Gui)
if(WIN32)
  target_link_libraries(bc_client_tests PRIVATE ole32)   # AudioManager.cpp: CoInitializeEx on the sfx thread
endif()
add_test(NAME bc_client_tests COMMAND bc_client_tests)
# per-test-function timeout (QTest) + whole-suite timeout (CTest) so a hang fails fast with the case name
set_tests_properties(bc_client_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=30000" TIMEOUT 180)

# Solo short-session challenge tests (Sprint 40 / Ultra 120 s), simulated-frame timing. Owned by challenge-tests task (msg 018).
add_executable(bc_challenge_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_challenge.cpp
  ${_cs}/PlayerView.cpp ${_cs}/PlayerView.h ${_cs}/KeyInput.cpp ${_cs}/KeyInput.h
  ${_cs}/NetClient.cpp ${_cs}/NetClient.h ${_cs}/CatalogText.cpp ${_cs}/CatalogText.h ${_cs}/P2PSession.cpp ${_cs}/P2PSession.h
  ${_cs}/GameSession.cpp ${_cs}/GameSession.h ${_cs}/P2PCrypto.cpp ${_cs}/P2PCrypto.h ${_cs}/PerfStats.cpp ${_cs}/PerfStats.h)
set_target_properties(bc_challenge_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_challenge_tests PRIVATE ${_cs})
target_compile_definitions(bc_challenge_tests PRIVATE BC_TICKET_KEYRING="")
target_link_libraries(bc_challenge_tests PRIVATE bc_sodium bc_core bc_protocol Qt6::Test Qt6::Qml Qt6::Network Qt6::WebSockets Qt6::Gui)
add_test(NAME bc_challenge_tests COMMAND bc_challenge_tests)
set_tests_properties(bc_challenge_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=30000" TIMEOUT 120)

# Sprint success path / deterministic Ultra via GameSession::debugSetup (fixed seed, auto-pilot). Owned by client task.
add_executable(bc_goals_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_goals.cpp
  ${_cs}/PlayerView.cpp ${_cs}/PlayerView.h ${_cs}/KeyInput.cpp ${_cs}/KeyInput.h
  ${_cs}/NetClient.cpp ${_cs}/NetClient.h ${_cs}/CatalogText.cpp ${_cs}/CatalogText.h ${_cs}/P2PSession.cpp ${_cs}/P2PSession.h
  ${_cs}/GameSession.cpp ${_cs}/GameSession.h ${_cs}/P2PCrypto.cpp ${_cs}/P2PCrypto.h ${_cs}/PerfStats.cpp ${_cs}/PerfStats.h)
set_target_properties(bc_goals_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_goals_tests PRIVATE ${_cs})
target_compile_definitions(bc_goals_tests PRIVATE BC_TICKET_KEYRING="")
target_link_libraries(bc_goals_tests PRIVATE bc_sodium bc_core bc_protocol Qt6::Test Qt6::Qml Qt6::Network Qt6::WebSockets Qt6::Gui)
add_test(NAME bc_goals_tests COMMAND bc_goals_tests)
set_tests_properties(bc_goals_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=60000" TIMEOUT 180)

# Audio assets: every manifest sfx/ui file is PCM WAV that QSoundEffect loads (Ogg is silent in Qt 6), and every
# sound id the client code emits exists in the manifest.
add_executable(bc_audio_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_audio.cpp
  ${_cs}/AudioManager.cpp ${_cs}/AudioManager.h ${_cs}/PerfStats.cpp ${_cs}/PerfStats.h)
set_target_properties(bc_audio_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_audio_tests PRIVATE ${_cs})
target_compile_definitions(bc_audio_tests PRIVATE BC_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(bc_audio_tests PRIVATE Qt6::Test Qt6::Multimedia Qt6::Gui Qt6::Qml)
if(WIN32)
  target_link_libraries(bc_audio_tests PRIVATE ole32)
endif()
add_test(NAME bc_audio_tests COMMAND bc_audio_tests)
set_tests_properties(bc_audio_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=60000" TIMEOUT 120)

# i18n: locale -> language mapping, live translator switching, .ts completeness (0 unfinished / obsolete /
# vanished), and no CJK string literals outside qsTr()/tr() in client/qml + client/src (language names allowlisted).
add_executable(bc_i18n_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_i18n.cpp ${_cs}/Lang.cpp ${_cs}/Lang.h ${_cs}/Icons.cpp ${_cs}/Icons.h)
set_target_properties(bc_i18n_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_i18n_tests PRIVATE ${_cs})
target_compile_definitions(bc_i18n_tests PRIVATE BC_CLIENT_DIR="${PROJECT_SOURCE_DIR}/client")
target_link_libraries(bc_i18n_tests PRIVATE Qt6::Test Qt6::Qml Qt6::Gui)
qt_add_resources(bc_i18n_tests "bc_i18n_test_qm" PREFIX /i18n BASE ${CMAKE_CURRENT_BINARY_DIR} FILES ${bc_qm_files})
add_test(NAME bc_i18n_tests COMMAND bc_i18n_tests)
set_tests_properties(bc_i18n_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=30000" TIMEOUT 60)

# I-10/I-26: client P2P lockstep == server P2P replay verifier (server/src/MatchSim.cpp compiled read-only),
# plus the cross-language finalStateHash vectors from docs/PROTOCOL.md.
set(_ss ${PROJECT_SOURCE_DIR}/server/src)
add_executable(bc_p2p_parity_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_p2p_parity.cpp
  ${_ss}/MatchSim.cpp ${_ss}/MatchSim.h ${_ss}/GarbageRouter.cpp ${_ss}/GarbageRouter.h ${_ss}/Common.cpp ${_ss}/Common.h
  ${_cs}/PlayerView.cpp ${_cs}/PlayerView.h ${_cs}/KeyInput.cpp ${_cs}/KeyInput.h
  ${_cs}/NetClient.cpp ${_cs}/NetClient.h ${_cs}/CatalogText.cpp ${_cs}/CatalogText.h ${_cs}/P2PSession.cpp ${_cs}/P2PSession.h
  ${_cs}/GameSession.cpp ${_cs}/GameSession.h ${_cs}/P2PCrypto.cpp ${_cs}/P2PCrypto.h ${_cs}/PerfStats.cpp ${_cs}/PerfStats.h)
set_target_properties(bc_p2p_parity_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_p2p_parity_tests PRIVATE ${_cs} ${_ss})
target_compile_definitions(bc_p2p_parity_tests PRIVATE BC_TICKET_KEYRING="")
target_link_libraries(bc_p2p_parity_tests PRIVATE bc_sodium bc_core bc_protocol Qt6::Test Qt6::Qml Qt6::Network Qt6::WebSockets Qt6::Gui)
add_test(NAME bc_p2p_parity_tests COMMAND bc_p2p_parity_tests)
set_tests_properties(bc_p2p_parity_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=120000" TIMEOUT 240)

# I-26: export V2/V3 finalStateHash vectors with full stateBytes to tests/vectors/p2p_final_state_v1.json
# (Codex Node verifier input); MatchSim-only, asserts the hashes documented in docs/PROTOCOL.md.
add_executable(bc_state_vectors_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_state_vectors.cpp
  ${_ss}/MatchSim.cpp ${_ss}/MatchSim.h ${_ss}/GarbageRouter.cpp ${_ss}/GarbageRouter.h ${_ss}/Common.cpp ${_ss}/Common.h)
set_target_properties(bc_state_vectors_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_state_vectors_tests PRIVATE ${_ss})
target_compile_definitions(bc_state_vectors_tests PRIVATE BC_VECTORS_DIR="${PROJECT_SOURCE_DIR}/tests/vectors")
target_link_libraries(bc_state_vectors_tests PRIVATE bc_core bc_protocol Qt6::Test Qt6::Network Qt6::WebSockets)
add_test(NAME bc_state_vectors_tests COMMAND bc_state_vectors_tests)
set_tests_properties(bc_state_vectors_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=60000" TIMEOUT 120)

# Opt-in LIVE end-to-end P2P match against a running backend (positive path): register -> tickets -> real
# loopback lockstep -> both client settles -> server P2pVerifier (lease mode, HttpNestClient) -> settled.
# QSKIPs unless BC_P2P_E2E_URL is set (see the env list at the top of tst_p2p_live_e2e.cpp). Server sources are
# compiled read-only; ${_cs} precedes ${_ss} so the test's "NestClient.h" is the client one.
add_executable(bc_p2p_live_e2e_tests ${PROJECT_SOURCE_DIR}/tests/client/tst_p2p_live_e2e.cpp
  ${_ss}/P2pVerifier.cpp ${_ss}/P2pVerifier.h ${_ss}/NestClient.cpp ${_ss}/NestClient.h ${_ss}/Metrics.cpp ${_ss}/Metrics.h
  ${_ss}/CanonicalJson.cpp ${_ss}/CanonicalJson.h ${_ss}/ItemRulesDoc.cpp ${_ss}/ItemRulesDoc.h ${_ss}/Validation.cpp ${_ss}/Validation.h
  ${_ss}/Log.cpp ${_ss}/Log.h ${_ss}/MatchSim.cpp ${_ss}/MatchSim.h ${_ss}/GarbageRouter.cpp ${_ss}/GarbageRouter.h ${_ss}/Common.cpp ${_ss}/Common.h
  ${_cs}/NestClient.cpp ${_cs}/NestClient.h
  ${_cs}/PlayerView.cpp ${_cs}/PlayerView.h ${_cs}/KeyInput.cpp ${_cs}/KeyInput.h
  ${_cs}/NetClient.cpp ${_cs}/NetClient.h ${_cs}/CatalogText.cpp ${_cs}/CatalogText.h ${_cs}/P2PSession.cpp ${_cs}/P2PSession.h
  ${_cs}/GameSession.cpp ${_cs}/GameSession.h ${_cs}/P2PCrypto.cpp ${_cs}/P2PCrypto.h ${_cs}/PerfStats.cpp ${_cs}/PerfStats.h)
set_target_properties(bc_p2p_live_e2e_tests PROPERTIES AUTOMOC ON)
target_include_directories(bc_p2p_live_e2e_tests PRIVATE ${_cs} ${_ss})
target_compile_definitions(bc_p2p_live_e2e_tests PRIVATE BC_TICKET_KEYRING="")   # trusted keys come from the env at runtime
target_link_libraries(bc_p2p_live_e2e_tests PRIVATE bc_sodium bc_core bc_protocol Qt6::Test Qt6::Qml Qt6::Network Qt6::WebSockets Qt6::Gui)
add_test(NAME bc_p2p_live_e2e_tests COMMAND bc_p2p_live_e2e_tests)
set_tests_properties(bc_p2p_live_e2e_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=300000" TIMEOUT 360)

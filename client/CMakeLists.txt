include(${CMAKE_CURRENT_SOURCE_DIR}/third_party/libsodium.cmake)
set(BC_TICKET_KEYRING "" CACHE STRING "Trusted P2P ticket issuer keys: kid=base64url(raw32)[,kid=...]; empty = P2P items disabled")
find_package(Qt6 6.5 REQUIRED COMPONENTS Quick WebSockets Network Multimedia LinguistTools ShaderTools)
qt_standard_project_setup(REQUIRES 6.5)

set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_executable(BlockClash src/main.cpp)
qt_add_qml_module(BlockClash
  URI BlockClash
  VERSION 1.0
  # The module dir must not be <build>/client/BlockClash: on case-sensitive Linux/macOS that is the executable path
  # ("ld: cannot open output file client/BlockClash: Is a directory"). The module is loaded from qrc (:/qt/qml).
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/BlockClash
  QML_FILES
    qml/Main.qml
    qml/Theme.qml
    qml/NeonButton.qml
    qml/MenuScreen.qml
    qml/GameScreen.qml
    qml/QueueScreen.qml
    qml/ShopScreen.qml
    qml/P2PScreen.qml
    qml/SettingsScreen.qml
    qml/ResultsScreen.qml
    qml/TouchControls.qml
    qml/TutorialScreen.qml
    qml/MiniBoard.qml
    qml/NeonCombo.qml
    qml/NeonField.qml
    qml/Backdrop.qml
    qml/GlassPanel.qml
    qml/StatusFx.qml
    qml/EffectIcon.qml
    qml/StatusChip.qml
    qml/PerfOverlay.qml
    qml/ConfirmDialog.qml
    qml/ItemHotbar.qml
    qml/Icon.qml
    qml/IconButton.qml
  SOURCES
    src/PlayerView.h src/PlayerView.cpp
    src/BoardItem.h src/BoardItem.cpp
    src/KeyInput.h src/KeyInput.cpp
    src/NetClient.h src/NetClient.cpp
    src/CatalogText.h src/CatalogText.cpp
    src/P2PSession.h src/P2PSession.cpp
    src/GameSession.h src/GameSession.cpp
    src/Feedback.h src/Feedback.cpp
    src/Lang.h src/Lang.cpp
    src/Icons.h src/Icons.cpp
    src/P2PCrypto.h src/P2PCrypto.cpp
    src/NestClient.h src/NestClient.cpp
    src/P2PTicketFlow.h src/P2PTicketFlow.cpp
    src/AudioManager.h src/AudioManager.cpp
    src/BlockMaterial.h src/BlockMaterial.cpp
    src/PerfStats.h src/PerfStats.cpp
)
target_include_directories(BlockClash PRIVATE src)
target_compile_definitions(BlockClash PRIVATE BC_TICKET_KEYRING="${BC_TICKET_KEYRING}" BC_SOURCE_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets")
target_link_libraries(BlockClash PRIVATE bc_sodium bc_core bc_protocol Qt6::Quick Qt6::WebSockets Qt6::Network Qt6::Multimedia)
if(WIN32)
  target_link_libraries(BlockClash PRIVATE ole32)   # AudioManager sfx thread initializes COM (I-32)
endif()
set_target_properties(BlockClash PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON)

# i18n: source strings are zh_TW; en / zh_CN / th / vi / ja / ko / ru in i18n/blockclash_<lang>.ts (language chosen from the
# system locale or Settings, see src/Lang.cpp). After changing UI text run
# `cmake --build . --target update_translations` and fill every new entry (ctest bc_i18n_check fails on unfinished).
qt_add_translations(BlockClash
  TS_FILES i18n/blockclash_zh_TW.ts i18n/blockclash_en.ts i18n/blockclash_zh_CN.ts i18n/blockclash_th.ts i18n/blockclash_vi.ts i18n/blockclash_ja.ts i18n/blockclash_ko.ts i18n/blockclash_ru.ts
  QM_FILES_OUTPUT_VARIABLE bc_qm_files
  LUPDATE_OPTIONS -no-obsolete -locations none)
qt_add_resources(BlockClash "bc_i18n" PREFIX /i18n BASE ${CMAKE_CURRENT_BINARY_DIR} FILES ${bc_qm_files})

if(BC_BUILD_TESTS AND EXISTS ${PROJECT_SOURCE_DIR}/tests/client/client_tests.cmake)
  include(${PROJECT_SOURCE_DIR}/tests/client/client_tests.cmake)
endif()

# Shaders (compiled to .qsb: Vulkan / Metal / D3D / GL / GLES)
qt_add_shaders(BlockClash "bc_shaders"
  PREFIX "/"
  FILES shaders/background.frag)

# Bundled UI font: Noto Sans TC (SIL OFL 1.1), pinned to noto-cjk commit f8d15753 with SHA-256 checks.
# License text is shipped in the resources (:/fonts/OFL.txt) and in third_party/THIRD_PARTY_NOTICES.txt.
set(_noto_rev f8d157532fbfaeda587e826d4cd5b21a49186f7c)
set(_fontdir ${CMAKE_CURRENT_BINARY_DIR}/fonts)
foreach(_f IN ITEMS "NotoSansTC-Regular.otf|5bab0cb3c1cf89dde07c4a95a4054b195afbcfe784d69d75c340780712237537"
                    "NotoSansTC-Bold.otf|55420b259eb119bf5f2a0aadba10cf9d736c12d64ab93e78546d69ef5f43558b")
  string(REPLACE "|" ";" _p "${_f}")
  list(GET _p 0 _name)
  list(GET _p 1 _hash)
  if(NOT EXISTS ${_fontdir}/${_name})
    file(DOWNLOAD https://raw.githubusercontent.com/notofonts/noto-cjk/${_noto_rev}/Sans/SubsetOTF/TC/${_name}
         ${_fontdir}/${_name} EXPECTED_HASH SHA256=${_hash} STATUS _st)
  endif()
endforeach()
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/third_party/OFL-NotoSansTC.txt ${_fontdir}/OFL.txt COPYONLY)
qt_add_resources(BlockClash "bc_fonts"
  PREFIX "/fonts"
  BASE ${_fontdir}
  FILES ${_fontdir}/NotoSansTC-Regular.otf ${_fontdir}/NotoSansTC-Bold.otf ${_fontdir}/OFL.txt)

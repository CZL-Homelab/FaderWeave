# SPDX-License-Identifier: AGPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS DBus Test WebChannel WebEngineWidgets Widgets)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(BUNDLE "${CMAKE_CURRENT_BINARY_DIR}/resources")
file(GLOB STUDIO_SOURCES CONFIGURE_DEPENDS "../studio/*" "../console/*" "../../packages/routes/*.mjs")
add_custom_command(OUTPUT "${BUNDLE}/assets.hpp" "${BUNDLE}/bundle.qrc"
  COMMAND "${NODE_EXE}" "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/desktop-assets.mjs"
  COMMAND "${CMAKE_COMMAND}" -E touch "${BUNDLE}/assets.hpp" "${BUNDLE}/bundle.qrc"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  DEPENDS ../../scripts/desktop-assets.mjs ../../scripts/desktop-icon.mjs ${STUDIO_SOURCES}
  VERBATIM)
# An object library keeps the embedded resources in both executables.
add_library(fw_desktop OBJECT desktop/studio.cpp desktop/page.cpp desktop/record_file.cpp desktop/shortcuts.cpp
  "${BUNDLE}/assets.hpp" "${BUNDLE}/bundle.qrc")
target_include_directories(fw_desktop PUBLIC desktop PRIVATE "${BUNDLE}")
target_link_libraries(fw_desktop PUBLIC fw_linux Qt6::DBus Qt6::WebChannel Qt6::WebEngineWidgets Qt6::Widgets)
add_executable(faderweave desktop/main.cpp)
target_compile_definitions(faderweave PRIVATE FW_VERSION="${PROJECT_VERSION}-dev")
target_link_libraries(faderweave PRIVATE fw_desktop)
# Offscreen, with synthetic sound and no device access.
add_test(NAME desktop COMMAND faderweave --self-test)
set_tests_properties(desktop PROPERTIES TIMEOUT 60)
add_executable(fw_desktop_tests ../../tests/linux/desktop_tests.cpp)
target_link_libraries(fw_desktop_tests PRIVATE fw_desktop Qt6::Test)
if(PIPEWIRE_FIXTURE)
  add_test(NAME desktop_audio COMMAND "${NODE_EXE}" "${PIPEWIRE_FIXTURE}" --desktop)
  set_tests_properties(desktop_audio PROPERTIES TIMEOUT 90)
endif()
include(GNUInstallDirs)
install(TARGETS faderweave)
install(FILES desktop/io.github.czl_homelab.FaderWeave.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES ../console/mark.svg DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
  RENAME io.github.czl_homelab.FaderWeave.svg)
configure_file(package/io.github.czl_homelab.FaderWeave.metainfo.xml.in io.github.czl_homelab.FaderWeave.metainfo.xml @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/io.github.czl_homelab.FaderWeave.metainfo.xml"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo")
install(FILES ../../LICENSE ../../LICENSES/GPL-3.0-only.txt ../../THIRD_PARTY_NOTICES.md
  DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/faderweave")
include(package.cmake)

# SPDX-License-Identifier: AGPL-3.0-only
enable_language(ASM)
find_program(NODE_EXE node REQUIRED)
include(../desktop-assets.cmake)
# The window works with any audio platform. Only the application adds the real one.
add_library(fw_desktop STATIC desktop/studio.mm desktop/page.mm desktop/hotkeys.cpp desktop/record_file.cpp
  "${BUNDLE}/assets.hpp" "${BUNDLE}/bundle.S")
add_dependencies(fw_desktop fw_assets)
target_include_directories(fw_desktop PUBLIC desktop PRIVATE "${BUNDLE}")
target_compile_options(fw_desktop PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc -Wno-unused-parameter>)
target_link_libraries(fw_desktop PUBLIC fw_coreaudio "-framework AppKit" "-framework Carbon"
  "-framework UniformTypeIdentifiers" "-framework WebKit")
add_executable(FaderWeave MACOSX_BUNDLE desktop/main.mm "${BUNDLE}/app.icns")
add_dependencies(FaderWeave fw_assets)
set_source_files_properties("${BUNDLE}/app.icns" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_target_properties(FaderWeave PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/desktop/Info.plist.in")
target_compile_options(FaderWeave PRIVATE -fobjc-arc -Wno-unused-parameter)
target_link_libraries(FaderWeave PRIVATE fw_desktop fw_macos)
# macOS ties permissions to this signature. It identifies one local build only.
add_custom_command(TARGET FaderWeave POST_BUILD
  COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:FaderWeave>" VERBATIM)
# Out of sight, with synthetic sound and no device access.
add_test(NAME desktop COMMAND FaderWeave --self-test)
add_executable(fw_desktop_tests ../../tests/macos/desktop_tests.mm)
target_compile_options(fw_desktop_tests PRIVATE -fobjc-arc)
target_link_libraries(fw_desktop_tests PRIVATE fw_desktop)
add_test(NAME desktop_audio COMMAND fw_desktop_tests)
set_tests_properties(desktop desktop_audio PROPERTIES TIMEOUT 90)

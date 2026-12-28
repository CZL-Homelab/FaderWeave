# SPDX-License-Identifier: AGPL-3.0-only
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use the Visual Studio generator with -A x64")
endif()
enable_language(RC)
set(SDK_VERSION 1.0.4443.33)
set(SDK_SHA256 a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b)
set(SDK_FILE "microsoft.web.webview2.${SDK_VERSION}.nupkg")
set(FW_SDK_CACHE "${CMAKE_BINARY_DIR}/packages" CACHE PATH "Cached Microsoft.Web.WebView2 NuGet packages")
file(MAKE_DIRECTORY "${FW_SDK_CACHE}")
set(PACKAGE "${FW_SDK_CACHE}/${SDK_FILE}")
if(NOT EXISTS "${PACKAGE}")
  file(DOWNLOAD "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${SDK_VERSION}/${SDK_FILE}"
       "${PACKAGE}" TLS_VERIFY ON TIMEOUT 120 EXPECTED_HASH "SHA256=${SDK_SHA256}")
endif()
file(SHA256 "${PACKAGE}" DIGEST)
if(NOT DIGEST STREQUAL SDK_SHA256)
  message(FATAL_ERROR "Review the WebView2 SDK digest. The cached file was not used.")
endif()
set(SDK "${CMAKE_CURRENT_BINARY_DIR}/webview2")
file(ARCHIVE_EXTRACT INPUT "${PACKAGE}" DESTINATION "${SDK}"
     PATTERNS "build/native/include/WebView2.h" "build/native/x64/WebView2LoaderStatic.lib" "LICENSE.txt")
set(ASSETS "${CMAKE_CURRENT_BINARY_DIR}/resources")
add_custom_target(fw_assets
  COMMAND "${NODE_EXE}" "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/desktop-assets.mjs"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  BYPRODUCTS "${ASSETS}/bundle.rc" "${ASSETS}/assets.hpp"
  VERBATIM)
add_executable(FaderWeave WIN32 main.cpp tray.cpp pad.cpp remote.cpp "${ASSETS}/bundle.rc")
add_dependencies(FaderWeave fw_assets)
target_include_directories(FaderWeave PRIVATE "${ASSETS}")
target_include_directories(FaderWeave SYSTEM PRIVATE "${SDK}/build/native/include")
target_link_libraries(FaderWeave PRIVATE fw_windows "${SDK}/build/native/x64/WebView2LoaderStatic.lib"
  comctl32 dwmapi shell32 shlwapi user32 gdi32 version oleaut32 advapi32)
target_link_options(FaderWeave PRIVATE /Brepro /INCREMENTAL:NO)

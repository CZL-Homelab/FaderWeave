# SPDX-License-Identifier: AGPL-3.0-only
# A commit can change without changing a single Studio source file. Check it
# on every build, including linked worktrees. The writer preserves equal files.
set(FW_BUILD_CHANNEL "development" CACHE STRING "Studio build channel")
set_property(CACHE FW_BUILD_CHANNEL PROPERTY STRINGS development preview custom)
if(NOT FW_BUILD_CHANNEL MATCHES "^(development|preview|custom)$")
  message(FATAL_ERROR "Invalid Studio build channel")
endif()
set(BUNDLE "${CMAKE_CURRENT_BINARY_DIR}/resources")
set(_outputs "${BUNDLE}/assets.hpp" "${BUNDLE}/bundle.qrc" "${BUNDLE}/bundle.rc")
if(APPLE)
  list(APPEND _outputs "${BUNDLE}/bundle.S" "${BUNDLE}/app.icns")
endif()
add_custom_target(fw_assets
  COMMAND "${CMAKE_COMMAND}" -E env "FW_BUILD_CHANNEL=${FW_BUILD_CHANNEL}"
    "${NODE_EXE}" "${CMAKE_CURRENT_LIST_DIR}/../scripts/desktop-assets.mjs"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  BYPRODUCTS ${_outputs}
  VERBATIM)

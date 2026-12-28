# SPDX-License-Identifier: AGPL-3.0-only
# Settings for "cpack -G DEB" and "cpack -G RPM". Each distribution supplies its
# own Qt and PipeWire, so build a package on the oldest release it should support.
set(CPACK_PACKAGE_NAME faderweave)
set(CPACK_PACKAGE_VENDOR "CZL-Homelab")
set(CPACK_PACKAGE_CONTACT "FaderWeave contributors <https://github.com/CZL-Homelab/FaderWeave/issues>")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/CZL-Homelab/FaderWeave")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Mix and route audio between devices and applications")
set(CPACK_PACKAGE_DESCRIPTION "FaderWeave mixes up to 8 inputs and 8 outputs through PipeWire. It has a mixer, a node graph, effects, scenes and a recorder. Audio stays off until you review the devices and start.")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}~dev") # Sorts before the final version.
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_STRIP_FILES ON)

set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION sound)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "pipewire, wireplumber")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-wayland, xdg-desktop-portal")

set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_LICENSE "AGPL-3.0-only AND GPL-3.0-only AND MIT")
set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")
set(CPACK_RPM_PACKAGE_REQUIRES "pipewire, wireplumber, hicolor-icon-theme")
set(CPACK_RPM_PACKAGE_RECOMMENDS "qt6-qtwayland, xdg-desktop-portal")
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION /usr/share/applications /usr/share/icons /usr/share/icons/hicolor
  /usr/share/icons/hicolor/scalable /usr/share/icons/hicolor/scalable/apps /usr/share/metainfo /usr/share/doc)
include(CPack)

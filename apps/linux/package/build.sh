#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Runs inside a container from the Containerfile. Reads /src, writes one package
# to /out. Start it through scripts/package-linux.mjs.
set -eu
kind=$1
prefix=/usr
cmake -S /src/apps/linux -B /build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$prefix
cmake --build /build --parallel --target faderweave
case $kind in
deb|rpm)
  cd /build
  cpack -G "$(echo "$kind" | tr a-z A-Z)" -B /tmp/package
  cp /tmp/package/*."$kind" /out/
  ;;
appimage)
  DESTDIR=/AppDir cmake --install /build --strip
  # This location plugin needs a serial port library. Studio never uses location.
  rm /opt/Qt/6.8.3/gcc_64/plugins/position/libqtposition_nmea.so
  id=io.github.czl_homelab.FaderWeave
  # These libraries must match the running system.
  export APPIMAGE_EXTRACT_AND_RUN=1 QMAKE=/opt/Qt/6.8.3/gcc_64/bin/qmake NO_STRIP=1
  export LD_LIBRARY_PATH=/opt/Qt/6.8.3/gcc_64/lib PATH="/opt/tools:$PATH"
  export EXTRA_PLATFORM_PLUGINS='libqwayland-egl.so;libqwayland-generic.so;libqoffscreen.so'
  export EXTRA_QT_MODULES='svg'
  # The Qt plugin of linuxdeploy leaves these out, and Qt then falls back to X11.
  plugins=/AppDir/usr/plugins
  for file in wayland-shell-integration/libxdg-shell.so wayland-graphics-integration-client/libqt-plugin-wayland-egl.so \
    wayland-decoration-client/libadwaita.so wayland-decoration-client/libbradient.so; do
    install -D "/opt/Qt/6.8.3/gcc_64/plugins/$file" "$plugins/$file"
  done
  linuxdeploy-x86_64.AppImage --appdir /AppDir --plugin qt \
    --deploy-deps-only $plugins/wayland-shell-integration \
    --deploy-deps-only $plugins/wayland-graphics-integration-client \
    --deploy-deps-only $plugins/wayland-decoration-client --exclude-library 'libpipewire-0.3*' \
    --desktop-file /AppDir/usr/share/applications/$id.desktop --icon-file /AppDir/usr/share/icons/hicolor/scalable/apps/$id.svg
  # Replace the plugin's GTK 2 choice. The portal gives each desktop its own file dialog.
  echo 'export QT_QPA_PLATFORMTHEME="${QT_QPA_PLATFORMTHEME:-xdgdesktopportal}"' > /AppDir/apprun-hooks/linuxdeploy-plugin-qt-hook.sh
  cp /usr/share/common-licenses/LGPL-3 /usr/share/common-licenses/GPL-3 /AppDir/usr/share/doc/faderweave/
  # Leave a reviewed desktop file and the source location in the image.
  desktop-file-validate /AppDir/$id.desktop
  ARCH=x86_64 VERSION=$FW_VERSION appimagetool-x86_64.AppImage --no-appstream \
    --runtime-file /opt/tools/runtime-x86_64 /AppDir "/out/FaderWeave-$FW_VERSION-x86_64.AppImage"
  ;;
*) exit 2 ;;
esac

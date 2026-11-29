#!/bin/sh
# Builds 3DVN for Linux as an AppImage: one file that runs on most distributions from 2022 on
# (Ubuntu 22.04, Debian 12, Fedora 36 and newer), with SDL2, SDL2_ttf and a font inside.
#
#   platform/linux/make_appimage.sh [VERSION]      (from the repository root; needs podman)
#
# Output: build-appimage/3DVN-VERSION-x86_64.AppImage. Games, saves and settings go in
# ~/.local/share/3dvn (or $XDG_DATA_HOME/3dvn): put games in its games/ folder.
#
# Built in an Ubuntu 22.04 container (its C library sets the oldest system it runs on).
# The libraries are bundled by linuxdeploy (https://github.com/linuxdeploy/linuxdeploy):
# download linuxdeploy-x86_64.AppImage from its releases yourself and put it, executable, in
# build-appimage/tools/ before the first run, with the AppImage runtime it embeds,
# runtime-x86_64 from https://github.com/AppImage/type2-runtime/releases (this script does not
# download programs).
set -e
VERSION=${1:-dev}
OUT=build-appimage
TOOL="$OUT/tools/linuxdeploy-x86_64.AppImage"
if [ ! -x "$TOOL" ] || [ ! -f "$OUT/tools/runtime-x86_64" ]; then
	echo "missing $TOOL or $OUT/tools/runtime-x86_64 (see the top of this script)" >&2
	exit 1
fi
podman run --rm -v "$PWD:/src:Z" -w /src docker.io/library/ubuntu:22.04 sh -ec '
	export DEBIAN_FRONTEND=noninteractive
	apt-get update -qq >/dev/null
	apt-get install -y -qq gcc libsdl2-dev libsdl2-ttf-dev fonts-dejavu-core file >/dev/null
	APP=build-appimage/AppDir
	rm -rf "$APP"
	mkdir -p "$APP/usr/bin" "$APP/usr/share/3dvn" "$APP/usr/share/doc/3dvn" \
		"$APP/usr/share/icons/hicolor/512x512/apps"
	cc -O2 -Wall -DVN_SDL -DROOT_DIR=\"./3dvn\" -Iplatform/sdl/include -Isource $(sdl2-config --cflags) \
		-o "$APP/usr/bin/3dvn" source/*.c platform/sdl/sdl_compat.c $(sdl2-config --libs) -lSDL2_ttf -lm
	cp /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf "$APP/usr/share/3dvn/font.ttf"
	cp /usr/share/doc/fonts-dejavu-core/copyright "$APP/usr/share/doc/3dvn/DejaVu-LICENSE"
	cp THIRD_PARTY_NOTICES.md README.md "$APP/usr/share/doc/3dvn/"
	cp platform/sdl/icon.png "$APP/usr/share/icons/hicolor/512x512/apps/3dvn.png"
	cd build-appimage
	APPIMAGE_EXTRACT_AND_RUN=1 LDAI_RUNTIME_FILE=tools/runtime-x86_64 LDAI_OUTPUT="3DVN-'"$VERSION"'-x86_64.AppImage" ARCH=x86_64 \
		./tools/linuxdeploy-x86_64.AppImage --appdir AppDir \
		-d ../platform/linux/3dvn.desktop -i AppDir/usr/share/icons/hicolor/512x512/apps/3dvn.png \
		--output appimage
'
ls -la "$OUT"/3DVN-*.AppImage

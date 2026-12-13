# Wii U build of 3DVN (TV shows the top screen, GamePad the bottom screen).
#   /opt/devkitpro/portlibs/wiiu/bin/powerpc-eabi-cmake -S platform/wiiu -B build-wiiu
#   cmake --build build-wiiu        -> build-wiiu/3dvn.rpx and build-wiiu/3dvn.wuhb
# Games go on the SD card in sd:/wiiu/3dvn/games/<name>/.
cmake_minimum_required(VERSION 3.10)
project(3dvn C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl2 SDL2_ttf)

file(GLOB ENGINE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source/*.c)
add_executable(3dvn ${ENGINE_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/../sdl/sdl_compat.c)
target_compile_definitions(3dvn PRIVATE VN_SDL VN_AUDIO_THREAD STBI_NO_THREAD_LOCALS ROOT_DIR="fs:/vol/external01/wiiu/3dvn")
target_include_directories(3dvn PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../sdl/include ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
target_compile_options(3dvn PRIVATE -O2 -Wall)
# The library's thumbnails (stb_image_write's JPEG encoder) came out as garbage in Cemu 2.6 at
# -O2 once its recompiler took over the encoder (the same code is right under qemu-ppc, and
# in Cemu at -O1, or while Cemu still interprets it). -O1 costs nothing that matters here.
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/../../source/thumb.c PROPERTIES COMPILE_OPTIONS -O1)
# VN_DEBUG=ON: full boot.log (start-up details, slow frames and loads) and the autotest.txt
# test reader, for chasing problems on the device. Off for releases: boot.log only on failures.
option(VN_DEBUG "Diagnostics build" OFF)
if(VN_DEBUG)
	target_compile_definitions(3dvn PRIVATE VN_DEBUG)
endif()
target_link_libraries(3dvn PkgConfig::SDL m)

wut_create_rpx(3dvn)
wut_create_wuhb(3dvn
	NAME "3DVN"
	SHORTNAME "3DVN"
	AUTHOR "3DVN"
	ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.png")
# Homebrew Launcher: copy hbl-icon.png as icon.png next to 3dvn.rpx (sd:/wiiu/apps/3dvn/).

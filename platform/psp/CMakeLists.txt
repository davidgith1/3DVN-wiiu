# 3DVN for the PSP (pspdev):
#   psp-cmake -S platform/psp -B build-psp && cmake --build build-psp   -> build-psp/EBOOT.PBP
# Install: ms0:/PSP/GAME/3DVN/EBOOT.PBP, with font.ttf next to it and the games in
# ms0:/PSP/GAME/3DVN/games/<name>/ or games/<name>.3vp (saves and settings go there too).
cmake_minimum_required(VERSION 3.10)
project(3dvn_psp C)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
find_package(SDL2 REQUIRED)
include(${ROOT}/third_party/tremor/tremor.cmake)   # target: tremor (Ogg Vorbis, integer)

file(GLOB ENGINE CONFIGURE_DEPENDS ${ROOT}/source/*.c)   # new files picked up without re-running cmake
add_executable(3dvn ${ENGINE} ${ROOT}/platform/sdl/sdl_compat.c ${ROOT}/platform/sdl/psp_pgf.c)
target_include_directories(3dvn PRIVATE ${ROOT}/platform/sdl/include ${ROOT}/platform/sdl ${ROOT}/source)
# VN_TREMOR: Ogg through Tremor; VN_AUDIO_THREAD: decoding on a worker thread;
# START_OPENS_MENU: HOME leaves the app, so START opens the game menu. VN_DPAD_EXTRA_BUTTON: the D-pad
# reaches the lower screen's Back / Close buttons. VN_NO_TOUCH: that screen shows only where needed.
target_compile_definitions(3dvn PRIVATE VN_SDL VN_TREMOR VN_AUDIO_THREAD START_OPENS_MENU VN_DPAD_EXTRA_BUTTON VN_NO_TOUCH _GNU_SOURCE
	ROOT_DIR=".")
target_compile_options(3dvn PRIVATE -O2 -G0 -Wall)
# VN_DEBUG=ON: full boot.log (start-up details, slow frames and loads) and the autotest.txt
# test reader, for chasing problems on the device. Off for releases: boot.log only on failures.
option(VN_DEBUG "Diagnostics build" OFF)
if(VN_DEBUG)
	target_compile_definitions(3dvn PRIVATE VN_DEBUG)
endif()
# SDL2_ttf by name: pspdev's SDL2_ttf CMake package names FreeType at /usr/local/pspdev.
target_link_libraries(3dvn PRIVATE SDL2::SDL2main SDL2_ttf harfbuzz freetype png z bz2 SDL2::SDL2 tremor m
	psppower pspctrl psputility psprtc pspwlan intrafont   # intraFont: the PSP's own fonts (psp_pgf.c)
	# The network stubs whole, in one place: libcglue (linked last, implicitly) needs more of
	# them for its sockets, and a second pass put those apart from the first ones. A PSP
	# import table must be contiguous, so the kernel never linked recv(), send(), socket()...
	pspnet pspnet_apctl -Wl,--whole-archive pspnet_inet pspnet_resolver -Wl,--no-whole-archive)

# PARAM.SFO: the standard 24 MB mode (MEMSIZE=0) by default. The PSP Go's HOME menu offers
# "Pause Game" only to programs that leave the extra memory (MEMSIZE=1) alone.
# VN_PSP_MEMSIZE=1 builds the extra-memory version instead (more room, no Pause Game).
# DISC_ID: our own homebrew ID. The toolchain's default (UCJS10041) is a commercial game's,
# which can mix up settings and saves with that game in PPSSPP.
set(VN_PSP_MEMSIZE 0 CACHE STRING "MEMSIZE in PARAM.SFO (0: standard, Pause Game works)")
set(VN_PSP_DISC_ID TDVN00001 CACHE STRING "DISC_ID in PARAM.SFO")
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/sfo/PARAM.SFO
	COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/sfo
	COMMAND "$ENV{PSPDEV}/bin/mksfoex" -d MEMSIZE=${VN_PSP_MEMSIZE} -s DISC_ID=${VN_PSP_DISC_ID}
		"3DVN" ${CMAKE_BINARY_DIR}/sfo/PARAM.SFO
	DEPENDS ${CMAKE_BINARY_DIR}/CMakeCache.txt
	VERBATIM)
add_custom_target(3dvn_sfo DEPENDS ${CMAKE_BINARY_DIR}/sfo/PARAM.SFO)
add_dependencies(3dvn 3dvn_sfo)
# EBOOT.PBP is packed after linking, so a changed PARAM.SFO relinks.
set_target_properties(3dvn PROPERTIES LINK_DEPENDS ${CMAKE_BINARY_DIR}/sfo/PARAM.SFO)
create_pbp_file(
	TARGET 3dvn
	TITLE "3DVN"
	ICON_PATH ${CMAKE_CURRENT_SOURCE_DIR}/ICON0.png
	SFO_PATH ${CMAKE_BINARY_DIR}/sfo/PARAM.SFO
	BUILD_PRX
)

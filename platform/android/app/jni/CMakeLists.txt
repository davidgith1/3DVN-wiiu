# 3DVN for Android: SDL2, SDL2_ttf (with its own FreeType) and the 3DVN engine, built from
# source (run platform/android/get-deps.sh first). The engine runs as on the PC, through
# platform/sdl/sdl_compat.c, in its single-screen ("desktop") layout.
cmake_minimum_required(VERSION 3.18)
project(threedvn C CXX)

# The debug APK is the one run on devices: its native code is optimized too (the NDK's Debug
# flags have no -O, so SDL and the KiriKiri engine were built -O0, several times slower).
string(APPEND CMAKE_C_FLAGS_DEBUG " -O2")
string(APPEND CMAKE_CXX_FLAGS_DEBUG " -O2")

set(DEPS ${CMAKE_CURRENT_SOURCE_DIR}/../../deps)
set(ENGINE ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)

# shared SDL2 / SDL2_ttf (krkrsdl2 below forces BUILD_SHARED_LIBS off in the cache for its own
# libraries, which would rename SDL2_ttf's target on the next configure)
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
add_subdirectory(${DEPS}/SDL ${CMAKE_BINARY_DIR}/SDL)
set(SDL2TTF_VENDORED ON CACHE BOOL "" FORCE)
set(SDL2TTF_HARFBUZZ OFF CACHE BOOL "" FORCE)
set(SDL2TTF_SAMPLES OFF CACHE BOOL "" FORCE)
set(SDL2TTF_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${DEPS}/SDL_ttf ${CMAKE_BINARY_DIR}/SDL_ttf)

file(GLOB ENGINE_SOURCES CONFIGURE_DEPENDS ${ENGINE}/source/*.c)   # new files picked up without re-running cmake
add_library(main SHARED ${ENGINE_SOURCES} ${ENGINE}/platform/sdl/sdl_compat.c)
target_include_directories(main PRIVATE ${ENGINE}/platform/sdl/include ${ENGINE}/source)
# games, saves and settings: <app files>/3dvn (the app starts in its files folder)
target_compile_definitions(main PRIVATE VN_SDL ROOT_DIR="./3dvn")
target_compile_options(main PRIVATE -O2 -Wall -Wno-format-truncation)
# VN_DEBUG=ON: full boot.log (start-up details, slow frames and loads) and the autotest.txt
# test reader, for chasing problems on the device. Off for releases: boot.log only on failures.
option(VN_DEBUG "Diagnostics build" OFF)
if(VN_DEBUG)
	target_compile_definitions(main PRIVATE VN_DEBUG)
endif()
target_link_libraries(main PRIVATE SDL2::SDL2 SDL2_ttf::SDL2_ttf m log)

# NScripter games (platform/onscripter): ONScripter-Yuri (GPL-2.0-or-later) as libonsyuri.so, on
# this app's SDL2 / SDL2_ttf, loaded only by ONScripterActivity (process ":onscripter"; 3DVN's
# own code never links it). Its other libraries, from the versions its own scripts fetch
# (platform/onscripter/build_linux.sh --sources: build-onscripter/onsyuri/thirdparty/port):
# SDL2_image and SDL2_mixer as shared libraries (stb_image for JPEG / PNG; stb_vorbis, dr_mp3,
# dr_flac, timidity, WAVE: nothing fetched), Lua and bzip2 linked into libonsyuri.so.
# Before the KiriKiri block: krkrsdl2 turns BUILD_SHARED_LIBS off.
set(ONSYURI ${ENGINE}/build-onscripter/onsyuri)
set(ONSPORT ${ONSYURI}/thirdparty/port)
if(EXISTS ${ONSYURI}/src/onsyuri/ONScripter.cpp AND EXISTS ${ONSPORT}/SDL2_mixer-2.6.3/CMakeLists.txt)
	set(SDL2IMAGE_INSTALL OFF CACHE BOOL "" FORCE)
	set(SDL2IMAGE_SAMPLES OFF CACHE BOOL "" FORCE)
	set(SDL2IMAGE_VENDORED OFF CACHE BOOL "" FORCE)
	set(SDL2IMAGE_BACKEND_STB ON CACHE BOOL "" FORCE)
	foreach(format AVIF JXL TIF WEBP SVG XCF XPM XV LBM PCX PNM QOI)
		set(SDL2IMAGE_${format} OFF CACHE BOOL "" FORCE)
	endforeach()
	add_subdirectory(${ONSPORT}/SDL2_image-2.6.3 ${CMAKE_BINARY_DIR}/SDL2_image)
	set(SDL2MIXER_INSTALL OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_SAMPLES OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_VENDORED OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_OPUS OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_MOD OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_FLAC_LIBFLAC OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_MP3_MPG123 OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_MIDI_FLUIDSYNTH OFF CACHE BOOL "" FORCE)
	set(SDL2MIXER_VORBIS STB CACHE STRING "" FORCE)
	add_subdirectory(${ONSPORT}/SDL2_mixer-2.6.3 ${CMAKE_BINARY_DIR}/SDL2_mixer)

	file(GLOB LUA_SOURCES ${ONSPORT}/lua-5.4.4/src/*.c)
	list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac)\\.c$")
	add_library(ons_lua STATIC ${LUA_SOURCES})
	target_compile_options(ons_lua PRIVATE -Wno-deprecated-declarations)
	target_include_directories(ons_lua PUBLIC ${ONSPORT}/lua-5.4.4/src)
	set(BZ2 ${ONSPORT}/bzip2-1.0.8)
	add_library(ons_bz2 STATIC ${BZ2}/blocksort.c ${BZ2}/huffman.c ${BZ2}/crctable.c ${BZ2}/randtable.c
		${BZ2}/compress.c ${BZ2}/decompress.c ${BZ2}/bzlib.c)
	target_compile_definitions(ons_bz2 PRIVATE _FILE_OFFSET_BITS=64)
	target_include_directories(ons_bz2 PUBLIC ${BZ2})
	set_target_properties(ons_lua ons_bz2 PROPERTIES POSITION_INDEPENDENT_CODE ON)

	set(ONS ${ONSYURI}/src/onsyuri)
	add_library(onsyuri SHARED
		${ONS}/AnimationInfo.cpp ${ONS}/coding2utf16.cpp ${ONS}/DirectReader.cpp ${ONS}/DirtyRect.cpp
		${ONS}/FontInfo.cpp ${ONS}/gbk2utf16.cpp ${ONS}/LUAHandler.cpp ${ONS}/NsaReader.cpp
		${ONS}/ONScripter.cpp ${ONS}/ONScripter_animation.cpp ${ONS}/ONScripter_command.cpp
		${ONS}/ONScripter_effect.cpp ${ONS}/ONScripter_effect_breakup.cpp ${ONS}/ONScripter_event.cpp
		${ONS}/ONScripter_file.cpp ${ONS}/ONScripter_file2.cpp ${ONS}/ONScripter_image.cpp
		${ONS}/ONScripter_lut.cpp ${ONS}/onscripter_main.cpp ${ONS}/ONScripter_rmenu.cpp
		${ONS}/ONScripter_sound.cpp ${ONS}/ONScripter_text.cpp ${ONS}/Parallel.cpp
		${ONS}/resize_image.cpp ${ONS}/SarReader.cpp ${ONS}/ScriptHandler.cpp ${ONS}/ScriptParser.cpp
		${ONS}/ScriptParser_command.cpp ${ONS}/sjis2utf16.cpp ${ONS}/renderer/gles_renderer.cpp
		${ONS}/builtin_dll/layer_oldmovie.cpp ${ONS}/builtin_dll/layer_snow.cpp
		${ONS}/builtin_dll/ONScripter_effect_cascade.cpp ${ONS}/builtin_dll/ONScripter_effect_trig.cpp)
	set_target_properties(onsyuri PROPERTIES CXX_STANDARD 11)
	# as Yuri's Android build (CMakeLists.txt config_android), without its file log and with
	# this app's Java package (the engine's JNI names)
	target_compile_definitions(onsyuri PRIVATE USE_LUA USE_BUILTIN_LAYER_EFFECTS ENABLE_1BYTE_CHAR
		ANDROID USE_PARALLEL USE_GLES UTF8_FILESYSTEM SDL_JAVA_PACKAGE_PATH=io_github_davidgith1_threedvn)
	if(ANDROID_ABI STREQUAL "arm64-v8a")
		target_compile_definitions(onsyuri PRIVATE USE_SIMD USE_SIMD_ARM_NEON)
	elseif(ANDROID_ABI STREQUAL "x86_64")
		target_compile_definitions(onsyuri PRIVATE USE_SIMD USE_SIMD_X86_SSE2)
	endif()
	target_compile_options(onsyuri PRIVATE -O2 -Wno-invalid-source-encoding -Wno-everything)
	target_link_libraries(onsyuri PRIVATE ons_lua ons_bz2 SDL2::SDL2 SDL2_ttf::SDL2_ttf SDL2_image SDL2_mixer
		GLESv2 log)
endif()

# KiriKiri games (branch kirikiri-engine): Kirikiri SDL2 as a second engine, libkrkr.so, on this
# app's SDL, with the KAGParser plugin (libkagparser.so). Present after
# platform/kirikiri/build_linux.sh has fetched and patched the sources into build-kirikiri/.
set(KIRIKIRI ${ENGINE}/build-kirikiri)
if(EXISTS ${KIRIKIRI}/krkrsdl2/src/3dvn/Builtin3dvn.cpp AND EXISTS ${KIRIKIRI}/stub/tp_stub.cpp)
	set(KRKRSDL2_ANDROID_LIBRARY_NAME krkr)
	add_subdirectory(${KIRIKIRI}/krkrsdl2 ${CMAKE_BINARY_DIR}/krkrsdl2)
	target_sources(krkrsdl2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/krkr_android.c)
	target_link_libraries(krkrsdl2 log)   # Profile3dvn.cpp: logcat tag krkrprof
	add_library(kagparser SHARED ${KIRIKIRI}/KAGParser/Main.cpp ${KIRIKIRI}/KAGParser/KAGParser.cpp
		${KIRIKIRI}/stub/tp_stub.cpp)
	target_include_directories(kagparser PRIVATE ${KIRIKIRI}/KAGParser ${KIRIKIRI}/stub)
	set_target_properties(kagparser PROPERTIES CXX_STANDARD 14)
endif()

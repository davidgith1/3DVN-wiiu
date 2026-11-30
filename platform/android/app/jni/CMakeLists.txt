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

file(GLOB ENGINE_SOURCES ${ENGINE}/source/*.c)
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
